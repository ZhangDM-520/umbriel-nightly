#include "corner_shape_glsl_src.h"
#include "render/fx_renderer/corner_shape.h"
#include "render/fx_renderer/effect.h"
#include "render/fx_renderer/fx_renderer.h"
#include "render/vk/vk_pipeline.h"

#include <ctype.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wlr/util/log.h>

_Static_assert(FX_AUDIO_BANDS == 64, "audio shader coordinates require 64 bands");

static const char kHeader[] =
    "#version 450\n"
    "layout(location = 0) in vec2 v_texcoord;\n"
    "layout(location = 0) out vec4 frag_color;\n"
    "#define texture2D texture\n"
    "#define sin(x) sin(mod((x), 6.283185307179586))\n"
    "#define cos(x) cos(mod((x), 6.283185307179586))\n"
    "layout(set = 0, binding = 2) uniform sampler2D umbriel_texture;\n"
    "layout(set = 0, binding = 3) uniform sampler2D umbriel_incoming_texture;\n"
    "layout(set = 0, binding = 4) uniform sampler2D umbriel_previous_texture;\n"
    "layout(set = 0, binding = 5) uniform sampler2D umbriel_audio_bands;\n"
    "layout(set = 0, binding = 6) uniform sampler2D umbriel_raw_texture;\n"
    "layout(set = 0, binding = 7) uniform sampler2D umbriel_blurred_texture;\n";

static const char kPreambleHelpers[] =
    "float umbriel_audio_available() { return umbriel_audio_ready; }\n"
    "float umbriel_audio_entry(float index) {\n"
    "  return texture(umbriel_audio_bands, vec2((index + 0.5) / 64.0, 0.5)).r;\n"
    "}\n"
    "float umbriel_audio_spectrum(float position) {\n"
    "  float index = clamp(position, 0.0, 1.0) * 63.0;\n"
    "  float low = floor(index);\n"
    "  return mix(umbriel_audio_entry(low), umbriel_audio_entry(min(low + 1.0, 63.0)), index - low);\n"
    "}\n"
    "vec4 umbriel_sample(vec2 uv) {\n"
    "  if (any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0)))) return vec4(0.0);\n"
    "  vec2 p = (vec3(uv, 1.0) * umbriel_sample_matrix).xy;\n"
    "  if (any(lessThan(p, vec2(0.0))) || any(greaterThan(p, vec2(1.0)))) return vec4(0.0);\n"
    "  return texture(umbriel_texture, p);\n"
    "}\n"
    "vec4 umbriel_sample_incoming(vec2 uv) {\n"
    "  if (any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0)))) return vec4(0.0);\n"
    "  vec2 p = (vec3(uv, 1.0) * umbriel_sample_matrix).xy;\n"
    "  if (any(lessThan(p, vec2(0.0))) || any(greaterThan(p, vec2(1.0)))) return vec4(0.0);\n"
    "  return texture(umbriel_incoming_texture, p);\n"
    "}\n"
    "vec4 umbriel_sample_previous(vec2 uv) {\n"
    "  if (any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0)))) return vec4(0.0);\n"
    "  vec2 p = (vec3(uv, 1.0) * umbriel_previous_sample_matrix).xy;\n"
    "  if (any(lessThan(p, vec2(0.0))) || any(greaterThan(p, vec2(1.0)))) return vec4(0.0);\n"
    "  return texture(umbriel_previous_texture, p);\n"
    "}\n"
    "vec4 umbriel_palette_at(float t) {\n"
    "  if (umbriel_palette_count <= 0) return vec4(0.0);\n"
    "  float span = float(umbriel_palette_count);\n"
    "  float scaled = fract(t) * span;\n"
    "  float index = floor(scaled);\n"
    "  float next = mod(index + 1.0, span);\n"
    "  vec4 from = umbriel_palette[0];\n"
    "  vec4 to = umbriel_palette[0];\n"
    "  for (int i = 0; i < 4; i++) {\n"
    "    if (i >= umbriel_palette_count) break;\n"
    "    if (float(i) == index) from = umbriel_palette[i];\n"
    "    if (float(i) == next) to = umbriel_palette[i];\n"
    "  }\n"
    "  return mix(from, to, scaled - index);\n"
    "}\n";

static const char kAnimationSection[] =
    "#define umbriel_clamped_progress clamp(umbriel_progress, 0.0, 1.0)\n";
static const char kAnimationSuffix[] = "\nvoid main() { frag_color = animation(v_texcoord); }\n";

