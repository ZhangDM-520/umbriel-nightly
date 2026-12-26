#include "render/fx_renderer/fx_renderer.h"

#include "render/fx_renderer/util.h"
#include "render/pass.h"
#include "render/tracy.h"
#include "umbrielfx/render/fx_renderer/fx_offscreen_buffers.h"
#include "umbrielfx/render/fx_renderer/fx_renderer.h"
#include "umbrielfx/render/pass.h"
#include "util/time.h"

#include <assert.h>
#include <drm_fourcc.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <umbrielfx/render/effect.h>
#include <unistd.h>
#include <wlr/backend.h>
#include <wlr/render/allocator.h>
#include <wlr/render/interface.h>
#include <wlr/types/wlr_output.h>
#include <wlr/util/box.h>
#include <wlr/util/log.h>
#include <xf86drm.h>

static const struct wlr_renderer_impl renderer_impl;
static const struct wlr_render_timer_impl render_timer_impl;

bool wlr_renderer_is_fx(struct wlr_renderer* wlr_renderer) { return wlr_renderer->impl == &renderer_impl; }

struct fx_renderer* fx_get_renderer(struct wlr_renderer* wlr_renderer) {
  assert(wlr_renderer_is_fx(wlr_renderer));
  struct fx_renderer* renderer = wl_container_of(wlr_renderer, renderer, wlr_renderer);
  return renderer;
}

void fx_renderer_set_allocator(struct wlr_renderer* wlr_renderer, struct wlr_allocator* allocator) {
  struct fx_renderer* renderer = fx_get_renderer(wlr_renderer);
  renderer->allocator = allocator;
}

bool wlr_render_timer_is_fx(struct wlr_render_timer* timer) { return timer->impl == &render_timer_impl; }

struct fx_render_timer* fx_get_render_timer(struct wlr_render_timer* wlr_timer) {
  assert(wlr_render_timer_is_fx(wlr_timer));
  struct fx_render_timer* timer = wl_container_of(wlr_timer, timer, base);
  return timer;
}

static const struct wlr_drm_format_set*
fx_get_texture_formats(struct wlr_renderer* wlr_renderer, uint32_t buffer_caps) {
  struct fx_renderer* renderer = fx_get_renderer(wlr_renderer);
  if (buffer_caps & WLR_BUFFER_CAP_DMABUF) {
    return &renderer->vk->dmabuf_texture_formats;
  } else if (buffer_caps & WLR_BUFFER_CAP_DATA_PTR) {
    return &renderer->vk->shm_formats;
  } else {
    return NULL;
  }
}

static const struct wlr_drm_format_set* fx_get_render_formats(struct wlr_renderer* wlr_renderer) {
  struct fx_renderer* renderer = fx_get_renderer(wlr_renderer);
  return &renderer->vk->dmabuf_render_formats;
}

static int fx_get_drm_fd(struct wlr_renderer* wlr_renderer) {
  struct fx_renderer* renderer = fx_get_renderer(wlr_renderer);
  return renderer->drm_fd >= 0 ? renderer->drm_fd : renderer->vk->drm_fd;
}

static void fx_renderer_destroy(struct wlr_renderer* wlr_renderer) {
  struct fx_renderer* renderer = fx_get_renderer(wlr_renderer);
  fx_effect_shader_unref(renderer->animation_shadow_horizontal);
  fx_effect_shader_unref(renderer->animation_shadow_vertical);

  if (renderer->vk != NULL && renderer->vk->dev != VK_NULL_HANDLE) {
    vkDeviceWaitIdle(renderer->vk->dev);
  }

  struct fx_texture *tex, *tex_tmp;
  wl_list_for_each_safe(tex, tex_tmp, &renderer->textures, link) { fx_texture_destroy(tex); }

  struct fx_lut_texture *lut, *lut_tmp;
  wl_list_for_each_safe(lut, lut_tmp, &renderer->lut_textures, link) { fx_lut_texture_destroy(lut); }

  struct fx_offscreen_buffers *fbos, *fbos_tmp;
  wl_list_for_each_safe(fbos, fbos_tmp, &renderer->offscreen_buffers, link) { fx_offscreen_buffers_destroy(fbos); }

  while (!wl_list_empty(&renderer->buffers)) {
    struct fx_framebuffer* buffer = wl_container_of(renderer->buffers.next, buffer, link);
    if (buffer->owned && buffer->buffer != NULL) {
      wlr_buffer_drop(buffer->buffer);
    } else {
      fx_framebuffer_destroy(buffer);
    }
  }

  fx_vk_image_destroy(&renderer->dummy_tex);
  fx_vk_ubo_ring_destroy(&renderer->ubo_ring);
  fx_vk_shaders_destroy(&renderer->shaders);
  fx_vk_device_destroy(renderer->vk);

  if (renderer->drm_fd >= 0) {
    close(renderer->drm_fd);
  }

  free(renderer);
}

