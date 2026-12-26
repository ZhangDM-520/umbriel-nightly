#version 450

layout(location = 0) in vec2 v_texcoord;
layout(location = 0) out vec4 out_color;

layout(set = 0, binding = 1, std140) uniform FragUBO {
  vec4 source_region;
  float gain;
  int linear;
  int emission;
  int source_linear;
  float threshold;
  float _pad0;
  float _pad1;
  float _pad2;
};

layout(set = 0, binding = 2) uniform sampler2D tex;

// wlr_color_transfer_function of SDR values in a linear target (and a linear
// source), or 0 when the values are already encoded
#define TRANSFER_FUNCTION_SRGB 1
#define TRANSFER_FUNCTION_GAMMA22 8

// Emission thresholds the border result into level 0; blend maps the blurred
// level to a screen-blend contribution.
void main() {
  if (emission != 0) {
    vec2 uv = (v_texcoord - source_region.xy) / source_region.zw;
    if (any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0)))) {
      out_color = vec4(0.0);
      return;
    }
    vec4 value = texture(tex, uv);
    if (source_linear != 0 && value.a > 0.0) {
      vec3 rgb = max(value.rgb / value.a, 0.0);
      if (source_linear == TRANSFER_FUNCTION_GAMMA22) {
        rgb = pow(rgb, vec3(1.0 / 2.2));
      } else {
        rgb = mix(rgb * 12.92, 1.055 * pow(rgb, vec3(1.0 / 2.4)) - 0.055, step(vec3(0.0031308), rgb));
      }
      value.rgb = rgb * value.a;
    }
    float peak = max(value.r, max(value.g, value.b));
    out_color = value * smoothstep(threshold, max(threshold + 0.001, 1.0), peak);
    return;
  }
  vec3 light = 1.0 - exp(-max(texture(tex, v_texcoord).rgb, 0.0) * gain);
  if (linear == TRANSFER_FUNCTION_GAMMA22) {
    light = pow(light, vec3(2.2));
  } else if (linear == TRANSFER_FUNCTION_SRGB) {
    light = mix(light / 12.92, pow((light + 0.055) / 1.055, vec3(2.4)), step(vec3(0.04045), light));
  }
  out_color = vec4(light, max(light.r, max(light.g, light.b)));
}
