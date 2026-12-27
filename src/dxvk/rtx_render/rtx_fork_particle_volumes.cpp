#include "rtx_fork_particle_volumes.h"

#include <algorithm>
#include <array>
#include <cmath>

#include "rtx_camera.h"
#include "rtx_context.h"
#include "rtx_options.h"
#include "rtx_pre_exposure.h"
#include "rtx_scene_manager.h"
#include "rtx_shader_manager.h"
#include "rtx_global_volumetrics.h"
#include "rtx/pass/common_binding_indices.h"
#include "../dxvk_device.h"
#include "../dxvk_scoped_annotation.h"
#include "../util/util_global_time.h"

#include <rtx_shaders/particle_volumes.h>
#include <rtx_shaders/particle_volumes_light.h>

namespace dxvk {
  namespace {
    class ParticleVolumesLightShader : public ManagedShader {
      SHADER_SOURCE(ParticleVolumesLightShader, VK_SHADER_STAGE_COMPUTE_BIT, particle_volumes_light)
      PUSH_CONSTANTS(ParticleVolumesArgs)
      BINDLESS_ENABLED()
      BEGIN_PARAMETER()
        COMMON_RAYTRACING_BINDINGS
        SAMPLER3D(PARTICLE_VOLUMES_BINDING_RADIANCE_Y_INPUT)
        SAMPLER3D(PARTICLE_VOLUMES_BINDING_RADIANCE_CO_CG_INPUT)
        STRUCTURED_BUFFER(PARTICLE_VOLUMES_BINDING_VOLUMES_INPUT)
        RW_STRUCTURED_BUFFER(PARTICLE_VOLUMES_BINDING_LIGHTS_INOUT)
      END_PARAMETER()
    };
    PREWARM_SHADER_PIPELINE(ParticleVolumesLightShader);

    class ParticleVolumesShader : public ManagedShader {
      SHADER_SOURCE(ParticleVolumesShader, VK_SHADER_STAGE_COMPUTE_BIT, particle_volumes)
      PUSH_CONSTANTS(ParticleVolumesArgs)
      BINDLESS_ENABLED()
      BEGIN_PARAMETER()
        COMMON_RAYTRACING_BINDINGS
        TEXTURE2D(PARTICLE_VOLUMES_BINDING_VIEW_Z_INPUT)
        TEXTURE2D(PARTICLE_VOLUMES_BINDING_SHARED_FLAGS_INPUT)
        STRUCTURED_BUFFER(PARTICLE_VOLUMES_BINDING_VOLUMES_INPUT)
        RW_STRUCTURED_BUFFER(PARTICLE_VOLUMES_BINDING_LIGHTS_INOUT)
        RW_TEXTURE2D(PARTICLE_VOLUMES_BINDING_COLOR_INOUT)
      END_PARAMETER()
    };
    PREWARM_SHADER_PIPELINE(ParticleVolumesShader);

    constexpr float kFlashSeconds = 0.05f;

    // A card followed from frame to frame.
    struct Tracked {
      XXH64_hash_t texture = 0;
      Vector3 position;
      Vector3 velocity;
      Vector3 birth;
      float radius = 0.f;
      float age = 0.f;
      float seed = 0.f;
      float shown = 0.f;
      uint32_t slot = 0;
      bool matched = false;
      bool fresh = true;
    };

    // Only the CS thread uses this.
    struct State {
      std::vector<ParticleVolumes::Card> cards;
      std::vector<Tracked> tracked;
      std::array<bool, PARTICLE_VOLUMES_MAX> used = {};
      Rc<DxvkBuffer> volumes;
      Rc<DxvkBuffer> lights;
      DxvkDevice* device = nullptr;
      uint32_t nextSeed = 1;
      uint32_t logged = 0;
    };

    State& state() {
      static State s;
      return s;
    }

    Rc<DxvkBuffer> createBuffer(DxvkDevice* device, VkDeviceSize size, const char* name) {
      DxvkBufferCreateInfo info;
      info.size = size;
      info.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
      info.stages = VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
      info.access = VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
      return device->createBuffer(info, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, DxvkMemoryStats::Category::RTXBuffer, name);
    }

