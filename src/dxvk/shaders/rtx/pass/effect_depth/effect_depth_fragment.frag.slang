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
#include "rtx/pass/effect_depth/effect_depth.h"

[[vk::push_constant]]
ConstantBuffer<EffectDepthArgs> cb;

[[vk::binding(EFFECT_DEPTH_INPUT)]]
Sampler2D<float> PrimaryDepth;

// Writes the ray traced depth, which is in the game's projection, into the game's depth buffer. The two images can differ
// in size, and depths of different surfaces must not be blended, so this takes the nearest texel.
[shader("fragment")]
float main(float4 position : SV_Position) : SV_Depth
{
  return clamp(PrimaryDepth.Load(int3(int2(position.xy * cb.scale), 0)), cb.minDepth, 1.0f);
}
