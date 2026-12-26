#version 450
#extension GL_GOOGLE_include_directive : require

#if !defined(EFFECTS) && defined(HAS_EFFECTS)
#define EFFECTS HAS_EFFECTS
#endif
#ifndef EFFECTS
#define EFFECTS 0
#endif
#ifndef COMPOSITE
#define COMPOSITE 0
#endif
#ifndef CORNERS
#define CORNERS 0
#endif

layout(location = 0) in vec2 v_texcoord;
layout(location = 0) out vec4 out_color;

layout(set = 0, binding = 1, std140) uniform FragUBO {
  vec4 sample_bounds;
  vec2 halfpixel;
  float radius;
  float brightness;
  float contrast;
  float saturation;
  float noise;
  int linear;
  float alpha;
  int clamp_level;
  int umbriel_corner_shape;
  int clip_inside;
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
  mat4 local;
  vec4 bar;          // left, top, right, bottom
  vec4 card;         // left, right, depth, radius
  vec4 radii;
  vec4 style;        // frame width, border width, reveal plane, unused
  vec4 shadow;       // offset, softness, detached
  vec4 shadow_color;
  vec4 tint;
  vec4 outline;
  vec4 mask_box;
  vec2 extent;
  vec2 _pad0;
};

layout(set = 0, binding = 2) uniform sampler2D tex;

#if COMPOSITE >= 2
layout(set = 0, binding = 3) uniform sampler2D shell_mask;
#endif

#if (COMPOSITE && CORNERS) || COMPOSITE >= 2
#include "corner_shape.glsl"
#endif

#if COMPOSITE && CORNERS
#include "corner_alpha.frag"
#endif

#if COMPOSITE >= 2
#include "box_shadow.glsl"
#endif

#if EFFECTS
// wlr_color_transfer_function of SDR values in a linear work buffer, or 0 when
// it is already encoded
#define TRANSFER_FUNCTION_SRGB 1
#define TRANSFER_FUNCTION_GAMMA22 8

float srgb_channel_to_linear(float x) { return x > 0.04045 ? pow((x + 0.055) / 1.055, 2.4) : x / 12.92; }

vec3 srgb_color_to_linear(vec3 color) {
  return vec3(srgb_channel_to_linear(color.r), srgb_channel_to_linear(color.g), srgb_channel_to_linear(color.b));
}

float linear_channel_to_srgb(float x) { return x > 0.0031308 ? 1.055 * pow(x, 1.0 / 2.4) - 0.055 : 12.92 * x; }

vec3 linear_color_to_srgb(vec3 color) {
  return vec3(linear_channel_to_srgb(color.r), linear_channel_to_srgb(color.g), linear_channel_to_srgb(color.b));
}

mat4 brightnessMatrix() {
  float b = brightness - 1.0;
  // clang-format off
  return mat4(1, 0, 0, 0,
              0, 1, 0, 0,
              0, 0, 1, 0,
              b, b, b, 1);
  // clang-format on
}

mat4 contrastMatrix() {
  float t = (1.0 - contrast) / 2.0;
  // clang-format off
  return mat4(contrast, 0, 0, 0,
              0, contrast, 0, 0,
              0, 0, contrast, 0,
              t, t, t, 1);
  // clang-format on
}

mat4 saturationMatrix() {
  vec3 luminance = vec3(0.3086, 0.6094, 0.0820) * (1.0 - saturation);
  vec3 red = vec3(luminance.x);
  red.x += saturation;
  vec3 green = vec3(luminance.y);
  green.y += saturation;
  vec3 blue = vec3(luminance.z);
  blue.z += saturation;
  // clang-format off
  return mat4(red, 0,
              green, 0,
              blue, 0,
              0, 0, 0, 1);
  // clang-format on
}

float noiseAmount(vec2 p) {
  vec3 p3 = fract(vec3(p.xyx) * 1689.1984);
  p3 += dot(p3, p3.yzx + 33.33);
  float hash = fract((p3.x + p3.y) * p3.z);
  return (mod(hash, 1.0) - 0.5) * noise;
}
#endif

