#ifndef UMBRIELFX_VK_PIPELINE_H
#define UMBRIELFX_VK_PIPELINE_H

#include "render/vk/vk_device.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <vulkan/vulkan.h>

enum fx_vk_blend_mode {
  FX_VK_BLEND_NONE = 0,
  FX_VK_BLEND_PREMULTIPLIED = 1,
  FX_VK_BLEND_SCREEN = 2,
};

VkShaderModule fx_vk_create_shader_module(
    struct fx_vk_device* vk, const uint32_t* code, size_t byte_size
);

VkShaderModule fx_vk_compile_glsl_to_module(
    struct fx_vk_device* vk, const char* glsl_src, bool is_vertex, const char* label
);

VkPipeline fx_vk_create_graphics_pipeline(
    struct fx_vk_device* vk, VkShaderModule vert, VkShaderModule frag,
    VkFormat color_format, enum fx_vk_blend_mode blend
);

struct fx_vk_ubo_ring {
  struct fx_vk_device* vk;
  VkBuffer buf;
  VkDeviceMemory mem;
  uint8_t* mapped;
  VkDeviceSize capacity;
  VkDeviceSize offset;
};

bool fx_vk_ubo_ring_init(struct fx_vk_ubo_ring* ring, struct fx_vk_device* vk, VkDeviceSize capacity);
void fx_vk_ubo_ring_destroy(struct fx_vk_ubo_ring* ring);
void fx_vk_ubo_ring_reset(struct fx_vk_ubo_ring* ring);

// Appends `size` bytes aligned to `min_ubo_align` and returns the byte offset, or UINT32_MAX on overflow.
uint32_t fx_vk_ubo_ring_push(struct fx_vk_ubo_ring* ring, const void* data, size_t size);

#endif