static struct wlr_render_pass* begin_buffer_pass_with_output(
    struct wlr_renderer* wlr_renderer, struct wlr_buffer* wlr_buffer, const struct wlr_buffer_pass_options* options,
    struct fx_offscreen_buffers* output_buffers, enum wlr_color_transfer_function pq_sdr_transfer,
    bool offscreen_composition
) {
  struct fx_renderer* renderer = fx_get_renderer(wlr_renderer);

  struct fx_render_timer* timer = NULL;
  if (options->timer) {
    timer = fx_get_render_timer(options->timer);
    clock_gettime(CLOCK_MONOTONIC, &timer->cpu_start);
  }

  struct fx_framebuffer* buffer = fx_framebuffer_get_or_create(renderer, wlr_buffer);
  if (!buffer) {
    return NULL;
  }

  struct fx_render_pass* pass = fx_begin_buffer_pass(
      buffer, NULL, timer, options->signal_timeline, options->signal_point, options->color_transform,
      output_buffers, pq_sdr_transfer, offscreen_composition
  );
  if (!pass) {
    return NULL;
  }

  return &pass->base;
}

static struct wlr_render_pass* begin_buffer_pass(
    struct wlr_renderer* wlr_renderer, struct wlr_buffer* wlr_buffer, const struct wlr_buffer_pass_options* options
) {
  struct wlr_render_pass* pass = begin_buffer_pass_with_output(
      wlr_renderer, wlr_buffer, options, NULL, WLR_COLOR_TRANSFER_FUNCTION_GAMMA22, false
  );
  if (pass != NULL && options->signal_timeline == NULL) {
    fx_get_render_pass(pass)->implicit_sync_target = true;
  }
  return pass;
}

static struct wlr_render_pass* begin_output_buffer_pass(
    struct wlr_output* output, struct wlr_buffer* buffer, const struct wlr_buffer_pass_options* options,
    bool offscreen_composition
) {
  if (output == NULL || buffer == NULL || output->renderer == NULL || !wlr_renderer_is_fx(output->renderer)) {
    return NULL;
  }

  const struct wlr_buffer_pass_options default_options = {0};
  if (options == NULL) {
    options = &default_options;
  }

  struct fx_offscreen_buffers* output_buffers = NULL;
  if (options->color_transform != NULL || offscreen_composition) {
    output_buffers = fx_offscreen_buffers_try_get(output);
    if (output_buffers != NULL) {
      output_buffers->allocator = output->allocator;
      if (options->color_transform != NULL) {
        output_buffers->sdr_composition_valid = false;
      } else {
        output_buffers->blend_valid = false;
        output_buffers->sdr_capture_generation = 0;
      }
    } else if (offscreen_composition) {
      return NULL;
    }
  } else {
    fx_offscreen_buffers_invalidate_blend(output);
  }

  struct wlr_render_pass* pass = begin_buffer_pass_with_output(
      output->renderer, buffer, options, output_buffers, fx_output_get_sdr_transfer_function(output),
      offscreen_composition
  );
  if (pass != NULL) {
    fx_get_render_pass(pass)->output_target = true;
  }
  return pass;
}