#if COMPOSITE >= 2
float rounded_box(vec2 p, vec4 box, float r) {
  vec2 q = max(box.xy - p, p - box.zw) + r;
  return length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - r;
}

float bar_distance(vec2 p) {
  bool left = p.x < 0.5 * (bar.x + bar.z);
  bool top = p.y < 0.5 * (bar.y + bar.w);
  float r = top ? (left ? radii.x : radii.y) : (left ? radii.w : radii.z);
  if (r >= 0.0) {
    return rounded_box(p, bar, r);
  }
  // Outer corners extend into the end margins; inner corners extend into the desktop.
  float side = left ? bar.x - p.x : p.x - bar.z;
  vec2 q = top ? vec2(side, bar.y - p.y) : vec2(p.y - bar.w, side);
  float arc = -r - length(max(vec2(-q.x, q.y) - r, 0.0));
  return max(arc, max(q.x + r, q.y));
}

float shell_distance(vec2 p) {
  float frame = style.x;
  float d = bar_distance(p);
  if (frame > 0.0) {
    // A flush bar replaces the corresponding side of the hole.
    bool flush = bar.y <= frame && bar.x <= frame && bar.z >= extent.x - frame;
    float top = flush ? max(frame, bar.w) : frame;
    float r = abs(p.x < 0.5 * extent.x ? radii.w : radii.z);
    float hole = -rounded_box(p, vec4(frame, top, extent - frame), r);
    d = flush ? hole : min(d, hole);
  }
  if (card.z > 0.0) {
    float y = p.y - bar.w;
    float x = max(card.x - p.x, p.x - card.y);
    float k = min(card.w, min(0.5 * card.z, 0.5 * (card.y - card.x)));
    // Join the outward and inward quarter circles at the side tangent.
    vec2 end = vec2(x, y - card.z) + k;
    float panel = length(max(end, 0.0)) + min(max(end.x, end.y), 0.0) - k;
    if (y < k) {
      bool left = p.x < 0.5 * (max(card.x, bar.x) + min(card.y, bar.z));
      float inset = left ? card.x - bar.x : bar.z - card.y;
      if (inset < 0.0) {
        // A wider card has a rounded shoulder and an inverted fillet against the bar end.
        float r = min(k, -0.5 * inset);
        float side = max(bar.x - p.x, p.x - bar.z);
        float neck = max(side - r, r - length(max(vec2(r - side, r + y), 0.0)));
        float shoulder = rounded_box(p, vec4(card.x, bar.w, card.y, bar.w + card.z), r);
        panel = min(shoulder, max(neck, y - card.z));
      } else {
        float flare = min(k, inset);
        panel = max(max(x - flare, y - card.z), flare - length(max(vec2(flare - x, flare - y), 0.0)));
      }
    }
    // Extend the card into the host, but never through the opposite edge.
    d = min(d, max(panel, bar.y - p.y));
  }
  return d;
}

float shell_shadow(vec2 p) {
  float reach = shadow.z;
  if (reach <= 0.0) {
    return clamp(0.5 - shell_distance(p), 0.0, 1.0);
  }
  if (shadow.w != 0.0) {
    if (any(lessThan(p, bar.xy - reach)) || any(greaterThan(p, bar.zw + reach))) {
      return 0.0;
    }
    return roundedBoxShadow(bar.xy, bar.zw, p, 0.5 * reach, radii.x);
  }
  // Approximate the compound silhouette by a half-plane at its nearest edge, with the same sigma.
  float d = shell_distance(p);
  return d > reach ? 0.0 : 0.5 - 0.5 * erf(vec2(d * sqrt(2.0) / reach)).x;
}