static const char kBorderSection[] =
    "float umbriel_border_distance(vec2 uv) {\n"
    "  vec2 half_size = umbriel_border_hole.zw * umbriel_size * 0.5;\n"
    "  vec2 p = (uv - umbriel_border_hole.xy) * umbriel_size - half_size;\n"
    "  float r = p.y < 0.0 ? (p.x < 0.0 ? umbriel_border_radius.x : umbriel_border_radius.y)\n"
    "                      : (p.x < 0.0 ? umbriel_border_radius.w : umbriel_border_radius.z);\n"
    "  r = min(r, min(half_size.x, half_size.y));\n"
    "  return umbriel_rounded_rect_distance(p, half_size, r);\n"
    "}\n";
static const char kBorderSuffix[] =
    "\nvoid main() {\n"
    "  vec4 c = border(v_texcoord);\n"
    "  frag_color = c * smoothstep(-0.5, 0.5, umbriel_border_distance(v_texcoord) * umbriel_scale);\n"
    "}\n";

static const char kMaskSection[] =
    "float umbriel_mask(vec2 uv) {\n"
    "  vec2 half_size = umbriel_size * 0.5;\n"
    "  vec2 p = uv * umbriel_size - half_size;\n"
    "  float r = p.y < 0.0 ? (p.x < 0.0 ? umbriel_corner_radius.x : umbriel_corner_radius.y)\n"
    "                      : (p.x < 0.0 ? umbriel_corner_radius.w : umbriel_corner_radius.z);\n"
    "  r = min(r, min(half_size.x, half_size.y));\n"
    "  float d = umbriel_rounded_rect_distance(p, half_size, r);\n"
    "  return 1.0 - smoothstep(-0.5, 0.5, d * umbriel_scale);\n"
    "}\n";
static const char kWindowSuffix[] =
    "\nvoid main() { frag_color = mix(umbriel_sample_backdrop(v_texcoord), "
    "window(v_texcoord), umbriel_apply_mask ? umbriel_mask(v_texcoord) : 1.0); }\n";

static const char kBackdropSection[] =
    "vec4 umbriel_sample_backdrop(vec2 uv) {\n"
    "  vec2 p = (vec3(uv, 1.0) * umbriel_raw_sample_matrix).xy;\n"
    "  return texture(umbriel_raw_texture, clamp(p, umbriel_backdrop_bounds.xy, umbriel_backdrop_bounds.zw));\n"
    "}\n"
    "vec4 umbriel_sample_blurred(vec2 uv) {\n"
    "  vec2 p = (vec3(uv, 1.0) * umbriel_blurred_sample_matrix).xy;\n"
    "  return texture(umbriel_blurred_texture, clamp(p, umbriel_blurred_bounds.xy, umbriel_blurred_bounds.zw));\n"
    "}\n";
static const char kBackdropSuffix[] = "\nvoid main() { frag_color = backdrop(v_texcoord); }\n";
static const char kScreenSuffix[] = "\nvoid main() { frag_color = screen(v_texcoord); }\n";
static const char kCursorSuffix[] =
    "\nvoid main() { frag_color = mix(umbriel_sample(v_texcoord), cursor(v_texcoord), umbriel_mask(v_texcoord)); }\n";

static const char* kind_name(enum fx_effect_kind kind) {
  switch (kind) {
  case FX_EFFECT_ANIMATION:
    return "animation";
  case FX_EFFECT_BORDER:
    return "border";
  case FX_EFFECT_WINDOW:
    return "window";
  case FX_EFFECT_BACKDROP:
    return "backdrop";
  case FX_EFFECT_SCREEN:
    return "screen";
  case FX_EFFECT_CURSOR:
    return "cursor";
  }
  return "effect";
}

static void kind_sections(enum fx_effect_kind kind, const char** section, const char** extra, const char** suffix) {
  *extra = "";
  switch (kind) {
  case FX_EFFECT_ANIMATION:
    *section = kAnimationSection;
    *suffix = kAnimationSuffix;
    return;
  case FX_EFFECT_BORDER:
    *section = kBorderSection;
    *suffix = kBorderSuffix;
    return;
  case FX_EFFECT_WINDOW:
    *section = kMaskSection;
    *extra = kBackdropSection;
    *suffix = kWindowSuffix;
    return;
  case FX_EFFECT_BACKDROP:
    *section = kBackdropSection;
    *suffix = kBackdropSuffix;
    return;
  case FX_EFFECT_SCREEN:
    *section = "";
    *suffix = kScreenSuffix;
    return;
  case FX_EFFECT_CURSOR:
    *section = kMaskSection;
    *suffix = kCursorSuffix;
    return;
  }
  *section = "";
  *suffix = "";
}

