#include "render/vk/vk_pipeline.h"

#include <shaderc/shaderc.h>
#include <string.h>
#include <wlr/util/log.h>

VkShaderModule fx_vk_create_shader_module(
    struct fx_vk_device* vk, const uint32_t* code, size_t byte_size
) {
  if (!code || byte_size == 0 || (byte_size % 4) != 0) {
    return VK_NULL_HANDLE;
  }
  VkShaderModuleCreateInfo info = {
      .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
      .codeSize = byte_size,
      .pCode = code,
  };
  VkShaderModule mod = VK_NULL_HANDLE;
  if (vkCreateShaderModule(vk->dev, &info, NULL, &mod) != VK_SUCCESS) {
    return VK_NULL_HANDLE;
  }
  return mod;
}

VkShaderModule fx_vk_compile_glsl_to_module(
    struct fx_vk_device* vk, const char* glsl_src, bool is_vertex, const char* label
) {
  shaderc_compiler_t compiler = shaderc_compiler_initialize();
  if (!compiler) {
    return VK_NULL_HANDLE;
  }
  shaderc_compile_options_t opts = shaderc_compile_options_initialize();
  shaderc_compile_options_set_target_env(opts, shaderc_target_env_vulkan, shaderc_env_version_vulkan_1_3);
  shaderc_compile_options_set_optimization_level(opts, shaderc_optimization_level_performance);

  shaderc_shader_kind kind = is_vertex ? shaderc_glsl_vertex_shader : shaderc_glsl_fragment_shader;
  shaderc_compilation_result_t result = shaderc_compile_into_spv(
      compiler, glsl_src, strlen(glsl_src), kind, label ? label : "effect.glsl", "main", opts
  );

  VkShaderModule mod = VK_NULL_HANDLE;
  if (shaderc_result_get_compilation_status(result) != shaderc_compilation_status_success) {
    wlr_log(WLR_ERROR, "shaderc failed for %s: %s",
            label ? label : "shader", shaderc_result_get_error_message(result));
  } else {
    size_t len = shaderc_result_get_length(result);
    const uint32_t* bytes = (const uint32_t*)shaderc_result_get_bytes(result);
    mod = fx_vk_create_shader_module(vk, bytes, len);
  }

  shaderc_result_release(result);
  shaderc_compile_options_release(opts);
  shaderc_compiler_release(compiler);
  return mod;
}

