#include "render/fx_renderer/fx_renderer.h"

#include "render/pass.h"
#include "umbrielfx/render/fx_renderer/fx_offscreen_buffers.h"
#include "umbrielfx/render/fx_renderer/fx_renderer.h"

#include <assert.h>
#include <drm_fourcc.h>
#include <stdlib.h>
#include <wlr/render/interface.h>
#include <wlr/render/pass.h>
#include <wlr/types/wlr_buffer.h>
#include <wlr/util/log.h>

static const struct wlr_texture_impl texture_impl;

bool wlr_texture_is_fx(struct wlr_texture* wlr_texture) { return wlr_texture->impl == &texture_impl; }

struct fx_texture* fx_get_texture(struct wlr_texture* wlr_texture) {
  assert(wlr_texture_is_fx(wlr_texture));
  struct fx_texture* texture = wl_container_of(wlr_texture, texture, wlr_texture);
  return texture;
}

static bool fx_texture_update_from_buffer(
    struct wlr_texture* wlr_texture, struct wlr_buffer* buffer, const pixman_region32_t* damage
) {
  struct fx_texture* texture = fx_get_texture(wlr_texture);

  if (texture->drm_format == DRM_FORMAT_INVALID || !texture->owns_image) {
    return false;
  }

  void* data = NULL;
  uint32_t format = DRM_FORMAT_INVALID;
  size_t stride = 0;
  if (!wlr_buffer_begin_data_ptr_access(buffer, WLR_BUFFER_DATA_PTR_ACCESS_READ, &data, &format, &stride)) {
    return false;
  }

  if (format != texture->drm_format) {
    wlr_buffer_end_data_ptr_access(buffer);
    return false;
  }

  const struct fx_vk_format* fmt = fx_vk_format_from_drm(texture->drm_format);
  if (fmt == NULL) {
    wlr_buffer_end_data_ptr_access(buffer);
    return false;
  }

  int rects_len = 0;
  pixman_box32_t* rects = pixman_region32_rectangles(damage, &rects_len);
  bool ok = true;
  for (int i = 0; i < rects_len; i++) {
    pixman_box32_t rect = rects[i];
    int width = rect.x2 - rect.x1;
    int height = rect.y2 - rect.y1;
    if (width <= 0 || height <= 0) {
      continue;
    }
    const uint8_t* src = (const uint8_t*)data + (size_t)rect.y1 * stride + (size_t)rect.x1 * fmt->bytes_per_pixel;
    if (!fx_vk_image_upload_shm(&texture->image, src, (uint32_t)stride, rect.x1, rect.y1, width, height)) {
      ok = false;
      break;
    }
  }

  wlr_buffer_end_data_ptr_access(buffer);
  return ok;
}

void fx_texture_destroy(struct fx_texture* texture) {
  wl_list_remove(&texture->link);
  if (texture->buffer != NULL) {
    if (texture->locked_buffer != NULL) {
      wlr_buffer_unlock(texture->locked_buffer);
    }
  } else if (texture->owns_image) {
    fx_vk_image_destroy(&texture->image);
  }
  free(texture);
}

