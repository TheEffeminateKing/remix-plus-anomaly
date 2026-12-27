#pragma once

#include <string>
#include <vector>

#include "rtx_resources.h"
#include "rtx_option.h"
#include "../../util/util_fast_cache.h"
#include "rtx/pass/particles/particle_volumes.h"

namespace dxvk {
  class RtxContext;

  // Draws the game's smoke, fire and muzzle flash cards as small volumes. The D3D9 side takes the cards out of the
  // ray traced scene and hands over their quads. The volumes are marched after the composite pass, before upscaling.
  class ParticleVolumes {
  public:
    RTX_OPTION("rtx.particleVolumes", bool, enable, false, "Draws the listed smoke, fire and muzzle flash particles as volumes instead of flat cards.");
    RTX_OPTION("rtx.particleVolumes", bool, gunSmoke, true, "Particle volumes: draws the particles of gunSmokeTextures as volumes.");
    RTX_OPTION("rtx.particleVolumes", bool, muzzleFlash, true, "Particle volumes: draws the particles of flashTextures as volumes.");
    RTX_OPTION("rtx.particleVolumes", bool, fire, true, "Particle volumes: draws the particles of flameTextures and fireTextures as volumes.");
    RTX_OPTION("rtx.particleVolumes", bool, smoke, true, "Particle volumes: draws the particles of smokeTextures as volumes.");
    RTX_OPTION("rtx.particleVolumes", fast_unordered_set, gunSmokeTextures, {}, "Particle volumes: textures of gun smoke.");
    RTX_OPTION("rtx.particleVolumes", fast_unordered_set, smokeTextures, {}, "Particle volumes: textures of other smoke.");
    RTX_OPTION("rtx.particleVolumes", fast_unordered_set, flashTextures, {}, "Particle volumes: textures of muzzle flashes.");
    RTX_OPTION("rtx.particleVolumes", fast_unordered_set, flameTextures, {}, "Particle volumes: textures that show a whole burning flame.");
    RTX_OPTION("rtx.particleVolumes", fast_unordered_set, fireTextures, {}, "Particle volumes: textures of single flames and fireballs, many of which make a fire. In the player's own weapon they count as muzzle flash.");
    RTX_OPTION("rtx.particleVolumes", fast_unordered_set, flashGlowTextures, {}, "Particle volumes: glow cards that are left out while muzzleFlash is on.");
    RTX_OPTION("rtx.particleVolumes", fast_unordered_set, fireGlowTextures, {}, "Particle volumes: glow cards that are left out while fire is on. In the player's own weapon they follow muzzleFlash.");
    RTX_OPTION("rtx.particleVolumes", float, gunSmokeDensity, 1.0f, "Particle volumes: thickness of gun smoke.");
    RTX_OPTION("rtx.particleVolumes", float, smokeDensity, 1.0f, "Particle volumes: thickness of other smoke.");
    RTX_OPTION("rtx.particleVolumes", float, fireBrightness, 1.0f, "Particle volumes: brightness of fire, relative to the exposed image.");
    RTX_OPTION("rtx.particleVolumes", float, flashBrightness, 1.0f, "Particle volumes: brightness of muzzle flashes, relative to the exposed image.");
    RTX_OPTION("rtx.particleVolumes", float, skyLight, 1.0f, "Particle volumes: how much the sky lights smoke.");
    RTX_OPTION("rtx.particleVolumes", float, sceneLight, 1.0f, "Particle volumes: how much the sun and lamps light smoke.");
    RTX_OPTION("rtx.particleVolumes", float, selfShadow, 1.0f, "Particle volumes: how much smoke shades itself.");
    RTX_OPTION("rtx.particleVolumes", int, steps, 20, "Particle volumes: steps along each camera ray. More is smoother and slower.");
    RTX_OPTION("rtx.particleVolumes", float, maxDistance, 120.0f, "Particle volumes: cards further from the camera are left out of the volumes and stay cards.");

    RTX_OPTION_FLAG("rtx.particleVolumes", int, debugFrames, 0, RtxOptionFlags::NoSave, "Particle volumes, for tests: a new value of id x 100 + n saves the next n frames as fx<id>_<frame> to the screenshot folder.");

    enum class Kind : uint8_t { None, GunSmoke, Smoke, Flash, Flame, Fire, FlashGlow, FireGlow };

    // One card, in the clip space of its draw, so a weapon's narrower field of view is undone with the main camera's.
    struct Card {
      float clipX, clipY, clipW;
      float halfWidth, halfHeight;
      float projectionX;
      uint32_t color;
      XXH64_hash_t texture;
      Kind kind;
      bool additive;
    };

    // The kind of a listed texture. None leaves the draw alone.
    static Kind classify(XXH64_hash_t texture);

    // CS thread.
    static void submit(std::vector<Card>&& cards);
    static void dispatch(RtxContext* ctx, const Resources::RaytracingOutput& rtOutput);
    // The name to save this frame's image under, or an empty string.
    static std::string debugFrameName();
  };
}