VkPipeline fx_vk_create_graphics_pipeline(
    struct fx_vk_device* vk, VkShaderModule vert, VkShaderModule frag,
    VkFormat color_format, enum fx_vk_blend_mode blend
) {
  VkPipelineShaderStageCreateInfo stages[2] = {
      {
          .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
          .stage = VK_SHADER_STAGE_VERTEX_BIT,
          .module = vert,
          .pName = "main",
      },
      {
          .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
          .stage = VK_SHADER_STAGE_FRAGMENT_BIT,
          .module = frag,
          .pName = "main",
      },
  };

  VkPipelineVertexInputStateCreateInfo vertex_input = {
      .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
  };
  VkPipelineInputAssemblyStateCreateInfo input_assembly = {
      .sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
      .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP,
  };
  VkPipelineViewportStateCreateInfo viewport_state = {
      .sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
      .viewportCount = 1,
      .scissorCount = 1,
  };
  VkPipelineRasterizationStateCreateInfo raster = {
      .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
      .polygonMode = VK_POLYGON_MODE_FILL,
      .cullMode = VK_CULL_MODE_NONE,
      .frontFace = VK_FRONT_FACE_CLOCKWISE,
      .lineWidth = 1.0f,
  };
  VkPipelineMultisampleStateCreateInfo msaa = {
      .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
      .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT,
  };

  VkPipelineColorBlendAttachmentState blend_att = {
      .colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                        VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT,
  };
  if (blend == FX_VK_BLEND_PREMULTIPLIED) {
    blend_att.blendEnable = VK_TRUE;
    blend_att.srcColorBlendFactor = VK_BLEND_FACTOR_ONE;
    blend_att.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    blend_att.colorBlendOp = VK_BLEND_OP_ADD;
    blend_att.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
    blend_att.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    blend_att.alphaBlendOp = VK_BLEND_OP_ADD;
  } else if (blend == FX_VK_BLEND_SCREEN) {
    blend_att.blendEnable = VK_TRUE;
    blend_att.srcColorBlendFactor = VK_BLEND_FACTOR_ONE;
    blend_att.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_COLOR;
    blend_att.colorBlendOp = VK_BLEND_OP_ADD;
    blend_att.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
    blend_att.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    blend_att.alphaBlendOp = VK_BLEND_OP_ADD;
  }

  VkPipelineColorBlendStateCreateInfo color_blend = {
      .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
      .attachmentCount = 1,
      .pAttachments = &blend_att,
  };

  VkDynamicState dyn_states[2] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
  VkPipelineDynamicStateCreateInfo dyn_info = {
      .sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO,
      .dynamicStateCount = 2,
      .pDynamicStates = dyn_states,
  };

  VkPipelineRenderingCreateInfo rendering_info = {
      .sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO,
      .colorAttachmentCount = 1,
      .pColorAttachmentFormats = &color_format,
  };

  VkGraphicsPipelineCreateInfo pipe_info = {
      .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
      .pNext = &rendering_info,
      .stageCount = 2,
      .pStages = stages,
      .pVertexInputState = &vertex_input,
      .pInputAssemblyState = &input_assembly,
      .pViewportState = &viewport_state,
      .pRasterizationState = &raster,
      .pMultisampleState = &msaa,
      .pColorBlendState = &color_blend,
      .pDynamicState = &dyn_info,
      .layout = vk->pipe_layout,
  };

  VkPipeline pipe = VK_NULL_HANDLE;
  if (vkCreateGraphicsPipelines(vk->dev, VK_NULL_HANDLE, 1, &pipe_info, NULL, &pipe) != VK_SUCCESS) {
    return VK_NULL_HANDLE;
  }
  return pipe;
}

bool fx_vk_ubo_ring_init(struct fx_vk_ubo_ring* ring, struct fx_vk_device* vk, VkDeviceSize capacity) {
  memset(ring, 0, sizeof(*ring));
  ring->vk = vk;
  ring->capacity = capacity;
  void* mapped = NULL;
  if (!fx_vk_create_buffer(
          vk, capacity, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
          VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
          &ring->buf, &ring->mem, &mapped)) {
    return false;
  }
  ring->mapped = mapped;
  return true;
}

void fx_vk_ubo_ring_destroy(struct fx_vk_ubo_ring* ring) {
  if (!ring || !ring->vk || ring->vk->dev == VK_NULL_HANDLE) {
    return;
  }
  if (ring->mem) {
    vkUnmapMemory(ring->vk->dev, ring->mem);
    vkFreeMemory(ring->vk->dev, ring->mem, NULL);
  }
  if (ring->buf) {
    vkDestroyBuffer(ring->vk->dev, ring->buf, NULL);
  }
  memset(ring, 0, sizeof(*ring));
}

void fx_vk_ubo_ring_reset(struct fx_vk_ubo_ring* ring) { ring->offset = 0; }

uint32_t fx_vk_ubo_ring_push(struct fx_vk_ubo_ring* ring, const void* data, size_t size) {
  VkDeviceSize align = ring->vk->min_ubo_align;
  if (align == 0) align = 256;
  VkDeviceSize aligned = (ring->offset + align - 1) & ~(align - 1);
  if (aligned + size > ring->capacity) {
    return UINT32_MAX;
  }
  memcpy(ring->mapped + aligned, data, size);
  ring->offset = aligned + size;
  return (uint32_t)aligned;
}