static bool
fx_texture_read_pixels(struct wlr_texture* wlr_texture, const struct wlr_texture_read_pixels_options* options) {
  struct fx_texture* texture = fx_get_texture(wlr_texture);
  if (texture->capture_blocked) {
    return false;
  }

  struct wlr_box src;
  wlr_texture_read_pixels_options_get_src_box(options, wlr_texture, &src);

  struct fx_vk_image* img = texture->buffer != NULL ? &texture->buffer->image : &texture->image;
  void* dst = wlr_texture_read_pixel_options_get_data(options);
  uint32_t target_fmt = options->format != DRM_FORMAT_INVALID ? options->format : img->drm_format;
  if (target_fmt == img->drm_format) {
    return fx_vk_image_readback(img, dst, options->stride, src.x, src.y, src.width, src.height);
  }

  struct fx_vk_image tmp = {0};
  if (!fx_vk_image_create_2d(
          img->vk, src.width, src.height, target_fmt,
          VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, &tmp)) {
    return false;
  }

  VkCommandBuffer cmd = fx_vk_begin_oneshot(img->vk);
  if (cmd == VK_NULL_HANDLE) {
    fx_vk_image_destroy(&tmp);
    return false;
  }

  VkImageLayout prev_layout = img->layout;
  fx_vk_image_transition(
      img, cmd, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
      VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_WRITE_BIT,
      VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_READ_BIT
  );
  fx_vk_image_transition(
      &tmp, cmd, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
      VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, 0,
      VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT
  );

  VkImageBlit blit = {
      .srcSubresource = {.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT, .layerCount = 1},
      .srcOffsets = {{src.x, src.y, 0}, {src.x + src.width, src.y + src.height, 1}},
      .dstSubresource = {.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT, .layerCount = 1},
      .dstOffsets = {{0, 0, 0}, {src.width, src.height, 1}},
  };
  vkCmdBlitImage(
      cmd, img->image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
      tmp.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit, VK_FILTER_NEAREST
  );

  if (prev_layout != VK_IMAGE_LAYOUT_UNDEFINED) {
    fx_vk_image_transition(
        img, cmd, prev_layout,
        VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_READ_BIT,
        VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT
    );
  }

  bool ok = fx_vk_end_oneshot(img->vk, cmd);
  if (ok) {
    ok = fx_vk_image_readback(&tmp, dst, options->stride, 0, 0, src.width, src.height);
  }
  fx_vk_image_destroy(&tmp);
  return ok;
}

static uint32_t fx_texture_preferred_read_format(struct wlr_texture* wlr_texture) {
  struct fx_texture* texture = fx_get_texture(wlr_texture);
  return texture->has_alpha ? DRM_FORMAT_ARGB8888 : DRM_FORMAT_XRGB8888;
}

static void texture_handle_buffer_destroy(struct wlr_texture* wlr_texture) {
  fx_texture_destroy(fx_get_texture(wlr_texture));
}

static const struct wlr_texture_impl texture_impl = {
    .update_from_buffer = fx_texture_update_from_buffer,
    .read_pixels = fx_texture_read_pixels,
    .preferred_read_format = fx_texture_preferred_read_format,
    .destroy = texture_handle_buffer_destroy,
};

static struct fx_texture* fx_texture_create(struct fx_renderer* renderer, uint32_t width, uint32_t height) {
  struct fx_texture* texture = calloc(1, sizeof(struct fx_texture));
  if (texture == NULL) {
    wlr_log_errno(WLR_ERROR, "Allocation failed");
    return NULL;
  }
  wlr_texture_init(&texture->wlr_texture, &renderer->wlr_renderer, &texture_impl, width, height);
  texture->fx_renderer = renderer;
  wl_list_insert(&renderer->textures, &texture->link);
  return texture;
}

static struct wlr_texture* fx_texture_from_pixels(
    struct wlr_renderer* wlr_renderer, uint32_t drm_format, uint32_t stride, uint32_t width, uint32_t height,
    const void* data
) {
  struct fx_renderer* renderer = fx_get_renderer(wlr_renderer);

  const struct fx_vk_format* fmt = fx_vk_format_from_drm(drm_format);
  if (fmt == NULL) {
    wlr_log(WLR_ERROR, "Unsupported pixel format 0x%" PRIX32, drm_format);
    return NULL;
  }

  struct fx_texture* texture = fx_texture_create(renderer, width, height);
  if (texture == NULL) {
    return NULL;
  }

  const VkImageUsageFlags usage =
      VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
  if (!fx_vk_image_create_2d(renderer->vk, (int)width, (int)height, drm_format, usage, &texture->image)) {
    wl_list_remove(&texture->link);
    free(texture);
    return NULL;
  }

  if (!fx_vk_image_upload_shm(&texture->image, data, stride, 0, 0, (int)width, (int)height)) {
    fx_vk_image_destroy(&texture->image);
    wl_list_remove(&texture->link);
    free(texture);
    return NULL;
  }

  texture->owns_image = true;
  texture->has_alpha = fmt->has_alpha;
  texture->drm_format = drm_format;
  return &texture->wlr_texture;
}