struct wlr_render_pass* fx_renderer_begin_output_buffer_pass(
    struct wlr_output* output, struct wlr_buffer* buffer, const struct wlr_buffer_pass_options* options
) {
  return begin_output_buffer_pass(output, buffer, options, false);
}

struct wlr_render_pass* fx_renderer_begin_offscreen_output_buffer_pass(
    struct wlr_output* output, struct wlr_buffer* buffer, const struct wlr_buffer_pass_options* options
) {
  return begin_output_buffer_pass(output, buffer, options, true);
}

bool fx_renderer_ignores_implicit_fences(struct wlr_renderer* renderer) {
  return renderer == NULL || !wlr_renderer_is_fx(renderer);
}

void fx_renderer_set_nvidia_sync_workaround(struct wlr_renderer* renderer, bool enabled) {
  fx_get_renderer(renderer)->nvidia_sync_workaround = enabled;
}

void fx_renderer_set_corner_shape(struct wlr_renderer* renderer, enum fx_corner_shape shape) {
  fx_get_renderer(renderer)->corner_shape = shape;
}

static struct wlr_render_timer* fx_render_timer_create(struct wlr_renderer* wlr_renderer) {
  struct fx_renderer* renderer = fx_get_renderer(wlr_renderer);
  struct fx_render_timer* timer = calloc(1, sizeof(*timer));
  if (!timer) {
    return NULL;
  }
  timer->base.impl = &render_timer_impl;
  timer->renderer = renderer;
  return &timer->base;
}

static int fx_get_render_time(struct wlr_render_timer* wlr_timer) {
  struct fx_render_timer* timer = fx_get_render_timer(wlr_timer);
  int64_t cpu_nsec_total = timespec_to_nsec(&timer->cpu_end) - timespec_to_nsec(&timer->cpu_start);
  return (int)cpu_nsec_total;
}

static void fx_render_timer_destroy(struct wlr_render_timer* wlr_timer) {
  struct fx_render_timer* timer = wl_container_of(wlr_timer, timer, base);
  free(timer);
}

static const struct wlr_renderer_impl renderer_impl = {
    .destroy = fx_renderer_destroy,
    .get_texture_formats = fx_get_texture_formats,
    .get_render_formats = fx_get_render_formats,
    .get_drm_fd = fx_get_drm_fd,
    .texture_from_buffer = fx_texture_from_buffer,
    .begin_buffer_pass = begin_buffer_pass,
    .render_timer_create = fx_render_timer_create,
};

static const struct wlr_render_timer_impl render_timer_impl = {
    .get_duration_ns = fx_get_render_time,
    .destroy = fx_render_timer_destroy,
};

static struct wlr_renderer* fx_renderer_create_vk(struct fx_vk_device* vk) {
  struct fx_renderer* renderer = calloc(1, sizeof(*renderer));
  if (renderer == NULL) {
    return NULL;
  }

  wlr_renderer_init(&renderer->wlr_renderer, &renderer_impl, WLR_BUFFER_CAP_DMABUF | WLR_BUFFER_CAP_DATA_PTR);
  renderer->wlr_renderer.color_encodings = 0;
  renderer->wlr_renderer.features.input_color_transform = true;
  renderer->wlr_renderer.features.output_color_transform =
      wlr_drm_format_set_get(&vk->dmabuf_render_formats, DRM_FORMAT_ABGR16161616F) != NULL;

  wl_list_init(&renderer->buffers);
  wl_list_init(&renderer->textures);
  wl_list_init(&renderer->offscreen_buffers);
  wl_list_init(&renderer->lut_textures);

  renderer->vk = vk;
  renderer->drm_fd = -1;
  renderer->nvidia_sync_workaround = true;
  renderer->corner_shape = FX_CORNER_SHAPE_SMOOTH;

  if (!fx_vk_shaders_init(&renderer->shaders, vk)) {
    wlr_log(WLR_ERROR, "Failed to initialize Vulkan shaders");
    goto error;
  }