    bool contains(const fast_unordered_set& set, XXH64_hash_t hash) {
      return !set.empty() && set.find(hash) != set.end();
    }
  }

  ParticleVolumes::Kind ParticleVolumes::classify(XXH64_hash_t texture) {
    if (!enable() || texture == kEmptyHash) {
      return Kind::None;
    }
    // The draw decides about the switches, since it can move a texture to another kind.
    if (contains(gunSmokeTextures(), texture)) { return Kind::GunSmoke; }
    if (contains(smokeTextures(), texture)) { return Kind::Smoke; }
    if (contains(flashTextures(), texture)) { return Kind::Flash; }
    if (contains(flameTextures(), texture)) { return Kind::Flame; }
    if (contains(fireTextures(), texture)) { return Kind::Fire; }
    if (contains(flashGlowTextures(), texture)) { return Kind::FlashGlow; }
    if (contains(fireGlowTextures(), texture)) { return Kind::FireGlow; }
    return Kind::None;
  }

  std::string ParticleVolumes::debugFrameName() {
    static int value = 0;
    static int left = 0;
    if (debugFrames() != value) {
      value = debugFrames();
      left = value % 100;
    }
    return left > 0 ? str::format("fx", value / 100, "_", value % 100 - left--) : std::string();
  }

  void ParticleVolumes::submit(std::vector<Card>&& cards) {
    State& s = state();
    // Frames that are not ray traced never collect.
    if (s.cards.size() < 4096) {
      s.cards.insert(s.cards.end(), cards.begin(), cards.end());
    }
  }