static void destroy_vk_resources(struct fx_effect_shader* shader) {
  if (shader->renderer == NULL || shader->renderer->vk == NULL || shader->renderer->vk->dev == VK_NULL_HANDLE) {
    return;
  }
  VkDevice dev = shader->renderer->vk->dev;
  for (unsigned i = 0; i < shader->pipeline_count; i++) {
    if (shader->pipelines[i].pipeline != VK_NULL_HANDLE) {
      vkDestroyPipeline(dev, shader->pipelines[i].pipeline, NULL);
      shader->pipelines[i].pipeline = VK_NULL_HANDLE;
    }
  }
  free(shader->pipelines);
  shader->pipelines = NULL;
  shader->pipeline_count = 0;
  shader->pipeline_cap = 0;
  if (shader->frag_module != VK_NULL_HANDLE) {
    vkDestroyShaderModule(dev, shader->frag_module, NULL);
    shader->frag_module = VK_NULL_HANDLE;
  }
}

static void effect_renderer_destroy(struct wl_listener* listener, void* data) {
  (void)data;
  struct fx_effect_shader* shader = wl_container_of(listener, shader, destroy);
  destroy_vk_resources(shader);
  shader->renderer = NULL;
  wl_list_remove(&shader->destroy.link);
}

struct fx_effect_shader* fx_effect_shader_ref(struct fx_effect_shader* shader) {
  if (shader != NULL) {
    shader->references++;
  }
  return shader;
}

bool fx_effect_shader_append_pass(struct fx_effect_shader* shader, struct fx_effect_shader* pass) {
  if (shader == NULL
      || pass == NULL
      || shader == pass
      || shader->references != 1
      || shader->pass_count >= FX_MATERIAL_MAX_PASSES - 1
      || pass->pass_count != 0
      || (shader->kind != FX_EFFECT_WINDOW && shader->kind != FX_EFFECT_BACKDROP)
      || pass->kind != shader->kind
      || pass->renderer != shader->renderer) {
    return false;
  }
  shader->passes[shader->pass_count++] = fx_effect_shader_ref(pass);
  shader->uses_history |= pass->uses_history;
  shader->uses_blur |= pass->uses_blur;
  return true;
}

void fx_effect_shader_set_shape_preserving(struct fx_effect_shader* shader, bool shape_preserving) {
  if (shader != NULL) {
    shader->shape_preserving = shape_preserving;
  }
}

void fx_effect_shader_set_bounded(struct fx_effect_shader* shader, bool bounded) {
  if (shader != NULL) {
    shader->bounded = bounded;
  }
}

void fx_effect_shader_set_backdrop_input(struct fx_effect_shader* shader, int radius, int passes, int padding) {
  if (shader == NULL || shader->kind != FX_EFFECT_BACKDROP) {
    return;
  }
  shader->backdrop_radius = fminf(16, fmaxf(0, radius));
  shader->backdrop_passes = fminf(5, fmaxf(1, passes));
  shader->backdrop_padding = fminf(256, fmaxf(0, padding));
  for (unsigned i = 0; i < shader->pass_count; ++i) {
    fx_effect_shader_set_backdrop_input(shader->passes[i], radius, passes, padding);
  }
}

struct blur_data fx_effect_shader_backdrop_blur(const struct fx_effect_shader* shader, float scale) {
  return (struct blur_data){
      .radius = shader->backdrop_radius * scale,
      .num_passes = shader->backdrop_passes,
      .brightness = 1,
      .contrast = 1,
      .saturation = 1,
  };
}

int fx_effect_shader_backdrop_support(const struct fx_effect_shader* shader, float scale) {
  if (shader == NULL || shader->kind != FX_EFFECT_BACKDROP) {
    return 0;
  }
  struct blur_data blur = fx_effect_shader_backdrop_blur(shader, scale);
  return (int)ceilf(shader->backdrop_padding * scale) + blur_data_calc_size(&blur);
}

enum fx_effect_kind fx_effect_shader_kind(const struct fx_effect_shader* shader) { return shader->kind; }

