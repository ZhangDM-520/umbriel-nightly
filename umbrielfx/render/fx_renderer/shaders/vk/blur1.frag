#version 450

layout(location = 0) in vec2 v_texcoord;
layout(location = 0) out vec4 out_color;

layout(set = 0, binding = 1, std140) uniform FragUBO {
  vec4 sample_bounds;
  vec2 halfpixel;
  float radius;
  float _pad0;
};

layout(set = 0, binding = 2) uniform sampler2D tex;

vec4 sample_texel(vec2 uv) { return texture(tex, clamp(uv, sample_bounds.xy, sample_bounds.zw)); }

void main() {
  vec2 uv = v_texcoord * 2.0;

  vec4 sum = sample_texel(uv) * 4.0;
  sum += sample_texel(uv - halfpixel.xy * radius);
  sum += sample_texel(uv + halfpixel.xy * radius);
  sum += sample_texel(uv + vec2(halfpixel.x, -halfpixel.y) * radius);
  sum += sample_texel(uv - vec2(halfpixel.x, -halfpixel.y) * radius);

  out_color = sum / 8.0;
}
