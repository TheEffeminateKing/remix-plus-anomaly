# Remix Plus for S.T.A.L.K.E.R. Anomaly

This is a changed version of [Remix Plus](https://github.com/RemixPlus/remix-plus), made for S.T.A.L.K.E.R. Anomaly's DirectX 8 renderer.
It is not the original, so please report problems with it here and not to Remix Plus.

It goes with the [RTX Remix Suite for Anomaly](https://github.com/TheEffeminateKing/anomaly-rtx-remix-suite). The `rtx.conf` there turns on
the options below that the game needs.

| Branch | State |
|---|---|
| `main` | Build r34d, the current tested version |
| `test/r35b` | Test build. r34d plus three additions that are off by default |

Both are based on Remix Plus commit `4995b85b3` (the branch of pull request 150, December 2026). Everything after that commit is
specific to this repository; `git diff 4995b85b3` shows it.

## What is different

**Picture**
- Smoke, fire and muzzle flash cards drawn as volumes (`rtx.particleVolumes.*`).
- Screen effects such as anomaly distortion no longer show through walls (`rtx.worldSpaceCapture.rayTracedDepthForEffects`).
- Particles and glows keep the game's vertex colours (`unlitVertexColorTint`).
- Detail maps, and screens such as the PDA's (`detailSamplers`, `displaySamplers`).
- Characters are ray traced with their bones, so captures have a skeleton (`blendXRayBones`).
- First person weapons no longer flicker far from the world's origin (`rtx.viewModel.cameraRelative`).
- Edited materials keep the glow the game gives them.

**Speed**
- Unchanged draws reuse the last frame's preparation (`reuseUnchangedDraws`, `decideReusedDrawsLater`, `reuseResolvedMatrices`).
- Only the draws that changed are captured again (`recaptureOnlyMismatches`), and capture buffers are reused.
- Objects out of view are kept for a while instead of being built again when they come back.
- Cheaper light through leaves in performance mode (`rtx.ptPerformance.indirectAlphaCoverage`).
- Cheaper NUMOS haze and weather changes. That part is in the [numos-sky fork](https://github.com/TheEffeminateKing/numos-sky/tree/anomaly).
- The old level leaves video memory before the new one loads (`rtx.clearSceneOnLevelUnload`).

**FSR frame generation**
- Even frame pacing in games that draw over the ray traced image, no tearing (`tearFree`), and no generated frames the display could
  not show (`skipAtRefreshRate`).

**Fixes and Remix API**
- The game's process ends when it should, the game keeps its mouse, and DLSS Ray Reconstruction recovers when video memory is short.
- Lights made with the Remix API are in captures, can be edited, and keep their flicker (`remixapi_LightInfoModulationEXT`).

## Install

You need S.T.A.L.K.E.R. Anomaly's DirectX 8 exe in its own folder, set up for RTX Remix.

1. Install [Remix Plus v2.2.1](https://github.com/RemixPlus/remix-plus/releases/tag/remix-plus-2.2.1) for x64 games.
2. Get `remix-plus-anomaly-r34d.zip` from the [releases](https://github.com/TheEffeminateKing/remix-plus-anomaly/releases). Copy
   everything in it into the same folder and overwrite.
3. Copy `rtx.conf` from the [RTX Remix Suite](https://github.com/TheEffeminateKing/anomaly-rtx-remix-suite/releases)
   (`Anomaly-Remix-conf.zip`) into that folder. The game does not look right without it.

## Build

As for Remix Plus, see [docs/CONTRIBUTING.md](docs/CONTRIBUTING.md). Clone with `--recursive`.

`d3d9.dll` and the shaders in `numos/spirv` belong together. Install both, or the sky falls back to the game's own without a message.