void fx_effect_shader_unref(struct fx_effect_shader* shader) {
  if (shader == NULL || --shader->references != 0) {
    return;
  }
  if (shader->renderer != NULL) {
    destroy_vk_resources(shader);
    wl_list_remove(&shader->destroy.link);
  }
  for (unsigned i = 0; i < shader->pass_count; ++i) {
    fx_effect_shader_unref(shader->passes[i]);
  }
  free(shader->pipelines);
  free(shader);
}

VkPipeline fx_effect_shader_get_pipeline(
    struct fx_effect_shader* shader, VkFormat color_format, enum fx_vk_blend_mode blend
) {
  if (shader == NULL || shader->renderer == NULL || shader->frag_module == VK_NULL_HANDLE) {
    return VK_NULL_HANDLE;
  }
  for (unsigned i = 0; i < shader->pipeline_count; i++) {
    if (shader->pipelines[i].format == color_format && shader->pipelines[i].blend == blend) {
      return shader->pipelines[i].pipeline;
    }
  }
  if (shader->pipeline_count == shader->pipeline_cap) {
    unsigned new_cap = shader->pipeline_cap == 0 ? 8 : shader->pipeline_cap * 2;
    struct fx_effect_pipeline_entry* next = realloc(shader->pipelines, new_cap * sizeof(*next));
    if (next == NULL) {
      return VK_NULL_HANDLE;
    }
    shader->pipelines = next;
    shader->pipeline_cap = new_cap;
  }
  VkPipeline pipe = fx_vk_create_graphics_pipeline(
      shader->renderer->vk, shader->renderer->shaders.vert, shader->frag_module, color_format, blend
  );
  if (pipe == VK_NULL_HANDLE) {
    return VK_NULL_HANDLE;
  }
  shader->pipelines[shader->pipeline_count++] = (struct fx_effect_pipeline_entry){
      .format = color_format,
      .blend = blend,
      .pipeline = pipe,
  };
  return pipe;
}

const struct fx_effect_uniform* fx_effect_shader_uniform(const struct fx_effect_shader* shader, const char* name) {
  for (unsigned i = 0; i < shader->uniform_count; i++) {
    if (strcmp(shader->uniforms[i].name, name) == 0) {
      return &shader->uniforms[i];
    }
  }
  return NULL;
}

bool fx_effect_shader_reads(const struct fx_effect_shader* shader, const char* uniform) {
  if (shader == NULL) {
    return false;
  }
  if (fx_effect_shader_uniform(shader, uniform) != NULL) {
    return true;
  }
  for (unsigned i = 0; i < shader->pass_count; ++i) {
    if (fx_effect_shader_reads(shader->passes[i], uniform)) {
      return true;
    }
  }
  return false;
}

bool fx_effect_shader_uses_history(const struct fx_effect_shader* shader) {
  return shader != NULL && shader->uses_history;
}

bool fx_effect_shader_cacheable(const struct fx_effect_shader* shader) {
  return shader != NULL
      && !fx_effect_shader_uses_history(shader)
      && !fx_effect_shader_reads(shader, "umbriel_audio_bands")
      && !fx_effect_shader_reads(shader, "umbriel_audio_ready");
}

void fx_effect_shader_bind_uniform_data(
    struct fx_effect_shader* shader, const char* name, enum fx_uniform_type type, unsigned element_count,
    const void* data, size_t data_bytes
) {
  struct fx_effect_uniform* cached = (struct fx_effect_uniform*)fx_effect_shader_uniform(shader, name);
  if (cached == NULL) {
    return;
  }
  const unsigned components = fx_uniform_components(type);
  const size_t component_bytes = type == FX_UNIFORM_INT || type == FX_UNIFORM_BOOL ? sizeof(int32_t) : sizeof(float);
  const size_t capacity = data_bytes / component_bytes / components;
  if (cached->type != type || element_count == 0 || element_count > capacity || data == NULL) {
    if (!cached->warned) {
      cached->warned = true;
      wlr_log(
          WLR_ERROR, "Effect uniform '%s' does not match the program's declaration or its own storage; ignoring it",
          name
      );
    }
    return;
  }
  const unsigned active_count = cached->count;
  const unsigned count = element_count < active_count ? element_count : active_count;
  if (element_count > active_count) {
    if (!cached->warned) {
      cached->warned = true;
      wlr_log(
          WLR_INFO, "Effect shader '%s': uniform '%s' supplies %u elements, the program reads %u; binding %u",
          shader->label, name, element_count, active_count, active_count
      );
    }
  }
  const size_t elem_bytes = components * component_bytes;
  const uint8_t* src = (const uint8_t*)data;
  for (unsigned i = 0; i < count; i++) {
    size_t dst_off = (size_t)cached->offset + (size_t)i * cached->stride;
    if (dst_off + elem_bytes <= sizeof(shader->ubo_data)) {
      memcpy(shader->ubo_data + dst_off, src + (size_t)i * elem_bytes, elem_bytes);
    }
  }
}

