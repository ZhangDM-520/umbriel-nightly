#version 450
#extension GL_GOOGLE_include_directive : require

#ifndef LEN
#define LEN 16
#endif

layout(location = 0) in vec2 v_texcoord;
layout(location = 0) out vec4 out_color;

layout(set = 0, binding = 1, std140) uniform FragUBO {
  vec4 colors[LEN];
  vec2 size;
  vec2 grad_box;
  vec2 origin;
  float degree;
  int linear;
  int blend;
  int count;
  int _pad0;
  int _pad1;
};

#include "gradient.frag"

void main() { out_color = gradient(colors, count, size, grad_box, origin, degree, linear != 0, blend != 0); }
