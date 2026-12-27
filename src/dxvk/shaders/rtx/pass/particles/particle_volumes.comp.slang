#include "rtx/pass/common_bindings.slangh"
#include "rtx/pass/particles/particle_volumes.h"
#include "rtx/utility/common.slangh"
#include "rtx/utility/noise.slangh"
#include "rtx/utility/brdf.slangh"
#include "rtx/utility/froxel.slangh"
#include "rtx/utility/packing.slangh"
#include "rtx/utility/geometry_flags.slangh"
#include "rtx/utility/procedural_noise.h"
#include "rtx/concept/camera/camera.slangh"
#define VOLUME_LIGHTING_NO_JITTER
#include "rtx/algorithm/volume_lighting_consumer.slangh"

// Marches the camera rays through the particle volumes and lays the result over the composited image.

layout(push_constant) ConstantBuffer<ParticleVolumesArgs> args;
layout(binding = PARTICLE_VOLUMES_BINDING_VIEW_Z_INPUT) Texture2D<float> PrimaryLinearViewZ;
layout(binding = PARTICLE_VOLUMES_BINDING_SHARED_FLAGS_INPUT) Texture2D<uint16_t> SharedFlags;
layout(binding = PARTICLE_VOLUMES_BINDING_VOLUMES_INPUT) StructuredBuffer<ParticleVolume> Volumes;
layout(binding = PARTICLE_VOLUMES_BINDING_LIGHTS_INOUT) RWStructuredBuffer<ParticleVolumeLight> Lights;
layout(binding = PARTICLE_VOLUMES_BINDING_COLOR_INOUT) RWTexture2D<float4> Color;

groupshared uint tileVolumes[PARTICLE_VOLUMES_PER_TILE];
groupshared uint tileCount;

float2 noise2(vec3 position)
{
  return ValueNoiseSampler.SampleLevel(position * (1.0f / VALUE_NOISE_RESOLUTION), 0.0f).xy;
}

// 0 to 1, around 0.5.
float turbulence(vec3 position)
{
  return noise2(position).x * 0.55f + noise2(position * 2.17f + 7.3f).y * 0.3f + noise2(position * 4.61f + 19.1f).x * 0.15f;
}

// The same, using the whole range: summed noise stays close to its middle.
float contrasted(vec3 position)
{
  return saturate((turbulence(position) - 0.5f) * 2.3f + 0.5f);
}

// The share of full density at a position, in radii from the middle, with up along y.
float volumeDensity(ParticleVolume volume, vec3 local)
{
  const vec3 seed = vec3(volume.seed, volume.seed * 1.7f, volume.seed * 2.3f) * 64.0f;
  if (volume.type == PARTICLE_VOLUME_FLAME)
  {
    // A body that narrows to the top, torn by noise that rises through it.
    const float height = saturate(local.y / volume.aspect * 0.5f + 0.5f);
    const float speed = 2.6f;
    const vec3 flow = vec3(local.x * 2.4f, local.y * 1.5f - cb.timeSinceStartSeconds * speed, local.z * 2.4f) + seed;
    const vec2 sway = (noise2(flow * 0.45f) - 0.5f) * height * 0.7f;
    const float radial = length(local.xz + sway);
    const float width = 0.62f * sqrt(saturate(height * 6.0f)) * (1.0f - 0.8f * height);
    const float tear = (turbulence(flow) - 0.42f) * (0.35f + 1.5f * height);
    return smoothstep(0.0f, 0.28f, width - radial - tear * 0.6f) * smoothstep(1.0f, 0.75f, height);
  }

  const float body = 1.0f - dot(local, local);
  if (body <= 0.0f)
  {
    return 0.0f;
  }
  if (volume.type == PARTICLE_VOLUME_GLOW)
  {
    return body * body;
  }
  if (volume.type == PARTICLE_VOLUME_FLASH)
  {
    // Jets that leave a small core.
    const float r = length(local);
    const vec3 outward = local / max(r, 1e-3f);
    const float jet = smoothstep(0.42f, 0.8f, noise2(outward * 2.7f + seed).x * 0.7f + noise2(outward * 5.3f + seed + 11.7f).y * 0.3f);
    const float reach = 0.26f + 0.7f * jet;
    const float torn = (turbulence(local * 5.0f + seed) - 0.5f) * 0.35f;
    return smoothstep(reach, reach * 0.25f, r + torn * saturate(r * 4.0f));
  }
  const bool fire = volume.type == PARTICLE_VOLUME_FIRE;
  const vec3 flow = vec3(0.0f, volume.age * (fire ? 2.2f : 0.35f), 0.0f);
  const float value = contrasted(local * (fire ? 2.3f : 2.5f) + volume.drift * 0.15f - flow + seed);
  return saturate((body * 1.6f - (1.0f - value) * (fire ? 1.35f : 1.2f)) * 1.3f);
}

