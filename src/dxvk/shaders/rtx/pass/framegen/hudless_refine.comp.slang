/*
* Copyright (c) 2026, NVIDIA CORPORATION. All rights reserved.
*
* Permission is hereby granted, free of charge, to any person obtaining a
* copy of this software and associated documentation files (the "Software"),
* to deal in the Software without restriction, including without limitation
* the rights to use, copy, modify, merge, publish, distribute, sublicense,
* and/or sell copies of the Software, and to permit persons to whom the
* Software is furnished to do so, subject to the following conditions:
*
* The above copyright notice and this permission notice shall be included in
* all copies or substantial portions of the Software.
*
* THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
* IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
* FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.  IN NO EVENT SHALL
* THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
* LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
* FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER
* DEALINGS IN THE SOFTWARE.
*/
#include "rtx/pass/framegen/hudless_refine.h"

// FSR frame generation repeats the real frame wherever the presented image differs from the HUD-less one by a few
// percent, so it takes a scene that the game resampled by a fraction of a pixel, or rounded differently, for HUD. This
// pass writes the presented color where it is explained by such a change, and the scene without the HUD elsewhere.

[[vk::binding(HUDLESS_REFINE_SCENE_INPUT)]]
Sampler2D<float4> Scene;

[[vk::binding(HUDLESS_REFINE_PRESENT_INPUT)]]
Sampler2D<float4> Present;

[[vk::binding(HUDLESS_REFINE_OUTPUT)]]
RWTexture2D<float4> Output;

// Rounding and dithering differences.
static const float kTolerance = 2.5f / 255.0f;
// A resample by a fraction of a pixel moves a color by that fraction of the contrast around it. More would let HUD text
// over a high-contrast scene count as scene.
static const float kContrastTolerance = 0.3f;

[shader("compute")]
[numthreads(16, 16, 1)]
void main(uint2 threadId : SV_DispatchThreadID)
{
  uint2 outputSize;
  Output.GetDimensions(outputSize.x, outputSize.y);
  if (any(threadId >= outputSize))
  {
    return;
  }

  uint2 sceneSize;
  Scene.GetDimensions(sceneSize.x, sceneSize.y);

  const float2 uv = (float2(threadId) + 0.5f) / float2(outputSize);
  // The present blit filters linearly when the back buffer and the swap chain differ in size. Otherwise this is a copy.
  const float3 present = Present.SampleLevel(uv, 0).rgb;
  const float3 scene = Scene.SampleLevel(uv, 0).rgb;

  const int2 center = int2(uv * float2(sceneSize));
  float3 lowest = scene;
  float3 highest = scene;
  for (int y = -1; y <= 1; ++y)
  {
    for (int x = -1; x <= 1; ++x)
    {
      const int2 position = clamp(center + int2(x, y), int2(0), int2(sceneSize) - 1);
      const float3 color = Scene.Load(int3(position, 0)).rgb;
      lowest = min(lowest, color);
      highest = max(highest, color);
    }
  }

  const bool isScene = all(abs(present - scene) <= kTolerance + kContrastTolerance * (highest - lowest));
  Output[threadId] = float4(isScene ? present : scene, 1.0f);
}