struct wlr_texture* fx_texture_from_framebuffer(
    struct fx_renderer* renderer, struct fx_framebuffer* buffer, struct wlr_buffer* locked_buffer
) {
  int width = buffer->buffer != NULL ? buffer->buffer->width : buffer->image.width;
  int height = buffer->buffer != NULL ? buffer->buffer->height : buffer->image.height;

  struct fx_texture* texture = fx_texture_create(renderer, (uint32_t)width, (uint32_t)height);
  if (texture == NULL) {
    return NULL;
  }

  texture->buffer = buffer;
  texture->image = buffer->image;
  texture->owns_image = false;
  texture->drm_format = DRM_FORMAT_INVALID;
  texture->has_alpha = buffer->image.has_alpha;
  texture->locked_buffer = locked_buffer != NULL ? wlr_buffer_lock(locked_buffer) : NULL;
  return &texture->wlr_texture;
}

bool fx_framebuffer_copy(
    struct fx_framebuffer* target, struct fx_framebuffer* source, enum wlr_color_transfer_function transfer_function,
    enum wlr_color_transfer_function target_tf
) {
  if (target->buffer == NULL) {
    return false;
  }
  struct fx_renderer* renderer = target->renderer;
  struct wlr_texture* texture = fx_texture_from_framebuffer(renderer, source, source->buffer);
  if (texture == NULL) {
    return false;
  }

  struct wlr_render_pass* pass = wlr_renderer_begin_buffer_pass(&renderer->wlr_renderer, target->buffer, NULL);
  if (pass == NULL) {
    wlr_texture_destroy(texture);
    return false;
  }
  fx_get_render_pass(pass)->implicit_sync_target = false;
  fx_get_render_pass(pass)->sdr_tf = target_tf;

  struct wlr_box box = {
      .width = target->buffer->width,
      .height = target->buffer->height,
  };
  wlr_render_pass_add_texture(
      pass,
      &(struct wlr_render_texture_options){
          .texture = texture,
          .dst_box = box,
          .filter_mode = WLR_SCALE_FILTER_NEAREST,
          .blend_mode = WLR_RENDER_BLEND_MODE_NONE,
          .transfer_function = transfer_function,
      }
  );
  bool ok = wlr_render_pass_submit(pass);
  wlr_texture_destroy(texture);
  return ok;
}