  if (!fx_vk_ubo_ring_init(&renderer->ubo_ring, vk, 4 * 1024 * 1024)) {
    wlr_log(WLR_ERROR, "Failed to initialize Vulkan UBO ring");
    goto error;
  }

  if (!fx_vk_image_create_2d(
          vk, 1, 1, DRM_FORMAT_ABGR8888, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
          &renderer->dummy_tex
      )) {
    wlr_log(WLR_ERROR, "Failed to create Vulkan dummy texture");
    goto error;
  }

  const uint32_t white = 0xFFFFFFFF;
  if (!fx_vk_image_upload_shm(&renderer->dummy_tex, &white, 4, 0, 0, 1, 1)) {
    wlr_log(WLR_ERROR, "Failed to upload Vulkan dummy texture");
    goto error;
  }

  int drm_fd = fx_get_drm_fd(&renderer->wlr_renderer);
  uint64_t cap_syncobj_timeline = 0;
  if (drm_fd >= 0 && vk->has_external_semaphore_fd
      && drmGetCap(drm_fd, DRM_CAP_SYNCOBJ_TIMELINE, &cap_syncobj_timeline) == 0) {
    renderer->wlr_renderer.features.timeline = cap_syncobj_timeline != 0;
  }

  wlr_log(WLR_INFO, "Created umbrielfx Vulkan renderer");
  return &renderer->wlr_renderer;

error:
  fx_vk_image_destroy(&renderer->dummy_tex);
  fx_vk_ubo_ring_destroy(&renderer->ubo_ring);
  fx_vk_shaders_destroy(&renderer->shaders);
  free(renderer);
  return NULL;
}

static struct wlr_renderer* renderer_autocreate(struct wlr_backend* backend, int drm_fd) {
  bool own_drm_fd = false;
  bool has_render_device_env = getenv("WLR_RENDER_DRM_DEVICE") != NULL;
  const char* force_sw_env = getenv("WLR_RENDERER_FORCE_SOFTWARE");
  bool force_software =
      force_sw_env != NULL && force_sw_env[0] != '\0' && strcmp(force_sw_env, "0") != 0;
  bool explicit_drm_fd = drm_fd >= 0 || has_render_device_env;

  if (drm_fd < 0 && !force_software && (backend != NULL || has_render_device_env)) {
    if (!open_preferred_drm_fd(backend, &drm_fd, &own_drm_fd) && has_render_device_env) {
      return NULL;
    }
  }

  struct fx_vk_device* vk = fx_vk_device_create(drm_fd);
  if (vk == NULL && !explicit_drm_fd && drm_fd >= 0) {
    /* Auto-opened DRM node did not match any Vulkan ICD (e.g. lavapipe); retry without DRM FD,
     * but retain the DRM FD for GBM DMA-BUF allocation if a software device was selected. */
    vk = fx_vk_device_create(-1);
    if (vk != NULL && vk->is_software && vk->drm_fd < 0) {
      vk->drm_fd = fcntl(drm_fd, F_DUPFD_CLOEXEC, 0);
    }
  }
  if (own_drm_fd && drm_fd >= 0) {
    close(drm_fd);
  }
  if (vk == NULL) {
    wlr_log(WLR_ERROR, "Could not initialize Vulkan device");
    return NULL;
  }

  struct wlr_renderer* renderer = fx_renderer_create_vk(vk);
  if (!renderer) {
    wlr_log(WLR_ERROR, "Failed to create the FX Vulkan renderer");
    fx_vk_device_destroy(vk);
    return NULL;
  }

  return renderer;
}

struct wlr_renderer* fx_renderer_create_with_drm_fd(int drm_fd) {
  assert(drm_fd >= 0);
  return renderer_autocreate(NULL, drm_fd);
}

struct wlr_renderer* fx_renderer_create_with_drm_fd_gbm(int drm_fd) {
  assert(drm_fd >= 0);
  return renderer_autocreate(NULL, drm_fd);
}

struct wlr_renderer* fx_renderer_create(struct wlr_backend* backend) { return renderer_autocreate(backend, -1); }