void fx_effect_shader_bind_uniform(struct fx_effect_shader* shader, const struct fx_uniform* uniform) {
  const bool integer = uniform->type == FX_UNIFORM_INT || uniform->type == FX_UNIFORM_BOOL;
  fx_effect_shader_bind_uniform_data(
      shader, uniform->name, uniform->type, uniform->count,
      integer ? (const void*)uniform->ints : (const void*)uniform->floats,
      integer ? sizeof(uniform->ints) : sizeof(uniform->floats)
  );
}

static void reset_optional_uniforms(struct fx_effect_shader* shader) {
  static const struct fx_uniform defaults[] = {
      {.name = "umbriel_palette_count", .type = FX_UNIFORM_INT, .count = 1},
      {.name = "umbriel_time", .type = FX_UNIFORM_FLOAT, .count = 1},
  };
  for (size_t i = 0; i < sizeof(defaults) / sizeof(defaults[0]); i++) {
    fx_effect_shader_bind_uniform(shader, &defaults[i]);
  }
}

static void reset_screen_uniforms(struct fx_effect_shader* shader, const struct fx_animation_parameters* parameters) {
  if (shader->kind != FX_EFFECT_SCREEN) {
    return;
  }
  static const float zeros[FX_UNIFORM_FLOATS_MAX] = {0};
  for (unsigned i = 0; i < shader->uniform_count; i++) {
    const struct fx_effect_uniform* cached = &shader->uniforms[i];
    if (strncmp(cached->name, "umbriel_", 8) == 0 && strcmp(cached->name, "umbriel_live_available") != 0) {
      continue;
    }
    enum fx_uniform_type type = cached->type;
    if (type != FX_UNIFORM_FLOAT && type != FX_UNIFORM_VEC2 && type != FX_UNIFORM_VEC3 && type != FX_UNIFORM_VEC4) {
      continue;
    }
    const unsigned capacity = FX_UNIFORM_FLOATS_MAX / fx_uniform_components(type);
    const unsigned count = cached->count < capacity ? cached->count : capacity;
    bool supplied = false;
    for (unsigned j = 0; j < parameters->uniform_count && j < FX_UNIFORMS_MAX; j++) {
      const struct fx_uniform* uniform = &parameters->uniforms[j];
      if (strcmp(uniform->name, cached->name) == 0
          && uniform->type == type
          && uniform->count >= count
          && uniform->count <= capacity) {
        supplied = true;
        break;
      }
    }
    if (!supplied) {
      fx_effect_shader_bind_uniform_data(shader, cached->name, type, count, zeros, sizeof(zeros));
    }
  }
}

void fx_effect_shader_bind_parameters(
    struct fx_effect_shader* shader, const struct fx_animation_parameters* parameters
) {
  reset_optional_uniforms(shader);
  reset_screen_uniforms(shader, parameters);
  for (unsigned i = 0; i < parameters->uniform_count && i < FX_UNIFORMS_MAX; i++) {
    fx_effect_shader_bind_uniform(shader, &parameters->uniforms[i]);
  }
}

// std140 UBO builder for built-in + hoisted user uniforms.
struct ubo_builder {
  struct fx_effect_shader* shader;
  char glsl[8192];
  size_t glsl_len;
  uint32_t offset;
};

static uint32_t align_up(uint32_t val, uint32_t align) {
  return (val + align - 1) & ~(align - 1);
}

static void ubo_append_glsl(struct ubo_builder* b, const char* fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  if (b->glsl_len < sizeof(b->glsl)) {
    int n = vsnprintf(b->glsl + b->glsl_len, sizeof(b->glsl) - b->glsl_len, fmt, ap);
    if (n > 0) {
      size_t rem = sizeof(b->glsl) - b->glsl_len - 1;
      b->glsl_len += (size_t)n < rem ? (size_t)n : rem;
    }
  }
  va_end(ap);
}

static void ubo_add_mat3(struct ubo_builder* b, const char* name) {
  b->offset = align_up(b->offset, 16);
  ubo_append_glsl(b, "  mat3 %s;\n", name);
  b->offset += 48; // 3 columns * 16 bytes in std140
}

