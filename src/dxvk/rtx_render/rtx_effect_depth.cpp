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
#include "rtx_context.h"
#include "rtx_options.h"
#include "rtx_shader_manager.h"
#include "../dxvk_device.h"
#include "../dxvk_scoped_annotation.h"

#include "rtx/pass/effect_depth/effect_depth.h"

#include <rtx_shaders/effect_depth_vertex.h>
#include <rtx_shaders/effect_depth_fragment.h>

namespace dxvk {

  namespace {

    class EffectDepthVertexShader : public ManagedShader {
      SHADER_SOURCE(EffectDepthVertexShader, VK_SHADER_STAGE_VERTEX_BIT, effect_depth_vertex)

      BEGIN_PARAMETER()
      END_PARAMETER()
    };

    class EffectDepthFragmentShader : public ManagedShader {
      SHADER_SOURCE(EffectDepthFragmentShader, VK_SHADER_STAGE_FRAGMENT_BIT, effect_depth_fragment)

      PUSH_CONSTANTS(EffectDepthArgs)

      BEGIN_PARAMETER()
        SAMPLER2D(EFFECT_DEPTH_INPUT)
      END_PARAMETER()
    };

  }

  void RtxContext::writeRaytracedDepth(const Rc<DxvkImageView>& depthView, VkImageLayout depthLayout) {
    const Resources::Resource& primaryDepth = getResourceManager().getRaytracingOutput().m_primaryDepth;
    // A frame that was not ray traced, as while shaders compile, keeps the depth the game drew.
    if (m_frameLastRaytraced != m_device->getCurrentFrameId() || !primaryDepth.isValid() || depthView == nullptr) {
      return;
    }

    ScopedGpuProfileZone(this, "Ray Traced Depth for Effects");
    const DxvkContextState stateCopy = m_state;
    spillRenderPass(false);

    DxvkRenderTargets renderTargets;
    renderTargets.depth.view = depthView;
    renderTargets.depth.layout = depthLayout;
    bindRenderTargets(renderTargets);

    DxvkInputAssemblyState iaState;
    iaState.primitiveTopology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    iaState.primitiveRestart = VK_FALSE;
    iaState.patchVertexCount = 0;
    setInputAssemblyState(iaState);
    setInputLayout(0, nullptr, 0, nullptr);

    DxvkRasterizerState rsState;
    rsState.polygonMode = VK_POLYGON_MODE_FILL;
    rsState.cullMode = VK_CULL_MODE_NONE;
    rsState.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    rsState.depthClipEnable = VK_FALSE;
    rsState.depthBiasEnable = VK_FALSE;
    rsState.conservativeMode = VK_CONSERVATIVE_RASTERIZATION_MODE_DISABLED_EXT;
    rsState.sampleCount = depthView->imageInfo().sampleCount;
    setRasterizerState(rsState);

    DxvkMultisampleState msState;
    msState.sampleMask = 0xffffffff;
    msState.enableAlphaToCoverage = VK_FALSE;
    setMultisampleState(msState);

    VkStencilOpState stencilOp = {};
    stencilOp.failOp = VK_STENCIL_OP_KEEP;
    stencilOp.passOp = VK_STENCIL_OP_KEEP;
    stencilOp.depthFailOp = VK_STENCIL_OP_KEEP;
    stencilOp.compareOp = VK_COMPARE_OP_ALWAYS;

    DxvkDepthStencilState dsState;
    dsState.enableDepthTest = VK_TRUE;
    dsState.enableDepthWrite = VK_TRUE;
    dsState.enableStencilTest = VK_FALSE;
    dsState.depthCompareOp = VK_COMPARE_OP_ALWAYS;
    dsState.stencilOpFront = stencilOp;
    dsState.stencilOpBack = stencilOp;
    setDepthStencilState(dsState);

    DxvkLogicOpState loState;
    loState.enableLogicOp = VK_FALSE;
    loState.logicOp = VK_LOGIC_OP_NO_OP;
    setLogicOpState(loState);

    const VkExtent3D extent = depthView->mipLevelExtent(0);
    const VkExtent3D depthExtent = primaryDepth.image->info().extent;
    const VkViewport viewport = { 0.0f, 0.0f, float(extent.width), float(extent.height), 0.0f, 1.0f };
    const VkRect2D scissor = { { 0, 0 }, { extent.width, extent.height } };
    setViewports(1, &viewport, &scissor);

    bindShader(VK_SHADER_STAGE_TESSELLATION_CONTROL_BIT, nullptr);
    bindShader(VK_SHADER_STAGE_TESSELLATION_EVALUATION_BIT, nullptr);
    bindShader(VK_SHADER_STAGE_GEOMETRY_BIT, nullptr);
    bindShader(VK_SHADER_STAGE_VERTEX_BIT, EffectDepthVertexShader::getShader());
    bindShader(VK_SHADER_STAGE_FRAGMENT_BIT, EffectDepthFragmentShader::getShader());
    bindResourceView(EFFECT_DEPTH_INPUT, primaryDepth.view, nullptr);
    bindResourceSampler(EFFECT_DEPTH_INPUT,
      getResourceManager().getSampler(VK_FILTER_NEAREST, VK_SAMPLER_MIPMAP_MODE_NEAREST, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE));

    EffectDepthArgs args = {};
    args.scale = vec2(float(depthExtent.width) / float(extent.width), float(depthExtent.height) / float(extent.height));
    args.minDepth = std::clamp(RtxOptions::ViewModel::maxZThreshold(), 0.0f, 1.0f);
    setPushConstantBank(DxvkPushConstantBank::RTX);
    pushConstants(0, sizeof(args), &args);
    draw(3, 1, 0, 0);

    // The next draw binds the game's own state again.
    spillRenderPass(false);
    m_state = stateCopy;
    invalidateGraphicsState();
    bindResourceView(EFFECT_DEPTH_INPUT, nullptr, nullptr);
  }

}