static bool update_sdr_capture_buffer(struct fx_framebuffer* output_buffer) {
  struct fx_offscreen_buffers* output_buffers = output_buffer->output_buffers;
  struct fx_framebuffer* blend_buffer = output_buffer->blend_buffer;
  struct fx_framebuffer** capture_buffer = &output_buffer->sdr_capture_buffer;
  if (output_buffers != NULL) {
    if (output_buffer->output_generation != 0
        && output_buffers->sdr_capture_generation == output_buffer->output_generation
        && output_buffers->sdr_capture_buffer != NULL
        && output_buffers->sdr_capture_buffer->buffer != NULL
        && output_buffers->sdr_capture_buffer->buffer->width == output_buffer->buffer->width
        && output_buffers->sdr_capture_buffer->buffer->height == output_buffer->buffer->height
        && output_buffers->sdr_capture_buffer->drm_format == output_buffer->drm_format) {
      return true;
    }
    if (!output_buffers->blend_valid || output_buffer->output_generation != output_buffers->blend_generation) {
      return false;
    }
    blend_buffer = output_buffers->blend_buffer;
    capture_buffer = &output_buffers->sdr_capture_buffer;
  } else if (output_buffer->sdr_capture_valid) {
    return true;
  }
  if (blend_buffer == NULL) {
    return false;
  }
  if (*capture_buffer != NULL && (*capture_buffer)->buffer != NULL && (*capture_buffer)->buffer->n_locks > 0) {
    wlr_log(WLR_DEBUG, "SDR capture buffer is still in use");
    return false;
  }

  struct fx_renderer* renderer = output_buffer->renderer;
  uint32_t format = output_buffer->drm_format;
  struct wlr_allocator* allocator = output_buffers != NULL ? output_buffers->allocator : renderer->allocator;
  if (allocator == NULL) {
    return false;
  }

  bool failed = false;
  fx_framebuffer_get_or_create_custom(
      renderer, allocator, output_buffer->buffer->width, output_buffer->buffer->height, format, capture_buffer, &failed
  );
  if (failed || *capture_buffer == NULL) {
    return false;
  }
  if (output_buffers != NULL) {
    output_buffers->sdr_capture_generation = 0;
  } else {
    (*capture_buffer)->sdr_capture_parent = output_buffer;
  }

  bool valid = fx_framebuffer_copy(
      *capture_buffer, blend_buffer, WLR_COLOR_TRANSFER_FUNCTION_EXT_LINEAR, output_buffer->sdr_capture_tf
  );
  if (output_buffers != NULL) {
    output_buffers->sdr_capture_generation = valid ? output_buffer->output_generation : 0;
  } else {
    output_buffer->sdr_capture_valid = valid;
  }
  return valid;
}

static struct wlr_texture* fx_texture_from_dmabuf(struct wlr_renderer* wlr_renderer, struct wlr_buffer* wlr_buffer) {
  struct fx_renderer* renderer = fx_get_renderer(wlr_renderer);
  struct fx_framebuffer* buffer = fx_framebuffer_get_or_create(renderer, wlr_buffer);
  if (buffer == NULL) {
    return NULL;
  }

  struct fx_framebuffer* texture_buffer = buffer;
  if (buffer->effect_capture_valid && buffer->effect_capture_buffer != NULL) {
    texture_buffer = buffer->effect_capture_buffer;
  } else if (buffer->capture_protected) {
    struct wlr_texture* texture = fx_texture_from_framebuffer(renderer, buffer, buffer->buffer);
    if (texture != NULL) {
      fx_get_texture(texture)->capture_blocked = true;
    }
    return texture;
  } else if (buffer->capture_sdr) {
    if (!update_sdr_capture_buffer(buffer)) {
      return NULL;
    }
    texture_buffer =
        buffer->output_buffers != NULL ? buffer->output_buffers->sdr_capture_buffer : buffer->sdr_capture_buffer;
  }
  return fx_texture_from_framebuffer(renderer, texture_buffer, texture_buffer->buffer);
}

struct wlr_texture* fx_texture_from_buffer(struct wlr_renderer* wlr_renderer, struct wlr_buffer* buffer) {
  struct fx_renderer* renderer = fx_get_renderer(wlr_renderer);

  void* data = NULL;
  uint32_t format = DRM_FORMAT_INVALID;
  size_t stride = 0;
  struct wlr_dmabuf_attributes dmabuf;
  if (wlr_buffer_get_dmabuf(buffer, &dmabuf) || fx_framebuffer_lookup(renderer, buffer) != NULL) {
    return fx_texture_from_dmabuf(&renderer->wlr_renderer, buffer);
  } else if (wlr_buffer_begin_data_ptr_access(buffer, WLR_BUFFER_DATA_PTR_ACCESS_READ, &data, &format, &stride)) {
    struct wlr_texture* tex = fx_texture_from_pixels(wlr_renderer, format, stride, buffer->width, buffer->height, data);
    wlr_buffer_end_data_ptr_access(buffer);
    return tex;
  } else {
    return NULL;
  }
}
