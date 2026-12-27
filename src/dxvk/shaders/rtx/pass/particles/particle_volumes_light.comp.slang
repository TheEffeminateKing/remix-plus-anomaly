#include "rtx/pass/common_bindings.slangh"
#include "rtx/pass/particles/particle_volumes.h"
#include "rtx/pass/instance_definitions.h"
#include "rtx/utility/common.slangh"
#include "rtx/utility/noise.slangh"
#include "rtx/utility/color.slangh"
#include "rtx/utility/brdf.slangh"
#include "rtx/utility/froxel.slangh"
#include "rtx/utility/packing.slangh"
#include "rtx/concept/camera/camera.slangh"
#include "rtx/algorithm/sky_provider.slangh"
#define VOLUME_LIGHTING_NO_JITTER
#include "rtx/algorithm/volume_lighting_consumer.slangh"

// Gathers the light that reaches each smoke volume: the lights in the fog's radiance cache, and the sky it can see.

layout(push_constant) ConstantBuffer<ParticleVolumesArgs> args;
layout(binding = PARTICLE_VOLUMES_BINDING_RADIANCE_Y_INPUT) Sampler3D<float4> RadianceY;
layout(binding = PARTICLE_VOLUMES_BINDING_RADIANCE_CO_CG_INPUT) Sampler3D<float2> RadianceCoCg;
layout(binding = PARTICLE_VOLUMES_BINDING_VOLUMES_INPUT) StructuredBuffer<ParticleVolume> Volumes;
layout(binding = PARTICLE_VOLUMES_BINDING_LIGHTS_INOUT) RWStructuredBuffer<ParticleVolumeLight> Lights;

static const uint kSkyRays = 6;

[shader("compute")]
[numthreads(8, 1, 1)]
void main(uint threadId : SV_DispatchThreadID)
{
  if (threadId >= args.count)
  {
    return;
  }
  const ParticleVolume volume = Volumes[threadId];
  if (volume.type != PARTICLE_VOLUME_SMOKE)
  {
    return;
  }

  const vec3 viewDirection = normalize(volume.position - cameraGetWorldPosition(cb.camera));
  MinimalSurfaceInteraction surface;
  surface.position = volume.position;

  vec3 ambient = evalVolumetricConsumerNEE(RadianceY, RadianceCoCg, cb.volumeArgs, surface, viewDirection, froxelVolumeMain, true, 0.0f);

  // The main direction the light comes from.
  static const vec3 kTetrahedron[4] = { vec3(0.577f, 0.577f, 0.577f), vec3(-0.577f, 0.577f, -0.577f), vec3(-0.577f, -0.577f, 0.577f), vec3(0.577f, -0.577f, -0.577f) };
  vec3 toLight = vec3(0.0f);
  float total = 1e-9f;
  for (uint i = 0; i < 4; ++i)
  {
    const float value = max(0.0f, calcBt709Luminance(evalVolumetricConsumerNEE(RadianceY, RadianceCoCg, cb.volumeArgs, surface, kTetrahedron[i], froxelVolumeMain, true, 0.6f)));
    toLight += kTetrahedron[i] * value;
    total += value;
  }
  const float directed = saturate(length(toLight) / total * 1.5f);
  const vec3 up = cb.isZUp != 0 ? vec3(0.0f, 0.0f, 1.0f) : vec3(0.0f, 1.0f, 0.0f);
  toLight = length(toLight) > 1e-9f ? normalize(toLight) : up;

  // Smoke scatters forward, so it is brighter against the light.
  const vec3 forward = evalVolumetricConsumerNEE(RadianceY, RadianceCoCg, cb.volumeArgs, surface, viewDirection, froxelVolumeMain, true, 0.45f);
  vec3 direct = max(forward, vec3(0.0f)) * directed * args.fogLight;
  ambient = max(ambient, vec3(0.0f)) * (1.0f - directed) * args.fogLight;

  if (skyProviderActive() && args.skyLight > 0.0f)
  {
    RNG rng = createRNG(uvec2(threadId * 7 + 3, volume.slot * 13 + 5), cb.frameIdx, 11);
    vec3 sky = vec3(0.0f);
    for (uint i = 0; i < kSkyRays; ++i)
    {
      const float z = getNextSampleBlueNoise(rng);
      const float phi = 6.2831853f * getNextSampleBlueNoise(rng);
      const float r = sqrt(max(0.0f, 1.0f - z * z));
      vec3 direction = vec3(r * cos(phi), z, r * sin(phi));
      if (cb.isZUp != 0)
      {
        direction = direction.xzy;
      }
      RayDesc ray;
      ray.Origin = volume.position;
      ray.Direction = direction;
      ray.TMin = 0.0f;
      ray.TMax = 300.0f;
      RayQuery<RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH | RAY_FLAG_CULL_NON_OPAQUE> query;
      query.TraceRayInline(topLevelAS, RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH | RAY_FLAG_CULL_NON_OPAQUE, OBJECT_MASK_OPAQUE, ray);
      query.Proceed();
      if (query.CommittedStatus() != COMMITTED_TRIANGLE_HIT)
      {
        sky += skyProviderAmbient(direction);
      }
    }
    // Half of the sphere is sky, and the ground returns some of it.
    // That part is not blue, and light that scatters many times inside the smoke loses more of the tint.
    ambient += lerp(vec3(calcBt709Luminance(sky)), sky, 0.35f) * (0.6f / float(kSkyRays)) * args.skyLight;
  }

  ParticleVolumeLight light = Lights[volume.slot];
  const float frames = volume.reset != 0 ? 0.0f : min(light.ambient.w * cb.preExposureHistoryRatio > 0.0f ? light.ambient.w : 0.0f, 24.0f);
  const float keep = frames / (frames + 1.0f);
  light.ambient = vec4(lerp(ambient, light.ambient.rgb * cb.preExposureHistoryRatio, keep), frames + 1.0f);
  // Lights move and flicker faster than the sky's shadow.
  const float keepDirect = min(keep, 0.8f);
  light.direct = vec4(lerp(direct, light.direct.rgb * cb.preExposureHistoryRatio, keepDirect), 0.0f);
  const vec3 blended = lerp(toLight, light.direction.xyz, keepDirect);
  light.direction = vec4(length(blended) > 1e-3f ? normalize(blended) : toLight, 0.0f);
  if (any(isnan(light.ambient)) || any(isnan(light.direct)) || any(isnan(light.direction)))
  {
    light.ambient = vec4(0.0f);
    light.direct = vec4(0.0f);
    light.direction = vec4(up, 0.0f);
  }
  Lights[volume.slot] = light;
}
