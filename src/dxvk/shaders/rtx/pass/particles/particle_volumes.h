#pragma once

// Particle volumes: the game's smoke, fire and muzzle flash cards drawn as small volumes.
// Shared by rtx_fork_particle_volumes.cpp and the particle_volumes shaders.

#include "rtx/utility/shader_types.h"

#define PARTICLE_VOLUMES_MAX 512
#define PARTICLE_VOLUMES_PER_TILE 64
#define PARTICLE_VOLUMES_TILE 8

#define PARTICLE_VOLUME_SMOKE 0
#define PARTICLE_VOLUME_FLAME 1
#define PARTICLE_VOLUME_FIRE 2
#define PARTICLE_VOLUME_FLASH 3
#define PARTICLE_VOLUME_GLOW 4

#define PARTICLE_VOLUMES_BINDING_RADIANCE_Y_INPUT 40
#define PARTICLE_VOLUMES_BINDING_RADIANCE_CO_CG_INPUT 41
#define PARTICLE_VOLUMES_BINDING_VIEW_Z_INPUT 42
#define PARTICLE_VOLUMES_BINDING_SHARED_FLAGS_INPUT 43
#define PARTICLE_VOLUMES_BINDING_VOLUMES_INPUT 44
#define PARTICLE_VOLUMES_BINDING_LIGHTS_INOUT 50
#define PARTICLE_VOLUMES_BINDING_COLOR_INOUT 51

struct ParticleVolume {
  vec3 position;
  float radius;

  vec3 color;       // Smoke: albedo. Others: emitted radiance, pre-exposed.
  float density;    // Optical depth through the middle.

  vec3 drift;       // Way since birth, over the radius.
  float age;        // Seconds.

  uint rectMin;     // Pixels, x | y << 16.
  uint rectMax;     // Exclusive.
  uint type;
  uint slot;

  float aspect;     // Height over width.
  float seed;
  uint reset;       // The slot's light belongs to an earlier particle.
  float viewZ;

  vec3 glow;        // Smoke: light from the flames and flashes among the volumes, pre-exposed.
                    // Fire: the tint the game gives it.
  float pad0;
};

struct ParticleVolumeLight {
  vec4 ambient;     // w: frames gathered.
  vec4 direct;      // Light from the main direction.
  vec4 direction;
};

struct ParticleVolumesArgs {
  uint count;
  uint steps;
  float selfShadow;
  float skyLight;
  float fogLight;
  float flashLight;
  float pad0;
  float pad1;
};
