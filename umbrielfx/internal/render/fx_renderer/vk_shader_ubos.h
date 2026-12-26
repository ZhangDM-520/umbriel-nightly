#ifndef UMBRIELFX_INTERNAL_RENDER_FX_RENDERER_VK_SHADER_UBOS_H
#define UMBRIELFX_INTERNAL_RENDER_FX_RENDERER_VK_SHADER_UBOS_H

#include <stddef.h>
#include <stdint.h>

// std140 UBO layouts matching umbrielfx/render/fx_renderer/shaders/vk/*.{vert,frag}.
// All matrices are column-major 4x4 (64 bytes, 16-byte aligned).
// Booleans are stored as int32_t (0 = false, non-zero = true) to match std140 4-byte scalars.

#define VK_GRADIENT_MAX_COLORS 16

struct vk_vert_ubo {
  float proj[16];
  float tex_proj[16];
};
_Static_assert(sizeof(struct vk_vert_ubo) == 128, "vk_vert_ubo size mismatch");

struct vk_blur1_frag_ubo {
  float sample_bounds[4];
  float halfpixel[2];
  float radius;
  float _pad0;
};
_Static_assert(sizeof(struct vk_blur1_frag_ubo) == 32, "vk_blur1_frag_ubo size mismatch");

struct vk_blur2_frag_ubo {
  float sample_bounds[4];
  float halfpixel[2];
  float radius;
  float brightness;
  float contrast;
  float saturation;
  float noise;
  int32_t linear;
  float alpha;
  int32_t clamp_level;
  int32_t umbriel_corner_shape;
  int32_t clip_inside;
  float size[2];
  float position[2];
  float radius_top_left;
  float radius_top_right;
  float radius_bottom_left;
  float radius_bottom_right;
  float clip_size[2];
  float clip_position[2];
  float clip_radius_top_left;
  float clip_radius_top_right;
  float clip_radius_bottom_left;
  float clip_radius_bottom_right;
  float local[16];
  float bar[4];
  float card[4];
  float radii[4];
  float style[4];
  float shadow[4];
  float shadow_color[4];
  float tint[4];
  float outline[4];
  float mask_box[4];
  float extent[2];
  float _pad0[2];
};
_Static_assert(offsetof(struct vk_blur2_frag_ubo, local) == 128, "vk_blur2_frag_ubo local offset mismatch");
_Static_assert(sizeof(struct vk_blur2_frag_ubo) == 352, "vk_blur2_frag_ubo size mismatch");

struct vk_border_frag_ubo {
  float color[4];
  float inner_color[4];
  float clip_size[2];
  float clip_position[2];
  float inner_radius_top_left;
  float inner_radius_top_right;
  float inner_radius_bottom_left;
  float inner_radius_bottom_right;
  float seam_radius_top_left;
  float seam_radius_top_right;
  float seam_radius_bottom_left;
  float seam_radius_bottom_right;
  float outer_radius_top_left;
  float outer_radius_top_right;
  float outer_radius_bottom_left;
  float outer_radius_bottom_right;
  float inner_width;
  float outer_width;
  int32_t umbriel_corner_shape;
  int32_t _pad0;
};
_Static_assert(sizeof(struct vk_border_frag_ubo) == 112, "vk_border_frag_ubo size mismatch");

struct vk_box_shadow_frag_ubo {
  float color[4];
  float position[2];
  float size[2];
  float clip_position[2];
  float clip_size[2];
  float clip_radius_top_left;
  float clip_radius_top_right;
  float clip_radius_bottom_left;
  float clip_radius_bottom_right;
  float blur_sigma;
  float corner_radius;
  int32_t clip_inside;
  int32_t umbriel_corner_shape;
};
_Static_assert(sizeof(struct vk_box_shadow_frag_ubo) == 80, "vk_box_shadow_frag_ubo size mismatch");

struct vk_effect_light_frag_ubo {
  float source_region[4];
  float gain;
  int32_t linear;
  int32_t emission;
  int32_t source_linear;
  float threshold;
  float _pad0;
  float _pad1;
  float _pad2;
};
_Static_assert(sizeof(struct vk_effect_light_frag_ubo) == 48, "vk_effect_light_frag_ubo size mismatch");