static const char* uniform_type_glsl(enum fx_uniform_type type) {
  switch (type) {
  case FX_UNIFORM_FLOAT:
    return "float";
  case FX_UNIFORM_VEC2:
    return "vec2";
  case FX_UNIFORM_VEC3:
    return "vec3";
  case FX_UNIFORM_VEC4:
    return "vec4";
  case FX_UNIFORM_INT:
    return "int";
  case FX_UNIFORM_BOOL:
    return "bool";
  }
  return "float";
}

static void ubo_add_field(
    struct ubo_builder* b, const char* name, enum fx_uniform_type type, unsigned count, bool is_array, bool register_cache
) {
  uint32_t align = 4;
  uint32_t elem_size = 4;
  switch (type) {
  case FX_UNIFORM_FLOAT:
  case FX_UNIFORM_INT:
  case FX_UNIFORM_BOOL:
    align = 4;
    elem_size = 4;
    break;
  case FX_UNIFORM_VEC2:
    align = 8;
    elem_size = 8;
    break;
  case FX_UNIFORM_VEC3:
    align = 16;
    elem_size = 12;
    break;
  case FX_UNIFORM_VEC4:
    align = 16;
    elem_size = 16;
    break;
  }
  uint32_t stride = is_array ? 16 : elem_size;
  if (is_array) {
    align = 16;
  }
  b->offset = align_up(b->offset, align);
  uint32_t field_off = b->offset;
  if (is_array) {
    ubo_append_glsl(b, "  %s %s[%u];\n", uniform_type_glsl(type), name, count);
    b->offset += stride * count;
  } else {
    ubo_append_glsl(b, "  %s %s;\n", uniform_type_glsl(type), name);
    b->offset += elem_size;
  }
  if (register_cache && b->shader->uniform_count < FX_EFFECT_UNIFORM_CACHE && strlen(name) < FX_UNIFORM_NAME_MAX) {
    struct fx_effect_uniform* u = &b->shader->uniforms[b->shader->uniform_count++];
    memset(u, 0, sizeof(*u));
    strcpy(u->name, name);
    u->type = type;
    u->count = count;
    u->offset = field_off;
    u->stride = stride;
  }
}

static bool parse_uniform_type(const char* tok, enum fx_uniform_type* out) {
  if (strcmp(tok, "float") == 0) {
    *out = FX_UNIFORM_FLOAT;
    return true;
  }
  if (strcmp(tok, "vec2") == 0) {
    *out = FX_UNIFORM_VEC2;
    return true;
  }
  if (strcmp(tok, "vec3") == 0) {
    *out = FX_UNIFORM_VEC3;
    return true;
  }
  if (strcmp(tok, "vec4") == 0) {
    *out = FX_UNIFORM_VEC4;
    return true;
  }
  if (strcmp(tok, "int") == 0) {
    *out = FX_UNIFORM_INT;
    return true;
  }
  if (strcmp(tok, "bool") == 0) {
    *out = FX_UNIFORM_BOOL;
    return true;
  }
  return false;
}

static bool source_mentions(const char* src, const char* ident) {
  size_t len = strlen(ident);
  const char* p = src;
  while ((p = strstr(p, ident)) != NULL) {
    bool left_ok = (p == src) || (!isalnum((unsigned char)p[-1]) && p[-1] != '_');
    bool right_ok = (!isalnum((unsigned char)p[len]) && p[len] != '_');
    if (left_ok && right_ok) {
      return true;
    }
    p += len;
  }
  return false;
}

