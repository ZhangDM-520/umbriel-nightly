#ifndef UMBRIELFX_VK_SHADERS_H
#define UMBRIELFX_VK_SHADERS_H

#include "render/vk/vk_device.h"
#include "render/vk/vk_pipeline.h"

#include <stdbool.h>
#include <stdint.h>
#include <vulkan/vulkan.h>

enum fx_vk_shader_id {
  FX_VK_SHADER_QUAD = 0,
  FX_VK_SHADER_QUAD_CLIP,
  FX_VK_SHADER_QUAD_ROUND,
  FX_VK_SHADER_BORDER,
  FX_VK_SHADER_QUAD_GRAD,
  FX_VK_SHADER_QUAD_GRAD_ROUND,
  FX_VK_SHADER_OUTPUT,
  FX_VK_SHADER_BOX_SHADOW,
  FX_VK_SHADER_BLUR1,
  FX_VK_SHADER_EFFECT_LIGHT,
  FX_VK_SHADER_BLUR2,
  FX_VK_SHADER_BLUR2_EFFECTS,
  FX_VK_SHADER_BLUR2_COMP,
  FX_VK_SHADER_BLUR2_COMP_CORNERS,
  FX_VK_SHADER_BLUR2_EFFECTS_COMP,
  FX_VK_SHADER_BLUR2_EFFECTS_COMP_CORNERS,
  FX_VK_SHADER_SHELL_BLUR,
  FX_VK_SHADER_SHELL_FILL,
  // 16 tex variants: index = ((src-1)*8 + eff*4 + clamp*2 + ds)
  FX_VK_SHADER_TEX_BASE,
  FX_VK_SHADER_COUNT = FX_VK_SHADER_TEX_BASE + 16,
};

static inline enum fx_vk_shader_id
fx_vk_tex_shader_id(int source, bool effects, bool clamp, bool downsample) {
  int s = (source == 2) ? 1 : 0; // RGBX = 1, RGBA/EXTERNAL = 0
  return (enum fx_vk_shader_id)(FX_VK_SHADER_TEX_BASE + s * 8 + (effects ? 4 : 0) +
                                (clamp ? 2 : 0) + (downsample ? 1 : 0));
}

struct fx_vk_pipeline_entry {
  enum fx_vk_shader_id shader_id;
  VkFormat format;
  enum fx_vk_blend_mode blend;
  VkPipeline pipeline;
};

struct fx_vk_shaders {
  struct fx_vk_device* vk;
  VkShaderModule vert;
  VkShaderModule frags[FX_VK_SHADER_COUNT];
  struct fx_vk_pipeline_entry* cache;
  size_t cache_count;
  size_t cache_cap;
};

bool fx_vk_shaders_init(struct fx_vk_shaders* shaders, struct fx_vk_device* vk);
void fx_vk_shaders_destroy(struct fx_vk_shaders* shaders);

VkPipeline fx_vk_shaders_get_pipeline(
    struct fx_vk_shaders* shaders, enum fx_vk_shader_id id,
    VkFormat color_format, enum fx_vk_blend_mode blend
);

#endif