struct vk_output_frag_ubo {
  float color_matrix[16];
  int32_t copy_encoded_sdr;
  int32_t inverse_eotf;
  float lut_dim;
  int32_t has_lut;
  float icc_lut_dim;
  float _pad0;
  float _pad1;
  float _pad2;
};
_Static_assert(sizeof(struct vk_output_frag_ubo) == 96, "vk_output_frag_ubo size mismatch");

struct vk_quad_frag_ubo {
  float color[4];
  float clip_size[2];
  float clip_position[2];
  float clip_radius_top_left;
  float clip_radius_top_right;
  float clip_radius_bottom_left;
  float clip_radius_bottom_right;
  int32_t clip_inside;
  int32_t umbriel_corner_shape;
  int32_t _pad0;
  int32_t _pad1;
};
_Static_assert(sizeof(struct vk_quad_frag_ubo) == 64, "vk_quad_frag_ubo size mismatch");

struct vk_quad_grad_frag_ubo {
  float colors[VK_GRADIENT_MAX_COLORS][4];
  float size[2];
  float grad_box[2];
  float origin[2];
  float degree;
  int32_t linear;
  int32_t blend;
  int32_t count;
  int32_t _pad0;
  int32_t _pad1;
};
_Static_assert(sizeof(struct vk_quad_grad_frag_ubo) == 304, "vk_quad_grad_frag_ubo size mismatch");

struct vk_quad_grad_round_frag_ubo {
  float colors[VK_GRADIENT_MAX_COLORS][4];
  float color[4];
  float size[2];
  float position[2];
  float radius_top_left;
  float radius_top_right;
  float radius_bottom_left;
  float radius_bottom_right;
  float grad_size[2];
  float grad_box[2];
  float origin[2];
  float degree;
  int32_t linear;
  int32_t blend;
  int32_t count;
  int32_t umbriel_corner_shape;
  int32_t _pad0;
};
_Static_assert(sizeof(struct vk_quad_grad_round_frag_ubo) == 352, "vk_quad_grad_round_frag_ubo size mismatch");

struct vk_quad_round_frag_ubo {
  float color[4];
  float size[2];
  float position[2];
  float radius_top_left;
  float radius_top_right;
  float radius_bottom_left;
  float radius_bottom_right;
  float clip_size[2];
  float clip_position[2];
  float clip_radius_top_left;
  float clip_radius_top_right;
  float clip_radius_bottom_left;
  float clip_radius_bottom_right;
  int32_t clip_inside;
  int32_t umbriel_corner_shape;
  int32_t _pad0;
  int32_t _pad1;
};
_Static_assert(sizeof(struct vk_quad_round_frag_ubo) == 96, "vk_quad_round_frag_ubo size mismatch");

struct vk_tex_frag_ubo {
  float primaries_matrix[16];
  float sample_bounds[4];
  float source_luminances[2];
  float box_ratio[2];
  float box_texture_size[2];
  float size[2];
  float position[2];
  float clip_size[2];
  float clip_position[2];
  float alpha;
  int32_t source_tf;
  float source_tf_power;
  float lum_multiplier;
  int32_t target_tf;
  int32_t map_hdr_to_sdr;
  float source_lut_dim;
  float discard_transparent;
  int32_t box_tf;
  int32_t clip_inside;
  int32_t umbriel_corner_shape;
  int32_t _pad0;
  float radius_top_left;
  float radius_top_right;
  float radius_bottom_left;
  float radius_bottom_right;
  float clip_radius_top_left;
  float clip_radius_top_right;
  float clip_radius_bottom_left;
  float clip_radius_bottom_right;
  int32_t _pad1;
  int32_t _pad2;
};
_Static_assert(offsetof(struct vk_tex_frag_ubo, sample_bounds) == 64, "vk_tex_frag_ubo sample_bounds offset mismatch");
_Static_assert(sizeof(struct vk_tex_frag_ubo) == 224, "vk_tex_frag_ubo size mismatch");

#endif