// Hoists top-level `uniform <type> <name>([N]);` declarations from user GLSL
// into the std140 UBO block, replacing them with spaces (preserving newlines).
static char* hoist_user_uniforms(const char* source, struct ubo_builder* b) {
  size_t len = strlen(source);
  char* clean = malloc(len + 1);
  if (clean == NULL) {
    return NULL;
  }
  memcpy(clean, source, len + 1);

  char* p = clean;
  while (*p != '\0') {
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') {
      p++;
    }
    if (strncmp(p, "uniform", 7) == 0 && isspace((unsigned char)p[7])) {
      char* stmt_start = p;
      char* q = p + 7;
      while (*q == ' ' || *q == '\t') q++;
      // Optional precision qualifier
      if (strncmp(q, "highp", 5) == 0 && isspace((unsigned char)q[5])) {
        q += 5;
        while (*q == ' ' || *q == '\t') q++;
      } else if (strncmp(q, "mediump", 7) == 0 && isspace((unsigned char)q[7])) {
        q += 7;
        while (*q == ' ' || *q == '\t') q++;
      } else if (strncmp(q, "lowp", 4) == 0 && isspace((unsigned char)q[4])) {
        q += 4;
        while (*q == ' ' || *q == '\t') q++;
      }
      char type_tok[32] = {0};
      size_t ti = 0;
      while (isalnum((unsigned char)*q) && ti + 1 < sizeof(type_tok)) {
        type_tok[ti++] = *q++;
      }
      enum fx_uniform_type utype;
      if (parse_uniform_type(type_tok, &utype)) {
        while (*q == ' ' || *q == '\t') q++;
        char name_tok[64] = {0};
        size_t ni = 0;
        while ((isalnum((unsigned char)*q) || *q == '_') && ni + 1 < sizeof(name_tok)) {
          name_tok[ni++] = *q++;
        }
        while (*q == ' ' || *q == '\t') q++;
        unsigned count = 1;
        bool is_array = false;
        if (*q == '[') {
          is_array = true;
          q++;
          count = (unsigned)strtoul(q, &q, 10);
          if (count == 0) count = 1;
          while (*q && *q != ']') q++;
          if (*q == ']') q++;
          while (*q == ' ' || *q == '\t') q++;
        }
        if (*q == ';' && ni > 0) {
          q++;
          if (fx_effect_shader_uniform(b->shader, name_tok) == NULL) {
            ubo_add_field(b, name_tok, utype, count, is_array, true);
          }
          for (char* r = stmt_start; r < q; r++) {
            if (*r != '\n') *r = ' ';
          }
          p = q;
          continue;
        }
      }
    }
    while (*p != '\0' && *p != '\n') p++;
  }
  return clean;
}

