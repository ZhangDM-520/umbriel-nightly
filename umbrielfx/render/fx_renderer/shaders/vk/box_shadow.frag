#version 450
#extension GL_GOOGLE_include_directive : require

layout(location = 0) in vec2 v_texcoord;
layout(location = 0) out vec4 out_color;

layout(set = 0, binding = 1, std140) uniform FragUBO {
  vec4 color;
  vec2 position;
  vec2 size;
  vec2 clip_position;
  vec2 clip_size;
  float clip_radius_top_left;
  float clip_radius_top_right;
  float clip_radius_bottom_left;
  float clip_radius_bottom_right;
  float blur_sigma;
  float corner_radius;
  int clip_inside;
  int umbriel_corner_shape;
};

#include "corner_shape.glsl"
#include "corner_alpha.frag"
#include "box_shadow.glsl"

void main() {
  float shadow_alpha;
  if (blur_sigma <= 0.0) {
    shadow_alpha = color.a;
  } else {
    shadow_alpha =
        color.a * roundedBoxShadow(position, position + size, gl_FragCoord.xy, blur_sigma * 0.5, corner_radius);
  }

  // Clipping
  float distance = rounded_rect_distance(
      clip_size, clip_position, clip_radius_top_left, clip_radius_top_right, clip_radius_bottom_left,
      clip_radius_bottom_right
  );
  float clip_corner_alpha = smoothstep(-0.5, 0.5, distance);
  if (clip_inside != 0) {
    clip_corner_alpha = 1.0 - clip_corner_alpha;
  }

  float alpha = shadow_alpha * clip_corner_alpha;
  out_color = vec4(color.rgb * alpha, alpha);
}
