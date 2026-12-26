#version 450
#extension GL_GOOGLE_include_directive : require

#ifndef LEN
#define LEN 16
#endif

layout(location = 0) in vec2 v_texcoord;
layout(location = 0) out vec4 out_color;

layout(set = 0, binding = 1, std140) uniform FragUBO {
  vec4 colors[LEN];
  vec4 color;
  vec2 size;
  vec2 position;
  float radius_top_left;
  float radius_top_right;
  float radius_bottom_left;
  float radius_bottom_right;
  vec2 grad_size;
  vec2 grad_box;
  vec2 origin;
  float degree;
  int linear;
  int blend;
  int count;
  int umbriel_corner_shape;
  int _pad0;
};

#include "corner_shape.glsl"
#include "corner_alpha.frag"
#include "gradient.frag"

void main() {
  float quad_corner_alpha =
      corner_alpha(size, position, false, radius_top_left, radius_top_right, radius_bottom_left, radius_bottom_right);
  float rect_alpha = color.a * quad_corner_alpha;

  out_color = mix(vec4(0.0), gradient(colors, count, size, grad_box, origin, degree, linear != 0, blend != 0), rect_alpha);
}