struct fx_effect_shader* fx_effect_shader_create(
    struct wlr_renderer* renderer, enum fx_effect_kind kind, const char* source, const char* label
) {
  if (source == NULL || !wlr_renderer_is_fx(renderer)) {
    return NULL;
  }
  const char* section = NULL;
  const char* extra = NULL;
  const char* suffix = NULL;
  kind_sections(kind, &section, &extra, &suffix);
  const bool corners = section == kBorderSection || section == kMaskSection;
  const char* corner_define = corners ? FX_CORNER_SHAPE_GLSL_DEFINE : "";
  const char* corner_shape = corners ? corner_shape_glsl_src : "";
  struct fx_renderer* fx = fx_get_renderer(renderer);

  struct fx_effect_shader* shader = calloc(1, sizeof(*shader));
  if (shader == NULL) {
    return NULL;
  }
  shader->renderer = fx;
  snprintf(shader->label, sizeof(shader->label), "%s", label != NULL ? label : "");
  shader->kind = kind;
  shader->references = 1;

  struct ubo_builder b = {.shader = shader};
  ubo_append_glsl(&b, "layout(set = 0, binding = 1, std140) uniform EffectUBO {\n");
  ubo_add_field(&b, "umbriel_corner_shape", FX_UNIFORM_INT, 1, false, true);
  ubo_add_mat3(&b, "umbriel_sample_matrix");
  ubo_add_mat3(&b, "umbriel_previous_sample_matrix");
  ubo_add_mat3(&b, "umbriel_raw_sample_matrix");
  ubo_add_mat3(&b, "umbriel_blurred_sample_matrix");
  ubo_add_field(&b, "umbriel_size", FX_UNIFORM_VEC2, 1, false, true);
  ubo_add_field(&b, "umbriel_expand", FX_UNIFORM_VEC2, 1, false, true);
  ubo_add_field(&b, "umbriel_scale", FX_UNIFORM_FLOAT, 1, false, true);
  ubo_add_field(&b, "umbriel_time", FX_UNIFORM_FLOAT, 1, false, source_mentions(source, "umbriel_time"));
  ubo_add_field(&b, "umbriel_audio_ready", FX_UNIFORM_FLOAT, 1, false, source_mentions(source, "umbriel_audio_ready") || source_mentions(source, "umbriel_audio_available"));
  ubo_add_field(&b, "umbriel_palette_count", FX_UNIFORM_INT, 1, false, true);
  ubo_add_field(&b, "umbriel_palette", FX_UNIFORM_VEC4, 4, true, true);
  ubo_add_field(&b, "umbriel_progress", FX_UNIFORM_FLOAT, 1, false, true);
  ubo_add_field(&b, "umbriel_linear_progress", FX_UNIFORM_FLOAT, 1, false, true);
  ubo_add_field(&b, "umbriel_direction", FX_UNIFORM_FLOAT, 1, false, true);
  ubo_add_field(&b, "umbriel_apply_mask", FX_UNIFORM_BOOL, 1, false, true);
  ubo_add_field(&b, "umbriel_random_seed", FX_UNIFORM_VEC4, 1, false, true);
  ubo_add_field(&b, "umbriel_border_hole", FX_UNIFORM_VEC4, 1, false, true);
  ubo_add_field(&b, "umbriel_border_radius", FX_UNIFORM_VEC4, 1, false, true);
  ubo_add_field(&b, "umbriel_corner_radius", FX_UNIFORM_VEC4, 1, false, true);
  ubo_add_field(&b, "umbriel_backdrop_bounds", FX_UNIFORM_VEC4, 1, false, true);
  ubo_add_field(&b, "umbriel_blurred_bounds", FX_UNIFORM_VEC4, 1, false, true);
  ubo_add_field(&b, "umbriel_pointer", FX_UNIFORM_VEC2, 1, false, true);
  ubo_add_field(&b, "umbriel_pointer_count", FX_UNIFORM_INT, 1, false, true);
  ubo_add_field(&b, "umbriel_pointer_history", FX_UNIFORM_VEC4, 8, true, source_mentions(source, "umbriel_pointer_history"));
  ubo_add_field(&b, "umbriel_pointer_path", FX_UNIFORM_VEC4, 64, true, source_mentions(source, "umbriel_pointer_path"));

  char* clean_source = hoist_user_uniforms(source, &b);
  if (clean_source == NULL) {
    free(shader);
    return NULL;
  }
  ubo_append_glsl(&b, "};\n");
  shader->ubo_size = align_up(b.offset, 16);
  if (shader->ubo_size > sizeof(shader->ubo_data)) {
    wlr_log(
        WLR_ERROR, "Effect shader '%s' UBO size (%zu) exceeds maximum (%zu); rejecting",
        shader->label, shader->ubo_size, sizeof(shader->ubo_data)
    );
    free(clean_source);
    free(shader);
    return NULL;
  }

  static const char line[] = "#line 1\n";
  const size_t length = sizeof(kHeader)
      + b.glsl_len
      + sizeof(kPreambleHelpers)
      + strlen(corner_define)
      + strlen(corner_shape)
      + strlen(section)
      + strlen(extra)
      + sizeof(line)
      + strlen(clean_source)
      + strlen(suffix)
      + 1;
  char* fragment = malloc(length);
  if (fragment == NULL) {
    free(clean_source);
    free(shader);
    return NULL;
  }
  snprintf(
      fragment, length, "%s%s%s%s%s%s%s%s%s%s",
      kHeader, b.glsl, kPreambleHelpers, corner_define, corner_shape, section, extra, line, clean_source, suffix
  );
  free(clean_source);

  wlr_log(WLR_INFO, "Compiling %s shader: %s", kind_name(kind), label);
  shader->frag_module = fx_vk_compile_glsl_to_module(fx->vk, fragment, false, label);
  free(fragment);
  if (shader->frag_module == VK_NULL_HANDLE) {
    wlr_log(WLR_ERROR, "Animation effect '%s' [%s] rejected; using built-in animation", label, kind_name(kind));
    free(shader);
    return NULL;
  }

  shader->destroy.notify = effect_renderer_destroy;
  wl_signal_add(&renderer->events.destroy, &shader->destroy);

  shader->uses_history = source_mentions(source, "umbriel_previous_texture")
      || source_mentions(source, "umbriel_sample_previous");
  shader->uses_blur = source_mentions(source, "umbriel_blurred_texture")
      || source_mentions(source, "umbriel_sample_blurred");

  if (source_mentions(source, "umbriel_audio_bands") || source_mentions(source, "umbriel_audio_spectrum")) {
    if (shader->uniform_count < FX_EFFECT_UNIFORM_CACHE && fx_effect_shader_uniform(shader, "umbriel_audio_bands") == NULL) {
      struct fx_effect_uniform* u = &shader->uniforms[shader->uniform_count++];
      memset(u, 0, sizeof(*u));
      strcpy(u->name, "umbriel_audio_bands");
      u->type = FX_UNIFORM_INT;
      u->count = 1;
    }
  }

  return shader;
}