  void ParticleVolumes::dispatch(RtxContext* ctx, const Resources::RaytracingOutput& rtOutput) {
    State& s = state();
    std::vector<Card> cards;
    cards.swap(s.cards);
    if (!enable() || (cards.empty() && s.tracked.empty())) {
      s.tracked.clear();
      s.used.fill(false);
      return;
    }

    const RtCamera& camera = ctx->getSceneManager().getCamera();
    const Matrix4 viewToProjection { camera.getViewToProjection(false) };
    const Matrix4 viewToWorld { camera.getViewToWorld(false) };
    const Matrix4 worldToView { camera.getWorldToView(true) };
    const Matrix4 shownProjection { camera.getViewToProjection(true) };
    const float side = viewToProjection[2][3] < 0.f ? -1.f : 1.f;
    const float px = viewToProjection[0][0];
    const float py = viewToProjection[1][1];
    if (std::abs(px) < 1e-6f || std::abs(py) < 1e-6f) {
      return;
    }
    const float dt = std::clamp(GlobalTime::get().deltaTime(), 0.0005f, 0.1f);
    const float exposed = PreExposure::get() / std::max(PreExposure::trackedExposure(), 1e-12f);

    for (Tracked& t : s.tracked) {
      t.matched = false;
    }

    std::vector<ParticleVolume> volumes;
    volumes.reserve(std::min<size_t>(cards.size(), PARTICLE_VOLUMES_MAX));
    const size_t known = s.tracked.size();
    const VkExtent3D extent = rtOutput.m_compositeOutputExtent;

    for (const Card& card : cards) {
      const float w = card.clipW;
      const Vector4 view(card.clipX / px, card.clipY / py, w * side, 1.f);
      const Vector4 world = viewToWorld * view;
      const Vector3 position(world.x, world.y, world.z);
      const float zoom = std::abs(card.projectionX / px);
      const float halfWidth = card.halfWidth * zoom;
      const float halfHeight = card.halfHeight * zoom;
      float radius = std::sqrt(halfWidth * halfHeight);
      const float red = float((card.color >> 16) & 0xff) / 255.f;
      const float green = float((card.color >> 8) & 0xff) / 255.f;
      const float blue = float(card.color & 0xff) / 255.f;
      const float alpha = float(card.color >> 24) / 255.f;
      const float brightest = std::max({ red, green, blue, 1e-3f });
      // How much of the card shows. An additive card carries part of it in the color.
      const float shown = card.additive ? brightest * alpha : alpha;

      // The same particle in the last frame.
      Tracked* match = nullptr;
      float best = 1e30f;
      for (size_t i = 0; i < known; ++i) {
        Tracked& t = s.tracked[i];
        if (t.matched || t.texture != card.texture || t.radius <= 0.f || std::abs(radius / t.radius - 1.f) > 0.45f) {
          continue;
        }
        const Vector3 expected = t.position + t.velocity * dt;
        const float distance = lengthSqr(position - expected);
        const float reach = std::max(radius * 0.6f, 0.08f) + length(t.velocity) * dt;
        if (distance < reach * reach && distance < best) {
          best = distance;
          match = &t;
        }
      }
      if (match != nullptr) {
        // A flash that brightens again is the next shot.
        if (card.kind == Kind::Flash && shown > match->shown + 0.15f) {
          match->age = -dt;
          s.nextSeed = s.nextSeed * 1664525u + 1013904223u;
          match->seed = float(s.nextSeed >> 8) / float(1u << 24);
        }
        match->velocity = match->velocity * 0.5f + (position - match->position) * (0.5f / dt);
        match->position = position;
        match->radius = radius;
        match->age += dt;
        match->fresh = false;
        match->matched = true;
      } else {
        const auto slot = std::find(s.used.begin(), s.used.end(), false);
        if (slot == s.used.end()) {
          continue;
        }
        *slot = true;
        Tracked t;
        t.texture = card.texture;
        t.position = t.birth = position;
        t.radius = radius;
        t.slot = uint32_t(slot - s.used.begin());
        s.nextSeed = s.nextSeed * 1664525u + 1013904223u;
        t.seed = float(s.nextSeed >> 8) / float(1u << 24);
        t.matched = true;
        s.tracked.push_back(t);
        match = &s.tracked.back();
      }

      match->shown = shown;

      ParticleVolume v = {};
      v.position = position;
      v.radius = radius;
      v.age = match->age;
      v.seed = match->seed;
      v.slot = match->slot;
      v.reset = match->fresh ? 1 : 0;
      v.aspect = 1.f;
      v.viewZ = w;
      v.drift = (position - match->birth) * (1.f / std::max(radius, 1e-3f));

      switch (card.kind) {
      case Kind::GunSmoke:
      case Kind::Smoke: {
        v.type = PARTICLE_VOLUME_SMOKE;
        v.density = shown * (card.additive ? 1.1f : 3.2f) * (card.kind == Kind::GunSmoke ? gunSmokeDensity() : smokeDensity());
        // Additive cards carry their opacity in the color, blended ones the smoke's shade.
        const float scale = card.additive ? 0.8f / brightest : 0.85f;
        const auto shade = [&](float c) { return std::clamp(c * scale, 0.12f, 0.85f); };
        v.color = Vector3(shade(red), shade(green), shade(blue));
        break;
      }
      case Kind::Flash:
        // The cards of one shot make one burst of flame, a hand's width across, that is gone after a few frames.
        v.type = PARTICLE_VOLUME_FLASH;
        v.radius = std::clamp(radius * 0.55f, 0.05f, 0.2f);
        v.density = shown * 4.f * std::clamp((kFlashSeconds - v.age) / (kFlashSeconds * 0.6f), 0.f, 1.f);
        v.color = Vector3(1.f, 0.9f, 0.75f) * (flashBrightness() * 1.8f * exposed);
        if (v.density >= 0.01f) {
          ParticleVolume* burst = nullptr;
          for (ParticleVolume& other : volumes) {
            if (other.type == PARTICLE_VOLUME_FLASH && length(Vector3(other.position.x, other.position.y, other.position.z) - position) < 0.45f) {
              burst = &other;
              break;
            }
          }
          if (burst != nullptr) {
            burst->density = std::max(burst->density, v.density);
            burst->radius = std::max(burst->radius, v.radius);
            continue;
          }
        }
        break;
      case Kind::FireGlow:
        v.type = PARTICLE_VOLUME_GLOW;
        v.density = shown * 0.25f;
        v.color = Vector3(red, green, blue) * (fireBrightness() * 0.5f * exposed / brightest);
        break;
      case Kind::Flame:
        v.type = PARTICLE_VOLUME_FLAME;
        v.radius = halfWidth;
        v.aspect = std::clamp(halfHeight / std::max(halfWidth, 1e-4f), 0.5f, 4.f);
        v.density = shown * 2.6f;
        v.color = Vector3(1.f, 1.f, 1.f) * (fireBrightness() * 1.8f * exposed);
        break;
      default:
        v.type = PARTICLE_VOLUME_FIRE;
        v.density = shown * 1.6f;
        v.color = Vector3(1.f, 1.f, 1.f) * (fireBrightness() * 0.9f * exposed);
        break;
      }
      // Chemical fire keeps its green.
      if (v.type != PARTICLE_VOLUME_SMOKE) {
        // A slight tint, as the game gives plain fire, does not count.
        const float strange = std::clamp(green / std::max({ red, blue, 0.01f }) - 1.2f, 0.f, 1.f);
        v.glow = Vector3(1.f + (red / brightest - 1.f) * strange, 1.f + (green / brightest - 1.f) * strange, 1.f + (blue / brightest - 1.f) * strange);
      }
      if (v.density < 0.01f || w <= 0.f) {
        continue;
      }

      volumes.push_back(v);
    }

    // Flames and flashes light the smoke around them.
    for (ParticleVolume& smoke : volumes) {
      if (smoke.type != PARTICLE_VOLUME_SMOKE) {
        continue;
      }
      Vector3 glow(0.f, 0.f, 0.f);
      for (const ParticleVolume& v : volumes) {
        if (v.type != PARTICLE_VOLUME_SMOKE) {
          const float reach = v.radius * v.radius;
          const float distance = lengthSqr(Vector3(v.position.x - smoke.position.x, v.position.y - smoke.position.y, v.position.z - smoke.position.z));
          glow += Vector3(v.color.x, v.color.y * 0.5f, v.color.z * 0.2f) * (0.3f * std::min(v.density, 1.f) * reach / (distance + reach));
        }
      }
      // Many flames together, as in an anomaly, do not add up to a glare.
      const float strongest = std::max({ glow.x, glow.y, glow.z, 1e-12f });
      smoke.glow = glow * (std::min(strongest, 0.3f * exposed) / strongest);
    }

    // The pixels each one can cover.
    size_t kept = 0;
    for (size_t i = 0; i < volumes.size(); ++i) {
      ParticleVolume& v = volumes[i];
      const float bound = v.radius * (v.type == PARTICLE_VOLUME_FLAME ? std::sqrt(1.f + v.aspect * v.aspect) : 1.f);
      const Vector4 shownView = worldToView * Vector4(v.position.x, v.position.y, v.position.z, 1.f);
      const float z = shownView.z * side;
      if (z + bound < 0.02f) {
        continue;
      }
      if (z <= bound * 1.05f) {
        v.rectMin = 0;
        v.rectMax = extent.width | (extent.height << 16);
      } else {
        const float grow = bound / std::sqrt(z * z - bound * bound);
        const float x = shownView.x / z * shownProjection[0][0];
        const float y = shownView.y / z * shownProjection[1][1];
        const float tx = 1.f + std::abs(x), ty = 1.f + std::abs(y);
        const float rx = grow * std::abs(shownProjection[0][0]) * tx, ry = grow * std::abs(shownProjection[1][1]) * ty;
        const auto pixel = [](float ndc, uint32_t size) { return uint32_t(std::clamp((ndc * 0.5f + 0.5f) * float(size), 0.f, float(size))); };
        const uint32_t x0 = pixel(x - rx, extent.width), x1 = std::min(pixel(x + rx, extent.width) + 2, extent.width);
        const uint32_t y0 = pixel(-y - ry, extent.height), y1 = std::min(pixel(-y + ry, extent.height) + 2, extent.height);
        if (x1 <= x0 || y1 <= y0) {
          continue;
        }
        v.rectMin = x0 | (y0 << 16);
        v.rectMax = x1 | (y1 << 16);
      }
      volumes[kept++] = v;
    }
    volumes.resize(kept);

    for (size_t i = s.tracked.size(); i-- > 0;) {
      if (!s.tracked[i].matched) {
        s.used[s.tracked[i].slot] = false;
        s.tracked[i] = s.tracked.back();
        s.tracked.pop_back();
      }
    }
    if (volumes.empty()) {
      return;
    }
    // A crowded tile keeps the nearest.
    std::sort(volumes.begin(), volumes.end(), [](const ParticleVolume& a, const ParticleVolume& b) { return a.viewZ < b.viewZ; });
    if (volumes.size() > PARTICLE_VOLUMES_MAX) {
      volumes.resize(PARTICLE_VOLUMES_MAX);
    }

    DxvkDevice* device = ctx->getDevice().ptr();
    if (s.device != device || s.volumes == nullptr) {
      s.device = device;
      s.volumes = createBuffer(device, sizeof(ParticleVolume) * PARTICLE_VOLUMES_MAX, "Particle volumes");
      s.lights = createBuffer(device, sizeof(ParticleVolumeLight) * PARTICLE_VOLUMES_MAX, "Particle volume lights");
      ctx->clearBuffer(s.lights, 0, s.lights->info().size, 0);
    }

    ScopedGpuProfileZone(ctx, "Particle Volumes");
    ctx->writeToBuffer(s.volumes, 0, volumes.size() * sizeof(ParticleVolume), volumes.data());

    ParticleVolumesArgs args = {};
    args.count = uint32_t(volumes.size());
    args.steps = uint32_t(std::clamp(steps(), 6, 64));
    args.selfShadow = selfShadow();
    args.skyLight = skyLight();
    args.fogLight = sceneLight();

    ctx->bindCommonRayTracingResources(rtOutput);
    ctx->setPushConstantBank(DxvkPushConstantBank::RTX);
    const Rc<DxvkSampler> linearSampler = ctx->getResourceManager().getSampler(VK_FILTER_LINEAR, VK_SAMPLER_MIPMAP_MODE_NEAREST, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE);
    const RtxGlobalVolumetrics& fog = ctx->getCommonObjects()->metaGlobalVolumetrics();
    ctx->bindResourceView(PARTICLE_VOLUMES_BINDING_RADIANCE_Y_INPUT, fog.getCurrentVolumeAccumulatedRadianceY().view, nullptr);
    ctx->bindResourceSampler(PARTICLE_VOLUMES_BINDING_RADIANCE_Y_INPUT, linearSampler);
    ctx->bindResourceView(PARTICLE_VOLUMES_BINDING_RADIANCE_CO_CG_INPUT, fog.getCurrentVolumeAccumulatedRadianceCoCg().view, nullptr);
    ctx->bindResourceSampler(PARTICLE_VOLUMES_BINDING_RADIANCE_CO_CG_INPUT, linearSampler);
    ctx->bindResourceBuffer(PARTICLE_VOLUMES_BINDING_VOLUMES_INPUT, DxvkBufferSlice(s.volumes));
    ctx->bindResourceBuffer(PARTICLE_VOLUMES_BINDING_LIGHTS_INOUT, DxvkBufferSlice(s.lights));

    ctx->bindShader(VK_SHADER_STAGE_COMPUTE_BIT, ParticleVolumesLightShader::getShader());
    ctx->pushConstants(0, sizeof(args), &args);
    ctx->dispatch((args.count + 7) / 8, 1, 1);

    ctx->bindResourceView(PARTICLE_VOLUMES_BINDING_VIEW_Z_INPUT, rtOutput.m_primaryLinearViewZ.view, nullptr);
    ctx->bindResourceView(PARTICLE_VOLUMES_BINDING_SHARED_FLAGS_INPUT, rtOutput.m_sharedFlags.view, nullptr);
    ctx->bindResourceView(PARTICLE_VOLUMES_BINDING_COLOR_INOUT, rtOutput.m_compositeOutput.view(Resources::AccessType::ReadWrite), nullptr);
    ctx->bindShader(VK_SHADER_STAGE_COMPUTE_BIT, ParticleVolumesShader::getShader());
    ctx->pushConstants(0, sizeof(args), &args);
    ctx->dispatch((extent.width + PARTICLE_VOLUMES_TILE - 1) / PARTICLE_VOLUMES_TILE, (extent.height + PARTICLE_VOLUMES_TILE - 1) / PARTICLE_VOLUMES_TILE, 1);

    if (s.logged < 3) {
      ++s.logged;
      Logger::info(str::format("[ParticleVolumes] ", args.count, " volumes of ", cards.size(), " cards, exposure ", PreExposure::trackedExposure()));
    }
  }
}