vec4 shell_pixel(vec4 backdrop) {
  vec2 p = (mat3(local) * vec3(gl_FragCoord.xy, 1.0)).xy;
  bool tiled = mask_box.z > 0.0;
  vec3 mask;
  if (tiled) {
    mask = texture(shell_mask, (p - mask_box.xy) / mask_box.zw).rgb;
  } else {
    float d = shell_distance(p);
    mask.r = clamp(0.5 - d, 0.0, 1.0);
    mask.g = mask.r - clamp(0.5 - d - style.y, 0.0, 1.0);
    mask.b = mask.r < 1.0 && shadow_color.a > 0.0 ? shell_shadow(p - shadow.xy) : 0.0;
  }
  vec4 fill = tint + backdrop * (1.0 - tint.a);
  vec4 pixel = fill * mask.r + (outline - fill * outline.a) * mask.g;
  pixel += shadow_color * ((1.0 - mask.r) * mask.b);
  return tiled ? pixel : pixel * clamp(style.z - p.y + 0.5, 0.0, 1.0);
}
#endif

vec4 sample_texel(vec2 uv) { return texture(tex, clamp(uv, sample_bounds.xy, sample_bounds.zw)); }

void main() {
#if COMPOSITE == 3
  out_color = shell_pixel(vec4(0.0)) * alpha;
#else
  vec2 uv = v_texcoord / 2.0;

  vec4 sum = sample_texel(uv + vec2(-halfpixel.x * 2.0, 0.0) * radius);

  sum += sample_texel(uv + vec2(-halfpixel.x, halfpixel.y) * radius) * 2.0;
  sum += sample_texel(uv + vec2(0.0, halfpixel.y * 2.0) * radius);
  sum += sample_texel(uv + vec2(halfpixel.x, halfpixel.y) * radius) * 2.0;
  sum += sample_texel(uv + vec2(halfpixel.x * 2.0, 0.0) * radius);
  sum += sample_texel(uv + vec2(halfpixel.x, -halfpixel.y) * radius) * 2.0;
  sum += sample_texel(uv + vec2(0.0, -halfpixel.y * 2.0) * radius);
  sum += sample_texel(uv + vec2(-halfpixel.x, -halfpixel.y) * radius) * 2.0;

  vec4 color = sum / 12.0;

#if EFFECTS
  float color_alpha = color.a;
  // Blur controls are defined for gamma-encoded content. Convert FP16 linear
  // work-buffer samples so HDR rendering preserves the SDR blur appearance.
  if (linear == TRANSFER_FUNCTION_GAMMA22 && color_alpha != 0.0) {
    color.rgb = pow(max(color.rgb / color_alpha, vec3(0.0)), vec3(1.0 / 2.2)) * color_alpha;
  } else if (linear == TRANSFER_FUNCTION_SRGB && color_alpha != 0.0) {
    color.rgb = linear_color_to_srgb(max(color.rgb / color_alpha, vec3(0.0))) * color_alpha;
  }
  // Do *not* transpose the combined matrix when multiplying
  color = brightnessMatrix() * contrastMatrix() * saturationMatrix() * color;
  color.xyz += noiseAmount(v_texcoord);
  if (linear == TRANSFER_FUNCTION_GAMMA22 && color_alpha != 0.0) {
    color.rgb = pow(max(color.rgb / color_alpha, vec3(0.0)), vec3(2.2)) * color_alpha;
  } else if (linear == TRANSFER_FUNCTION_SRGB && color_alpha != 0.0) {
    color.rgb = srgb_color_to_linear(color.rgb / color_alpha) * color_alpha;
  }
#endif

#if COMPOSITE
  if (clamp_level != 0) {
    color = clamp(color, 0.0, 1.0);
  }
#if CORNERS
  float quad_corner_alpha =
      corner_alpha(size, position, false, radius_top_left, radius_top_right, radius_bottom_left, radius_bottom_right);
  float clip_corner_alpha = corner_alpha(
      clip_size, clip_position, clip_inside == 0, clip_radius_top_left, clip_radius_top_right, clip_radius_bottom_left,
      clip_radius_bottom_right
  );
  out_color = color * alpha * quad_corner_alpha * clip_corner_alpha;
#elif COMPOSITE == 2
  out_color = shell_pixel(color) * alpha;
#else
  out_color = color * alpha;
#endif
#else
  out_color = color;
#endif
#endif
}
