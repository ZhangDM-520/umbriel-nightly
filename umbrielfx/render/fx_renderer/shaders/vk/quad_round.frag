#version 450
#extension GL_GOOGLE_include_directive : require

layout(location = 0) in vec2 v_texcoord;
layout(location = 0) out vec4 out_color;

layout(set = 0, binding = 1, std140) uniform FragUBO {
  vec4 color;
  vec2 size;
  vec2 position;
  float radius_top_left;
  float radius_top_right;
  float radius_bottom_left;
  float radius_bottom_right;
  vec2 clip_size;
  vec2 clip_position;
  float clip_radius_top_left;
  float clip_radius_top_right;
  float clip_radius_bottom_left;
  float clip_radius_bottom_right;
  int clip_inside;
  int umbriel_corner_shape;
  int _pad0;
  int _pad1;
};

#include "corner_shape.glsl"
#include "corner_alpha.frag"

void main() {
  float quad_corner_alpha =
      corner_alpha(size, position, false, radius_top_left, radius_top_right, radius_bottom_left, radius_bottom_right);

  // Clipping
  float clip_corner_alpha = corner_alpha(
      clip_size, clip_position, clip_inside == 0, clip_radius_top_left, clip_radius_top_right, clip_radius_bottom_left,
      clip_radius_bottom_right
  );

  out_color = color * quad_corner_alpha * clip_corner_alpha;
}