[shader("compute")]
[numthreads(PARTICLE_VOLUMES_TILE, PARTICLE_VOLUMES_TILE, 1)]
void main(uint2 threadId : SV_DispatchThreadID, uint2 groupId : SV_GroupID, uint localIndex : SV_GroupIndex)
{
  if (localIndex == 0)
  {
    const uint2 tileMin = groupId * PARTICLE_VOLUMES_TILE;
    const uint2 tileMax = tileMin + PARTICLE_VOLUMES_TILE;
    uint found = 0;
    for (uint i = 0; i < args.count && found < PARTICLE_VOLUMES_PER_TILE; ++i)
    {
      const uint low = Volumes[i].rectMin;
      const uint high = Volumes[i].rectMax;
      if (tileMax.x > (low & 0xffff) && tileMax.y > (low >> 16) && tileMin.x < (high & 0xffff) && tileMin.y < (high >> 16))
      {
        tileVolumes[found++] = i;
      }
    }
    tileCount = found;
  }
  GroupMemoryBarrierWithGroupSync();

  const uint count = tileCount;
  if (count == 0 || any(threadId >= cb.camera.resolution))
  {
    return;
  }

  const vec3 origin = cameraGetWorldPosition(cb.camera);
  const CameraDirections directions = cameraPixelCoordinateToDirection(cb.camera, threadId);
  const vec3 direction = normalize(directions.worldDirection);

  float sceneT = 1e9f;
  const float viewZ = PrimaryLinearViewZ[threadId];
  if (viewZ != cb.primaryDirectMissLinearViewZ)
  {
    GeometryFlags flags;
    flags._encodedFlags = SharedFlags[threadId];
    sceneT = length(cameraReconstructViewPosition(cb.camera, directions.viewDirection, viewZ));
    if (flags.isViewModel && cb.viewModelDistanceScale > 0.0f)
    {
      sceneT /= cb.viewModelDistanceScale;
    }
  }

  // Where the ray is inside each volume.
  vec2 spans[PARTICLE_VOLUMES_PER_TILE];
  float start = 1e9f;
  float end = 0.0f;
  float inside = 0.0f;
  for (uint i = 0; i < count; ++i)
  {
    const ParticleVolume volume = Volumes[tileVolumes[i]];
    const float bound = volume.radius * (volume.type == PARTICLE_VOLUME_FLAME ? sqrt(1.0f + volume.aspect * volume.aspect) : 1.0f);
    const vec3 toVolume = volume.position - origin;
    const float middle = dot(toVolume, direction);
    const float half2 = bound * bound - max(0.0f, dot(toVolume, toVolume) - middle * middle);
    spans[i] = vec2(1.0f, 0.0f);
    if (half2 > 0.0f)
    {
      const float halfLength = sqrt(half2);
      const vec2 span = vec2(max(middle - halfLength, 0.02f), min(middle + halfLength, sceneT));
      if (span.y > span.x)
      {
        spans[i] = span;
        start = min(start, span.x);
        end = max(end, span.y);
        inside += span.y - span.x;
      }
    }
  }
  if (end <= start)
  {
    return;
  }

  RNG rng = createRNG(threadId, cb.frameIdx, 9);
  const float jitter = getNextSampleBlueNoise(rng);
  const float stepLength = max(min(inside, end - start) / float(args.steps), 1e-4f);

  vec3 result = vec3(0.0f);
  float transmittance = 1.0f;
  float t = start + stepLength * jitter;
  for (uint step = 0; step < args.steps * 2 + 8 && t < end && transmittance > 0.01f; ++step)
  {
    float advance = stepLength;
    const vec3 position = origin + direction * t;
    float extinction = 0.0f;
    vec3 emitted = vec3(0.0f);
    float next = 1e9f;
    for (uint i = 0; i < count; ++i)
    {
      if (t < spans[i].x || t >= spans[i].y)
      {
        next = t < spans[i].x ? min(next, spans[i].x) : next;
        continue;
      }
      next = t;
      const ParticleVolume volume = Volumes[tileVolumes[i]];
      // A small volume within or behind a large one still gets enough steps.
      advance = min(advance, max(volume.radius * 0.16f, stepLength * 0.25f));
      vec3 local = (position - volume.position) / volume.radius;
      if (cb.isZUp != 0)
      {
        local = local.xzy;
      }
      const float density = volumeDensity(volume, local);
      if (density <= 0.0f)
      {
        continue;
      }
      // A volume the eye is in thins out in front of it, so that it does not block the view.
      const float reach = min(volume.radius * 1.5f, 2.0f);
      const float clear = volume.type == PARTICLE_VOLUME_FLASH ? 1.0f : smoothstep(0.0f, reach, t);
      const float sigma = density * volume.density * clear / volume.radius;
      extinction += sigma;
      if (volume.type == PARTICLE_VOLUME_SMOKE)
      {
        const ParticleVolumeLight light = Lights[volume.slot];
        vec3 toLight = light.direction.xyz;
        if (cb.isZUp != 0)
        {
          toLight = toLight.xzy;
        }
        const float ahead = volumeDensity(volume, local + toLight * 0.4f);
        const float shade = exp(-(density * 0.3f + ahead * 0.9f) * volume.density * args.selfShadow);
        const float open = exp(-density * 0.35f * volume.density * args.selfShadow);
        emitted += sigma * volume.color * (light.direct.rgb * shade + (light.ambient.rgb + volume.glow) * open);
      }
      else if (volume.type == PARTICLE_VOLUME_GLOW)
      {
        // Light without a body: it hides nothing.
        extinction -= sigma * 0.9f;
        emitted += sigma * volume.color;
      }
      else
      {
        // Hot in the middle, cooler and redder at the edge.
        const float heat = saturate(density * (volume.type == PARTICLE_VOLUME_FLAME ? 1.25f - 0.6f * saturate(local.y / volume.aspect * 0.5f + 0.5f) : 1.0f));
        const bool fire = volume.type == PARTICLE_VOLUME_FIRE;
        const vec3 ramp = fire ? vec3(1.0f, 0.1f + 0.4f * heat, 0.012f + 0.13f * heat * heat)
                               : vec3(1.0f, 0.12f + 0.55f * heat, 0.015f + 0.32f * heat * heat);
        emitted += sigma * volume.color * ramp * volume.glow * (0.2f + (fire ? 1.15f : 1.55f) * heat * heat);
      }
    }
    if (extinction > 0.0f)
    {
      const float passed = exp(-extinction * advance);
      result += transmittance * emitted * ((1.0f - passed) / extinction);
      transmittance *= passed;
    }
    // Over the gap to the next volume.
    t = next > t && next < 1e9f ? next + advance * jitter : t + advance;
  }

  if (transmittance < 0.9995f || any(result > 0.0f))
  {
    // The fog between the camera and the volumes.
    const vec3 fog = calcVolumetricAttenuation(cb.volumeArgs, none, false, start, origin, direction);
    vec4 color = Color[threadId];
    color.rgb = color.rgb * transmittance + result * fog;
    if (!any(isnan(color)) && !any(isinf(color)))
    {
      Color[threadId] = color;
    }
  }
}
