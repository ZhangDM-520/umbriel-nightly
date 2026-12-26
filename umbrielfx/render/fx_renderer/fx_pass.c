#include "render/color.h"
#include "render/fx_renderer/animation_history.h"
#include "render/fx_renderer/corner_shape.h"
#include "render/fx_renderer/effect.h"
#include "render/fx_renderer/fx_renderer.h"
#include "render/fx_renderer/vk_shader_ubos.h"
#include "render/pass.h"
#include "render/tracy.h"
#include "render/vk/vk_device.h"
#include "render/vk/vk_image.h"
#include "render/vk/vk_pipeline.h"
#include "render/vk/vk_shaders.h"
#include "umbrielfx/render/fx_renderer/fx_offscreen_buffers.h"
#include "umbrielfx/render/fx_renderer/fx_renderer.h"
#include "umbrielfx/types/fx/blur_data.h"
#include "umbrielfx/types/wlr_scene.h"
#include "util/matrix.h"

#include <assert.h>
#include <drm_fourcc.h>
#include <errno.h>
#include <linux/dma-buf.h>
#include <math.h>
#include <pixman.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>
#include <vulkan/vulkan.h>
#include <wlr/render/allocator.h>
#include <wlr/render/drm_syncobj.h>
#include <wlr/types/wlr_output.h>
#include <wlr/util/log.h>
#include <wlr/util/region.h>
#include <wlr/util/transform.h>

// Source decode selectors shared with tex.frag; they extend wlroots'
// wlr_color_transfer_function values, which stop at BT.1886.
#define FX_TRANSFER_FUNCTION_POWER 32
#define FX_TRANSFER_FUNCTION_LUT 64
#define FX_TRANSFER_FUNCTION_ICC_LUT 128

struct fx_vk_pass_state {
  VkDescriptorSet* desc_sets;
  size_t desc_set_count;
  size_t desc_set_cap;
  VkSemaphore* wait_sems;
  size_t wait_sem_count;
  size_t wait_sem_cap;
  struct fx_vk_image audio_image;
  bool has_audio_image;
  int viewport_w;
  int viewport_h;
};

static void pass_rect_options_get_box(
    const struct wlr_render_rect_options* options, const struct fx_framebuffer* fb, struct wlr_box* box
) {
  if (wlr_box_empty(&options->box)) {
    *box = (struct wlr_box){
        .width = fb->buffer != NULL ? fb->buffer->width : fb->image.width,
        .height = fb->buffer != NULL ? fb->buffer->height : fb->image.height,
    };
  } else {
    *box = options->box;
  }
}

struct fx_vk_sampler_binding {
  struct fx_vk_image* image;
  bool nearest;
};

static inline int fb_width(const struct fx_framebuffer* fb) {
  return fb->buffer != NULL ? fb->buffer->width : fb->image.width;
}

static inline int fb_height(const struct fx_framebuffer* fb) {
  return fb->buffer != NULL ? fb->buffer->height : fb->image.height;
}

static void mat3_affine_to_mat4(float out[16], const float m[9]) {
  memset(out, 0, sizeof(float) * 16);
  out[0] = m[0];
  out[1] = m[3];
  out[3] = m[6];
  out[4] = m[1];
  out[5] = m[4];
  out[7] = m[7];
  out[10] = 1.0F;
  out[12] = m[2];
  out[13] = m[5];
  out[15] = m[8];
}

static void mat3_colmajor_to_mat4(float out[16], const float m[9]) {
  memset(out, 0, sizeof(float) * 16);
  out[0] = m[0];
  out[1] = m[1];
  out[2] = m[2];
  out[4] = m[3];
  out[5] = m[4];
  out[6] = m[5];
  out[8] = m[6];
  out[9] = m[7];
  out[10] = m[8];
  out[15] = 1.0F;
}

static void make_proj_mat4(float out[16], const float proj[9], const struct wlr_box* box) {
  float gl_matrix[9];
  wlr_matrix_identity(gl_matrix);
  wlr_matrix_translate(gl_matrix, box->x, box->y);
  wlr_matrix_scale(gl_matrix, box->width, box->height);
  wlr_matrix_multiply(gl_matrix, proj, gl_matrix);
  mat3_affine_to_mat4(out, gl_matrix);
}

static void make_tex_matrix(float tex_matrix[9], enum wl_output_transform trans, const struct wlr_fbox* box);

static void make_tex_mat4(float out[16], enum wl_output_transform trans, const struct wlr_fbox* box) {
  float tex_matrix[9];
  make_tex_matrix(tex_matrix, trans, box);
  mat3_affine_to_mat4(out, tex_matrix);
}

static inline struct fx_vk_image* fx_texture_vk_image(struct fx_texture* texture) {
  return texture->buffer != NULL ? &texture->buffer->image : &texture->image;
}

static enum fx_vk_blend_mode vk_blend_from_wlr(enum wlr_render_blend_mode mode) {
  return mode == WLR_RENDER_BLEND_MODE_PREMULTIPLIED ? FX_VK_BLEND_PREMULTIPLIED : FX_VK_BLEND_NONE;
}

static void vk_pass_destroy_wait_sems(struct fx_vk_device* vk, struct fx_vk_pass_state* state) {
  if (state == NULL) {
    return;
  }
  for (size_t i = 0; i < state->wait_sem_count; i++) {
    vkDestroySemaphore(vk->dev, state->wait_sems[i], NULL);
  }
  state->wait_sem_count = 0;
}

static void vk_pass_add_wait_sync_file(struct fx_render_pass* pass, int sync_fd) {
  if (sync_fd < 0) {
    return;
  }
  struct fx_vk_device* vk = pass->buffer->renderer->vk;
  struct fx_vk_pass_state* state = (struct fx_vk_pass_state*)pass->vk_desc_set;
  if (state == NULL || vk->procs.import_semaphore_fd == NULL) {
    close(sync_fd);
    return;
  }
  VkSemaphoreCreateInfo sem_info = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
  VkSemaphore sem = VK_NULL_HANDLE;
  if (vkCreateSemaphore(vk->dev, &sem_info, NULL, &sem) != VK_SUCCESS) {
    close(sync_fd);
    return;
  }
  VkImportSemaphoreFdInfoKHR import_info = {
      .sType = VK_STRUCTURE_TYPE_IMPORT_SEMAPHORE_FD_INFO_KHR,
      .semaphore = sem,
      .flags = VK_SEMAPHORE_IMPORT_TEMPORARY_BIT,
      .handleType = VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_SYNC_FD_BIT,
      .fd = sync_fd,
  };
  if (vk->procs.import_semaphore_fd(vk->dev, &import_info) != VK_SUCCESS) {
    close(sync_fd);
    vkDestroySemaphore(vk->dev, sem, NULL);
    return;
  }
  if (state->wait_sem_count == state->wait_sem_cap) {
    size_t new_cap = state->wait_sem_cap == 0 ? 8 : state->wait_sem_cap * 2;
    VkSemaphore* next = realloc(state->wait_sems, new_cap * sizeof(*next));
    if (next == NULL) {
      vkDestroySemaphore(vk->dev, sem, NULL);
      return;
    }
    state->wait_sems = next;
    state->wait_sem_cap = new_cap;
  }
  state->wait_sems[state->wait_sem_count++] = sem;
}

static bool vk_pass_submit_cmd(struct fx_render_pass* pass, bool export_sync, int* out_sync_fd) {
  if (out_sync_fd != NULL) {
    *out_sync_fd = -1;
  }
  struct fx_renderer* renderer = pass->buffer->renderer;
  struct fx_vk_device* vk = renderer->vk;
  struct fx_vk_pass_state* state = (struct fx_vk_pass_state*)pass->vk_desc_set;
  VkCommandBuffer cmd = (VkCommandBuffer)pass->vk_cmd;
  if (cmd == VK_NULL_HANDLE) {
    return true;
  }
  if (vkEndCommandBuffer(cmd) != VK_SUCCESS) {
    wlr_log(WLR_ERROR, "vkEndCommandBuffer failed");
    return false;
  }

  VkFenceCreateInfo fence_info = {.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
  VkFence fence = VK_NULL_HANDLE;
  if (vkCreateFence(vk->dev, &fence_info, NULL, &fence) != VK_SUCCESS) {
    wlr_log(WLR_ERROR, "vkCreateFence failed");
    return false;
  }

  VkSemaphore signal_sem = VK_NULL_HANDLE;
  VkSemaphoreSubmitInfo signal_sem_info = {0};
  if (export_sync && vk->procs.get_semaphore_fd != NULL) {
    VkExportSemaphoreCreateInfo export_info = {
        .sType = VK_STRUCTURE_TYPE_EXPORT_SEMAPHORE_CREATE_INFO,
        .handleTypes = VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_SYNC_FD_BIT,
    };
    VkSemaphoreCreateInfo sem_info = {
        .sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO,
        .pNext = &export_info,
    };
    if (vkCreateSemaphore(vk->dev, &sem_info, NULL, &signal_sem) == VK_SUCCESS) {
      signal_sem_info = (VkSemaphoreSubmitInfo){
          .sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO,
          .semaphore = signal_sem,
          .stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
      };
    }
  }

  VkSemaphoreSubmitInfo* wait_infos = NULL;
  uint32_t wait_count = 0;
  if (state != NULL && state->wait_sem_count > 0) {
    wait_infos = calloc(state->wait_sem_count, sizeof(*wait_infos));
    if (wait_infos != NULL) {
      wait_count = (uint32_t)state->wait_sem_count;
      for (uint32_t i = 0; i < wait_count; i++) {
        wait_infos[i] = (VkSemaphoreSubmitInfo){
            .sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO,
            .semaphore = state->wait_sems[i],
            .stageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
        };
      }
    }
  }

  VkCommandBufferSubmitInfo cmd_info = {
      .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO,
      .commandBuffer = cmd,
  };
  VkSubmitInfo2 submit_info = {
      .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2,
      .waitSemaphoreInfoCount = wait_count,
      .pWaitSemaphoreInfos = wait_infos,
      .commandBufferInfoCount = 1,
      .pCommandBufferInfos = &cmd_info,
      .signalSemaphoreInfoCount = signal_sem != VK_NULL_HANDLE ? 1 : 0,
      .pSignalSemaphoreInfos = signal_sem != VK_NULL_HANDLE ? &signal_sem_info : NULL,
  };
  VkResult res = vkQueueSubmit2(vk->queue, 1, &submit_info, fence);
  free(wait_infos);

  if (res == VK_SUCCESS && signal_sem != VK_NULL_HANDLE && out_sync_fd != NULL) {
    VkSemaphoreGetFdInfoKHR get_fd_info = {
        .sType = VK_STRUCTURE_TYPE_SEMAPHORE_GET_FD_INFO_KHR,
        .semaphore = signal_sem,
        .handleType = VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_SYNC_FD_BIT,
    };
    int fd = -1;
    if (vk->procs.get_semaphore_fd(vk->dev, &get_fd_info, &fd) == VK_SUCCESS) {
      *out_sync_fd = fd;
    }
  }

  if (res == VK_SUCCESS) {
    res = vkWaitForFences(vk->dev, 1, &fence, VK_TRUE, UINT64_MAX);
  }
  vkDestroyFence(vk->dev, fence, NULL);
  if (signal_sem != VK_NULL_HANDLE) {
    vkDestroySemaphore(vk->dev, signal_sem, NULL);
  }
  vk_pass_destroy_wait_sems(vk, state);

  if (state != NULL && state->desc_set_count > 0) {
    vkFreeDescriptorSets(vk->dev, vk->desc_pool, (uint32_t)state->desc_set_count, state->desc_sets);
    state->desc_set_count = 0;
  }
  fx_vk_ubo_ring_reset(&renderer->ubo_ring);
  return res == VK_SUCCESS;
}

static bool vk_pass_flush_and_rebegin(struct fx_render_pass* pass) {
  if (!vk_pass_submit_cmd(pass, false, NULL)) {
    return false;
  }
  VkCommandBuffer cmd = (VkCommandBuffer)pass->vk_cmd;
  vkResetCommandBuffer(cmd, 0);
  VkCommandBufferBeginInfo begin_info = {
      .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
      .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
  };
  return vkBeginCommandBuffer(cmd, &begin_info) == VK_SUCCESS;
}

static VkDescriptorSet vk_pass_alloc_desc_set(struct fx_render_pass* pass) {
  struct fx_renderer* renderer = pass->buffer->renderer;
  struct fx_vk_device* vk = renderer->vk;
  struct fx_vk_pass_state* state = (struct fx_vk_pass_state*)pass->vk_desc_set;

  VkDescriptorSetAllocateInfo alloc_info = {
      .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
      .descriptorPool = vk->desc_pool,
      .descriptorSetCount = 1,
      .pSetLayouts = &vk->desc_layout,
  };
  VkDescriptorSet ds = VK_NULL_HANDLE;
  VkResult res = vkAllocateDescriptorSets(vk->dev, &alloc_info, &ds);
  if (res == VK_ERROR_OUT_OF_POOL_MEMORY || res == VK_ERROR_FRAGMENTED_POOL) {
    if (!vk_pass_flush_and_rebegin(pass)) {
      return VK_NULL_HANDLE;
    }
    res = vkAllocateDescriptorSets(vk->dev, &alloc_info, &ds);
  }
  if (res != VK_SUCCESS) {
    wlr_log(WLR_ERROR, "vkAllocateDescriptorSets failed: %d", res);
    return VK_NULL_HANDLE;
  }
  if (state != NULL) {
    if (state->desc_set_count == state->desc_set_cap) {
      size_t new_cap = state->desc_set_cap == 0 ? 64 : state->desc_set_cap * 2;
      VkDescriptorSet* next = realloc(state->desc_sets, new_cap * sizeof(*next));
      if (next == NULL) {
        vkFreeDescriptorSets(vk->dev, vk->desc_pool, 1, &ds);
        return VK_NULL_HANDLE;
      }
      state->desc_sets = next;
      state->desc_set_cap = new_cap;
    }
    state->desc_sets[state->desc_set_count++] = ds;
  }
  return ds;
}

static void vk_clear_image(VkCommandBuffer cmd, struct fx_vk_image* img, float r, float g, float b, float a) {
  if (cmd == VK_NULL_HANDLE || img == NULL || img->image == VK_NULL_HANDLE) {
    return;
  }
  fx_vk_image_transition(
      img, cmd, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
      VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT, VK_PIPELINE_STAGE_2_TRANSFER_BIT,
      VK_ACCESS_2_TRANSFER_WRITE_BIT
  );
  VkClearColorValue clear_val = {.float32 = {r, g, b, a}};
  VkImageSubresourceRange range = {
      .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
      .baseMipLevel = 0,
      .levelCount = 1,
      .baseArrayLayer = 0,
      .layerCount = 1,
  };
  vkCmdClearColorImage(cmd, img->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &clear_val, 1, &range);
}

static void vk_draw_quad_pipeline(
    struct fx_render_pass* pass, struct fx_vk_image* target_img, VkPipeline pipeline,
    const struct vk_vert_ubo* vert_ubo, const void* frag_ubo, size_t frag_ubo_size,
    const struct fx_vk_sampler_binding samplers[FX_VK_MAX_SAMPLERS], const struct wlr_box* box,
    const pixman_region32_t* clip
) {
  if (pipeline == VK_NULL_HANDLE || target_img == NULL || target_img->view == VK_NULL_HANDLE || box->width <= 0
      || box->height <= 0) {
    return;
  }

  pixman_region32_t region;
  pixman_region32_init_rect(&region, box->x, box->y, box->width, box->height);
  if (clip != NULL) {
    pixman_region32_intersect(&region, &region, clip);
  }
  pixman_region32_t bounds;
  pixman_region32_init_rect(&bounds, 0, 0, target_img->width, target_img->height);
  pixman_region32_intersect(&region, &region, &bounds);
  pixman_region32_fini(&bounds);

  int rects_len = 0;
  const pixman_box32_t* rects = pixman_region32_rectangles(&region, &rects_len);
  if (rects_len == 0) {
    pixman_region32_fini(&region);
    return;
  }

  struct fx_renderer* renderer = pass->buffer->renderer;
  struct fx_vk_device* vk = renderer->vk;
  VkCommandBuffer cmd = (VkCommandBuffer)pass->vk_cmd;

  static const uint32_t dummy_frag[4] = {0};
  const void* frag_ptr = (frag_ubo != NULL && frag_ubo_size > 0) ? frag_ubo : dummy_frag;
  size_t frag_sz = (frag_ubo != NULL && frag_ubo_size > 0) ? frag_ubo_size : sizeof(dummy_frag);

  VkDescriptorSet ds = vk_pass_alloc_desc_set(pass);
  if (ds == VK_NULL_HANDLE) {
    pixman_region32_fini(&region);
    return;
  }

  uint32_t vert_off = fx_vk_ubo_ring_push(&renderer->ubo_ring, vert_ubo, sizeof(*vert_ubo));
  uint32_t frag_off =
      vert_off != UINT32_MAX ? fx_vk_ubo_ring_push(&renderer->ubo_ring, frag_ptr, frag_sz) : UINT32_MAX;
  if (vert_off == UINT32_MAX || frag_off == UINT32_MAX) {
    if (!vk_pass_flush_and_rebegin(pass)) {
      pixman_region32_fini(&region);
      return;
    }
    ds = vk_pass_alloc_desc_set(pass);
    if (ds == VK_NULL_HANDLE) {
      pixman_region32_fini(&region);
      return;
    }
    vert_off = fx_vk_ubo_ring_push(&renderer->ubo_ring, vert_ubo, sizeof(*vert_ubo));
    frag_off = fx_vk_ubo_ring_push(&renderer->ubo_ring, frag_ptr, frag_sz);
    if (vert_off == UINT32_MAX || frag_off == UINT32_MAX) {
      wlr_log(WLR_ERROR, "UBO ring overflow");
      pixman_region32_fini(&region);
      return;
    }
  }

  if (renderer->dummy_tex.layout != VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL) {
    fx_vk_image_transition(
        &renderer->dummy_tex, cmd, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
        VK_ACCESS_2_MEMORY_WRITE_BIT, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT
    );
  }
  for (int i = 0; i < FX_VK_MAX_SAMPLERS; i++) {
    if (samplers != NULL && samplers[i].image != NULL && samplers[i].image->image != VK_NULL_HANDLE
        && samplers[i].image->layout != VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL) {
      fx_vk_image_transition(
          samplers[i].image, cmd, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
          VK_ACCESS_2_MEMORY_WRITE_BIT, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT
      );
    }
  }
  if (target_img->layout != VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL) {
    fx_vk_image_transition(
        target_img, cmd, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
        VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT,
        VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
        VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT
    );
  } else {
    VkImageMemoryBarrier2 barrier = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
        .srcStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
        .srcAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
        .dstStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
        .dstAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
        .oldLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
        .newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .image = target_img->image,
        .subresourceRange = {
            .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
            .baseMipLevel = 0,
            .levelCount = 1,
            .baseArrayLayer = 0,
            .layerCount = 1,
        },
    };
    VkDependencyInfo dep = {
        .sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
        .imageMemoryBarrierCount = 1,
        .pImageMemoryBarriers = &barrier,
    };
    vkCmdPipelineBarrier2(cmd, &dep);
  }

  VkDescriptorBufferInfo vert_buf_info = {
      .buffer = renderer->ubo_ring.buf,
      .offset = 0,
      .range = sizeof(*vert_ubo),
  };
  VkDescriptorBufferInfo frag_buf_info = {
      .buffer = renderer->ubo_ring.buf,
      .offset = 0,
      .range = frag_sz,
  };
  VkDescriptorImageInfo img_infos[FX_VK_MAX_SAMPLERS];
  VkWriteDescriptorSet writes[2 + FX_VK_MAX_SAMPLERS];
  writes[0] = (VkWriteDescriptorSet){
      .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
      .dstSet = ds,
      .dstBinding = 0,
      .descriptorCount = 1,
      .descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC,
      .pBufferInfo = &vert_buf_info,
  };
  writes[1] = (VkWriteDescriptorSet){
      .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
      .dstSet = ds,
      .dstBinding = 1,
      .descriptorCount = 1,
      .descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC,
      .pBufferInfo = &frag_buf_info,
  };
  for (int i = 0; i < FX_VK_MAX_SAMPLERS; i++) {
    struct fx_vk_image* simg =
        (samplers != NULL && samplers[i].image != NULL && samplers[i].image->view != VK_NULL_HANDLE)
        ? samplers[i].image
        : &renderer->dummy_tex;
    bool nearest = samplers != NULL && samplers[i].nearest;
    img_infos[i] = (VkDescriptorImageInfo){
        .sampler = nearest ? vk->sampler_nearest : vk->sampler_linear,
        .imageView = simg->view,
        .imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
    };
    writes[2 + i] = (VkWriteDescriptorSet){
        .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
        .dstSet = ds,
        .dstBinding = 2 + (uint32_t)i,
        .descriptorCount = 1,
        .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
        .pImageInfo = &img_infos[i],
    };
  }
  vkUpdateDescriptorSets(vk->dev, 2 + FX_VK_MAX_SAMPLERS, writes, 0, NULL);

  VkRenderingAttachmentInfo color_att = {
      .sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
      .imageView = target_img->view,
      .imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
      .loadOp = VK_ATTACHMENT_LOAD_OP_LOAD,
      .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
  };
  VkRenderingInfo render_info = {
      .sType = VK_STRUCTURE_TYPE_RENDERING_INFO,
      .renderArea = {.offset = {0, 0}, .extent = {(uint32_t)target_img->width, (uint32_t)target_img->height}},
      .layerCount = 1,
      .colorAttachmentCount = 1,
      .pColorAttachments = &color_att,
  };
  vkCmdBeginRendering(cmd, &render_info);

  struct fx_vk_pass_state* pass_state = (struct fx_vk_pass_state*)pass->vk_desc_set;
  int vp_w = (pass_state != NULL && pass_state->viewport_w > 0) ? pass_state->viewport_w : target_img->width;
  int vp_h = (pass_state != NULL && pass_state->viewport_h > 0) ? pass_state->viewport_h : target_img->height;
  VkViewport vp = {
      .x = 0.0F,
      .y = 0.0F,
      .width = (float)vp_w,
      .height = (float)vp_h,
      .minDepth = 0.0F,
      .maxDepth = 1.0F,
  };
  vkCmdSetViewport(cmd, 0, 1, &vp);
  vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
  uint32_t dyn_offsets[2] = {vert_off, frag_off};
  vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, vk->pipe_layout, 0, 1, &ds, 2, dyn_offsets);

  for (int i = 0; i < rects_len; i++) {
    const pixman_box32_t* r = &rects[i];
    if (r->x2 <= r->x1 || r->y2 <= r->y1) {
      continue;
    }
    VkRect2D scissor = {
        .offset = {r->x1, r->y1},
        .extent = {(uint32_t)(r->x2 - r->x1), (uint32_t)(r->y2 - r->y1)},
    };
    vkCmdSetScissor(cmd, 0, 1, &scissor);
    vkCmdDraw(cmd, 4, 1, 0, 0);
  }

  vkCmdEndRendering(cmd);
  pixman_region32_fini(&region);
}

static void vk_draw_quad(
    struct fx_render_pass* pass, struct fx_vk_image* target_img, enum fx_vk_shader_id shader_id,
    enum fx_vk_blend_mode blend, const struct vk_vert_ubo* vert_ubo, const void* frag_ubo, size_t frag_ubo_size,
    const struct fx_vk_sampler_binding samplers[FX_VK_MAX_SAMPLERS], const struct wlr_box* box,
    const pixman_region32_t* clip
) {
  struct fx_renderer* renderer = pass->buffer->renderer;
  VkPipeline pipeline = fx_vk_shaders_get_pipeline(&renderer->shaders, shader_id, target_img->format, blend);
  vk_draw_quad_pipeline(pass, target_img, pipeline, vert_ubo, frag_ubo, frag_ubo_size, samplers, box, clip);
}

struct fx_render_texture_options fx_render_texture_options_default(const struct wlr_render_texture_options* base) {
  struct fx_render_texture_options options = {
      .corners = {0},
      .discard_transparent = 0.0F,
      .clip_box = NULL,
      .clipped_region = {0},
  };
  memcpy(&options.base, base, sizeof(*base));
  return options;
}

struct fx_render_rect_options fx_render_rect_options_default(const struct wlr_render_rect_options* base) {
  struct fx_render_rect_options options = {
      .base = *base,
      .clipped_region = {
          .area = {.0, .0, .0, .0},
          .corners = {0},
      },
  };
  return options;
}

bool fx_render_pass_init_offscreen_buffers(struct wlr_render_pass* render_pass, struct wlr_output* output) {
  struct fx_render_pass* pass = fx_get_render_pass(render_pass);
  if (output == NULL) {
    pass->fx_offscreen_buffers = NULL;
    return false;
  }
  if (pass->fx_offscreen_buffers != NULL) {
    wlr_log(WLR_ERROR, "Extra buffers called twice. Ignoring...");
    return true;
  }

  // For per output framebuffers
  pass->fx_offscreen_buffers = fx_offscreen_buffers_try_get(output);
  if (pass->fx_offscreen_buffers == NULL) {
    wlr_log(WLR_ERROR, "Failed to get/create effect framebuffers for output: %s", output->name);
    return false;
  }
  pass->fx_offscreen_buffers->allocator = output->allocator;
  return true;
}

// Returns the DRM format that offscreen effect buffers should use for an
// output buffer format.
static uint32_t effect_buffer_format(struct fx_renderer* renderer, uint32_t output_format, bool linear, bool alpha) {
  const bool ten_bit_output = output_format == DRM_FORMAT_XRGB2101010 || output_format == DRM_FORMAT_XBGR2101010;

  const bool fp16_renderable = renderer->wlr_renderer.features.output_color_transform;
  const bool sdr10_fp16 = ten_bit_output && fp16_renderable;

  const bool use_fp16 = linear || sdr10_fp16;
  if (use_fp16) {
    return DRM_FORMAT_ABGR16161616F;
  }

  return alpha ? DRM_FORMAT_ABGR8888 : DRM_FORMAT_XBGR8888;
}

static uint32_t offscreen_buffer_format(const struct fx_render_pass* pass, bool alpha) {
  return effect_buffer_format(
      pass->buffer->renderer, pass->output_buffer != NULL ? pass->output_buffer->drm_format : DRM_FORMAT_INVALID,
      pass->has_color_transform, alpha
  );
}

bool fx_renderer_sdr_direct_matches_composition(struct wlr_buffer* buffer) {
  struct wlr_dmabuf_attributes dmabuf;
  if (!wlr_buffer_get_dmabuf(buffer, &dmabuf)) {
    return false;
  }
  switch (dmabuf.format) {
  case DRM_FORMAT_XRGB8888:
  case DRM_FORMAT_ARGB8888:
  case DRM_FORMAT_XBGR8888:
  case DRM_FORMAT_ABGR8888:
  case DRM_FORMAT_RGBX8888:
  case DRM_FORMAT_RGBA8888:
  case DRM_FORMAT_BGRX8888:
  case DRM_FORMAT_BGRA8888:
    return true;
  default:
    return false;
  }
}

static int blur_level_dim(int size, int divisor) {
  const int dim = (size + divisor - 1) / divisor;
  return dim > 0 ? dim : 1;
}

bool fx_renderer_optimized_blur_ready(struct wlr_output* output, struct wlr_buffer* buffer, bool needs_no_blur) {
  const struct fx_offscreen_buffers* fbos = fx_offscreen_buffers_lookup(output);
  struct wlr_dmabuf_attributes dmabuf;
  if (fbos == NULL
      || !wlr_buffer_get_dmabuf(buffer, &dmabuf)
      || !fbos->optimized_blur_valid
      || fbos->optimized_blur_sdr_tf != 0) {
    return false;
  }
  const uint32_t format = effect_buffer_format(fbos->renderer, dmabuf.format, false, false);
  const int half_w = blur_level_dim(buffer->width, 2);
  const int half_h = blur_level_dim(buffer->height, 2);
  const struct fx_framebuffer* blurred = fbos->optimized_blur_buffer;
  if (blurred == NULL
      || fbos->optimized_blur_source_width != buffer->width
      || fbos->optimized_blur_source_height != buffer->height
      || fb_width(blurred) != half_w
      || fb_height(blurred) != half_h
      || blurred->drm_format != format) {
    return false;
  }
  if (needs_no_blur) {
    const struct fx_framebuffer* unblurred = fbos->optimized_no_blur_buffer;
    if (unblurred == NULL
        || fb_width(unblurred) != buffer->width
        || fb_height(unblurred) != buffer->height
        || unblurred->drm_format != format) {
      return false;
    }
  }
  return true;
}

// Allocates or reuses *slot at the requested size. Restores the pass target;
// returns NULL on allocation failure.
static struct fx_framebuffer* ensure_offscreen_buffer_size(
    struct fx_render_pass* pass, struct fx_framebuffer** slot, bool alpha, int width, int height
) {
  struct fx_offscreen_buffers* fbos = pass->fx_offscreen_buffers;
  if (fbos == NULL) {
    pass->animation_failed = true;
    return NULL;
  }
  const uint32_t format = offscreen_buffer_format(pass, alpha);
  bool failed = false;
  fx_framebuffer_get_or_create_custom(pass->buffer->renderer, fbos->allocator, width, height, format, slot, &failed);
  if (failed) {
    pass->animation_failed = true;
    wlr_log(WLR_ERROR, "Failed to create effect framebuffer");
    return NULL;
  }
  return *slot;
}

static struct fx_framebuffer*
ensure_offscreen_buffer(struct fx_render_pass* pass, struct fx_framebuffer** slot, bool alpha) {
  return ensure_offscreen_buffer_size(pass, slot, alpha, fb_width(pass->buffer), fb_height(pass->buffer));
}

static struct fx_framebuffer*
acquire_scratch_buffer(struct fx_render_pass* pass, bool alpha, int width, int height) {
  struct fx_offscreen_buffers* fbos = pass->fx_offscreen_buffers;
  if (fbos == NULL) {
    pass->animation_failed = true;
    return NULL;
  }
  const uint32_t format = offscreen_buffer_format(pass, alpha);
  struct fx_framebuffer* fb = fx_scratch_acquire(fbos, width, height, format);
  if (fb == NULL) {
    pass->animation_failed = true;
    wlr_log(WLR_ERROR, "Failed to acquire scratch framebuffer");
    return NULL;
  }
  return fb;
}

struct fx_animation_output_history {
  struct wl_list link;
  struct wlr_output* output;
  unsigned role;
  struct fx_renderer* renderer;
  struct wl_listener output_destroy;
  struct wl_listener renderer_destroy;
  struct fx_framebuffer* buffers[2];
  unsigned previous;
  bool valid;
  bool allocation_failed;
  uint32_t format;
  enum wl_output_transform transform;
  // The last result of a cacheable composite (fx_effect_composite.cache),
  // valid once the pass that drew it submitted.
  struct fx_framebuffer* result;
  struct fx_effect_cache_key result_key;
  enum wlr_color_transfer_function result_sdr_tf;
  bool result_linear;
  bool result_valid;
  // The key of the last cacheable composite; a result is kept only when the
  // next one repeats it.
  struct fx_effect_cache_key last_key;
  bool has_last_key;
};

struct fx_animation_history_update {
  struct wl_list link;
  struct fx_animation_output_history* history;
  unsigned previous;
  // Commits `result_key` instead of promoting `previous`.
  bool result;
  struct fx_effect_cache_key result_key;
  enum wlr_color_transfer_function result_sdr_tf;
  bool result_linear;
};

static void animation_history_drop_buffer(struct fx_framebuffer** buffer) {
  if (*buffer == NULL) {
    return;
  }
  if ((*buffer)->buffer != NULL) {
    wlr_buffer_drop((*buffer)->buffer);
  } else {
    fx_framebuffer_destroy(*buffer);
  }
  *buffer = NULL;
}

static void animation_output_history_drop_buffers(struct fx_animation_output_history* output_history) {
  animation_history_drop_buffer(&output_history->buffers[0]);
  animation_history_drop_buffer(&output_history->buffers[1]);
  animation_history_drop_buffer(&output_history->result);
  output_history->valid = false;
  output_history->result_valid = false;
  output_history->has_last_key = false;
  output_history->allocation_failed = false;
}

static void animation_output_history_destroy(struct fx_animation_output_history* output_history) {
  if (output_history->renderer != NULL) {
    animation_output_history_drop_buffers(output_history);
    wl_list_remove(&output_history->renderer_destroy.link);
  }
  if (output_history->output != NULL) {
    wl_list_remove(&output_history->output_destroy.link);
  }
  wl_list_remove(&output_history->link);
  free(output_history);
}

static void animation_history_handle_output_destroy(struct wl_listener* listener, void* data) {
  struct fx_animation_output_history* output_history = wl_container_of(listener, output_history, output_destroy);
  output_history->output = NULL;
  wl_list_remove(&output_history->output_destroy.link);
  animation_output_history_destroy(output_history);
}

static void animation_history_handle_renderer_destroy(struct wl_listener* listener, void* data) {
  struct fx_animation_output_history* output_history = wl_container_of(listener, output_history, renderer_destroy);
  output_history->renderer = NULL;
  output_history->buffers[0] = NULL;
  output_history->buffers[1] = NULL;
  output_history->result = NULL;
  output_history->valid = false;
  output_history->result_valid = false;
  output_history->has_last_key = false;
  output_history->allocation_failed = false;
  wl_list_remove(&output_history->renderer_destroy.link);
}

void fx_animation_history_init(struct fx_animation_history* history) {
  *history = (struct fx_animation_history){0};
  wl_list_init(&history->outputs);
}

void fx_animation_history_finish(struct fx_animation_history* history) {
  for (unsigned i = 0; i < history->pass_count; ++i) {
    fx_animation_history_finish(&history->passes[i]);
  }
  free(history->passes);
  history->passes = NULL;
  history->pass_count = 0;
  struct fx_animation_output_history *output_history, *tmp;
  wl_list_for_each_safe(output_history, tmp, &history->outputs, link) {
    animation_output_history_destroy(output_history);
  }
  wl_list_init(&history->outputs);
}

void fx_animation_history_reset(struct fx_animation_history* history) { fx_animation_history_finish(history); }

void fx_animation_history_reset_role(struct fx_animation_history* history, struct wlr_output* output, unsigned role) {
  for (unsigned i = 0; i < history->pass_count; ++i) {
    fx_animation_history_reset_role(&history->passes[i], output, role);
  }
  struct fx_animation_output_history *output_history, *tmp;
  wl_list_for_each_safe(output_history, tmp, &history->outputs, link) {
    if (output_history->role == role && (output == NULL || output_history->output == output)) {
      animation_output_history_destroy(output_history);
    }
  }
}

static void animation_output_history_drop_result(struct fx_animation_output_history* output_history) {
  animation_history_drop_buffer(&output_history->result);
  output_history->result_valid = false;
  output_history->has_last_key = false;
}

void fx_animation_history_move(struct fx_animation_history* destination, struct fx_animation_history* source) {
  fx_animation_history_finish(destination);
  destination->passes = source->passes;
  destination->pass_count = source->pass_count;
  source->passes = NULL;
  source->pass_count = 0;
  while (!wl_list_empty(&source->outputs)) {
    struct fx_animation_output_history* output_history = wl_container_of(source->outputs.next, output_history, link);
    wl_list_remove(&output_history->link);
    wl_list_insert(destination->outputs.prev, &output_history->link);
    // A kept result is keyed by its node's inputs, which the destination does not share.
    animation_output_history_drop_result(output_history);
  }
}

void fx_animation_history_drop_results(struct fx_animation_history* history, struct wlr_output* output) {
  struct fx_animation_output_history* output_history;
  wl_list_for_each(output_history, &history->outputs, link) {
    if (output_history->output == output) {
      animation_output_history_drop_result(output_history);
    }
  }
}

bool fx_animation_history_has_results(const struct fx_animation_history* history, const struct wlr_output* output) {
  const struct fx_animation_output_history* output_history;
  wl_list_for_each(output_history, &history->outputs, link) {
    if (output_history->output == output && output_history->result != NULL) {
      return true;
    }
  }
  return false;
}

static struct fx_animation_output_history* animation_history_get_output(
    struct fx_animation_history* history, struct wlr_output* output, struct fx_renderer* renderer, unsigned role,
    bool create
) {
  struct fx_animation_output_history* output_history;
  wl_list_for_each(output_history, &history->outputs, link) {
    if (output_history->output == output && output_history->role == role) {
      if (output_history->renderer == renderer) {
        return output_history;
      }
      if (output_history->renderer != NULL) {
        animation_output_history_drop_buffers(output_history);
        wl_list_remove(&output_history->renderer_destroy.link);
      }
      output_history->renderer = renderer;
      output_history->allocation_failed = false;
      output_history->renderer_destroy.notify = animation_history_handle_renderer_destroy;
      wl_signal_add(&renderer->wlr_renderer.events.destroy, &output_history->renderer_destroy);
      return output_history;
    }
  }
  if (!create) {
    return NULL;
  }
  output_history = calloc(1, sizeof(*output_history));
  if (output_history == NULL) {
    return NULL;
  }
  output_history->output = output;
  output_history->role = role;
  output_history->renderer = renderer;
  output_history->output_destroy.notify = animation_history_handle_output_destroy;
  output_history->renderer_destroy.notify = animation_history_handle_renderer_destroy;
  wl_signal_add(&output->events.destroy, &output_history->output_destroy);
  wl_signal_add(&renderer->wlr_renderer.events.destroy, &output_history->renderer_destroy);
  wl_list_insert(&history->outputs, &output_history->link);
  return output_history;
}

static bool animation_history_matches(
    const struct fx_animation_output_history* output_history, uint32_t format, enum wl_output_transform transform
) {
  return output_history->format == format && output_history->transform == transform;
}

static void animation_history_set_format(
    struct fx_animation_output_history* output_history, uint32_t format, enum wl_output_transform transform
) {
  animation_output_history_drop_buffers(output_history);
  output_history->format = format;
  output_history->transform = transform;
}

static struct fx_animation_history_update*
animation_history_get_update(struct fx_render_pass* pass, struct fx_animation_output_history* output_history) {
  struct fx_animation_history_update* update;
  wl_list_for_each(update, &pass->animation_history_updates, link) {
    if (update->history == output_history) {
      return update;
    }
  }
  update = calloc(1, sizeof(*update));
  if (update == NULL) {
    return NULL;
  }
  update->history = output_history;
  wl_list_insert(pass->animation_history_updates.prev, &update->link);
  return update;
}

static bool animation_history_queue_update(
    struct fx_render_pass* pass, struct fx_animation_output_history* output_history, unsigned previous
) {
  struct fx_animation_history_update* update = animation_history_get_update(pass, output_history);
  if (update == NULL) {
    return false;
  }
  update->previous = previous;
  return true;
}

static bool animation_history_queue_result(
    struct fx_render_pass* pass, struct fx_animation_output_history* output_history,
    const struct fx_effect_cache_key* key, enum wlr_color_transfer_function sdr_tf, bool linear
) {
  struct fx_animation_history_update* update = animation_history_get_update(pass, output_history);
  if (update == NULL) {
    return false;
  }
  update->result = true;
  update->result_key = *key;
  update->result_sdr_tf = sdr_tf;
  update->result_linear = linear;
  return true;
}

static void animation_history_commit_updates(struct fx_render_pass* pass, bool success) {
  struct fx_animation_history_update *update, *tmp;
  wl_list_for_each_safe(update, tmp, &pass->animation_history_updates, link) {
    if (success && update->result) {
      update->history->result_key = update->result_key;
      update->history->result_sdr_tf = update->result_sdr_tf;
      update->history->result_linear = update->result_linear;
      update->history->result_valid = true;
    } else if (success) {
      update->history->previous = update->previous;
      update->history->valid = true;
    }
    wl_list_remove(&update->link);
    free(update);
  }
}

struct fx_framebuffer* fx_render_pass_blur_saved_pixels_buffer(struct fx_render_pass* pass) {
  if (pass->fx_offscreen_buffers == NULL) {
    return NULL;
  }
  if (pass->blur_saved_pixels_buffer == NULL) {
    pass->blur_saved_pixels_buffer =
        acquire_scratch_buffer(pass, false, fb_width(pass->buffer), fb_height(pass->buffer));
  }
  return pass->blur_saved_pixels_buffer;
}

///
/// Base Wlroots pass functions
///

static const struct wlr_render_pass_impl render_pass_impl;

static void
render_pass_mark_updated(struct fx_render_pass* pass, const struct wlr_box* box, const pixman_region32_t* clip);

struct fx_render_pass* fx_get_render_pass(struct wlr_render_pass* render_pass) {
  assert(render_pass->impl == &render_pass_impl);
  struct fx_render_pass* pass = wl_container_of(render_pass, pass, base);
  return pass;
}

static bool render_pass_apply_output_transform(struct fx_render_pass* pass) {
  if (pass->buffer == pass->output_buffer || !pixman_region32_not_empty(&pass->updated_region)) {
    return true;
  }

  struct wlr_box box = {
      .width = fb_width(pass->output_buffer),
      .height = fb_height(pass->output_buffer),
  };
  struct wlr_fbox src_box = {
      .width = 1.0,
      .height = 1.0,
  };

  struct vk_vert_ubo vert = {0};
  float output_proj[9];
  matrix_projection(output_proj, box.width, box.height, WL_OUTPUT_TRANSFORM_FLIPPED_180);
  make_proj_mat4(vert.proj, output_proj, &box);
  make_tex_mat4(vert.tex_proj, WL_OUTPUT_TRANSFORM_NORMAL, &src_box);

  struct vk_output_frag_ubo frag = {0};
  frag.copy_encoded_sdr = pass->offscreen_composition ? 1 : 0;
  if (!pass->offscreen_composition) {
    mat3_colmajor_to_mat4(frag.color_matrix, pass->output_matrix);
    frag.inverse_eotf = (int32_t)pass->output_tf;
    frag.has_lut = pass->output_lut != NULL ? 1 : 0;
    frag.lut_dim = pass->output_lut_dim;
    frag.icc_lut_dim = pass->output_icc_lut_dim;
  }

  struct fx_vk_sampler_binding samplers[FX_VK_MAX_SAMPLERS] = {
      [0] = {.image = &pass->buffer->image, .nearest = true},
      [1] = {.image = pass->output_lut, .nearest = true},
      [2] = {.image = pass->output_icc_lut, .nearest = false},
  };

  vk_draw_quad(
      pass, &pass->output_buffer->image, FX_VK_SHADER_OUTPUT, FX_VK_BLEND_NONE, &vert, &frag, sizeof(frag), samplers,
      &box, &pass->updated_region
  );
  return true;
}

static bool render_pass_submit(struct wlr_render_pass* wlr_pass) {
  struct fx_render_pass* pass = fx_get_render_pass(wlr_pass);
  struct fx_renderer* renderer = pass->buffer->renderer;
  struct fx_vk_device* vk = renderer->vk;
  struct fx_render_timer* timer = pass->timer;
  bool ok = false;

  TRACY_ZONE_START;
  if (pass->require_animation_success && pass->animation_failed) {
    goto out;
  }
  if (pass->output_buffers != NULL && pass->needs_full_damage) {
    const pixman_box32_t output_box = {
        .x1 = 0,
        .y1 = 0,
        .x2 = fb_width(pass->output_buffer),
        .y2 = fb_height(pass->output_buffer),
    };
    if (pixman_region32_contains_rectangle(&pass->updated_region, &output_box) != PIXMAN_REGION_IN) {
      wlr_log(WLR_ERROR, "Shared composition buffer was not fully initialized");
      goto out;
    }
  }
  if (!render_pass_apply_output_transform(pass)) {
    goto out;
  }

  if (pass->output_buffer->image.image != VK_NULL_HANDLE) {
    fx_vk_image_transition(
        &pass->output_buffer->image, (VkCommandBuffer)pass->vk_cmd, VK_IMAGE_LAYOUT_GENERAL,
        VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_WRITE_BIT, VK_PIPELINE_STAGE_2_BOTTOM_OF_PIPE_BIT, 0
    );
  }

  const bool want_sync =
      (pass->signal_timeline != NULL || pass->implicit_sync_target) && vk->procs.get_semaphore_fd != NULL;
  int sync_fd = -1;
  if (!vk_pass_submit_cmd(pass, want_sync, &sync_fd)) {
    if (sync_fd >= 0) {
      close(sync_fd);
    }
    goto out;
  }

  if (timer) {
    clock_gettime(CLOCK_MONOTONIC, &timer->cpu_end);
  }

  if (pass->output_buffer->readback && !fx_framebuffer_write_back(pass->output_buffer)) {
    if (sync_fd >= 0) {
      close(sync_fd);
    }
    goto out;
  }

  if (pass->signal_timeline != NULL) {
    bool imported = false;
    if (sync_fd >= 0) {
      imported = wlr_drm_syncobj_timeline_import_sync_file(pass->signal_timeline, pass->signal_point, sync_fd);
    }
    if (!imported) {
      wlr_drm_syncobj_timeline_signal(pass->signal_timeline, pass->signal_point);
    }
  }
  if (pass->implicit_sync_target && sync_fd >= 0 && pass->output_buffer != NULL && pass->output_buffer->buffer != NULL) {
    struct wlr_dmabuf_attributes dmabuf = {0};
    if (wlr_buffer_get_dmabuf(pass->output_buffer->buffer, &dmabuf)) {
      struct dma_buf_import_sync_file import_args = {
          .flags = DMA_BUF_SYNC_WRITE,
          .fd = sync_fd,
      };
      for (int i = 0; i < dmabuf.n_planes; i++) {
        if (dmabuf.fd[i] >= 0) {
          ioctl(dmabuf.fd[i], DMA_BUF_IOCTL_IMPORT_SYNC_FILE, &import_args);
        }
      }
    }
  }
  if (sync_fd >= 0) {
    close(sync_fd);
  }

  ok = !pass->capture_blocked;

out:
  if (pass->vk_cmd != NULL) {
    VkCommandBuffer cmd = (VkCommandBuffer)pass->vk_cmd;
    vkFreeCommandBuffers(vk->dev, vk->cmd_pool, 1, &cmd);
    pass->vk_cmd = NULL;
  }
  if (pass->vk_desc_set != NULL) {
    struct fx_vk_pass_state* state = (struct fx_vk_pass_state*)pass->vk_desc_set;
    vk_pass_destroy_wait_sems(vk, state);
    if (state->desc_set_count > 0) {
      vkFreeDescriptorSets(vk->dev, vk->desc_pool, (uint32_t)state->desc_set_count, state->desc_sets);
    }
    if (state->has_audio_image) {
      fx_vk_image_destroy(&state->audio_image);
    }
    free(state->wait_sems);
    free(state->desc_sets);
    free(state);
    pass->vk_desc_set = NULL;
  }

  animation_history_commit_updates(pass, ok);
  pass->output_buffer->effect_capture_valid = ok && pass->effect_capture_saved;
  if (!pass->effect_capture_saved) {
    fx_framebuffer_release_effect_capture(pass->output_buffer);
  }
  if (pass->output_buffers != NULL && pass->offscreen_composition) {
    pass->output_buffers->sdr_composition_valid = ok;
  } else if (pass->output_buffers != NULL) {
    if (ok) {
      pass->output_buffers->blend_valid = true;
      if (pixman_region32_not_empty(&pass->updated_region)) {
        pass->output_buffers->blend_generation++;
        if (pass->output_buffers->blend_generation == 0) {
          pass->output_buffers->blend_generation++;
        }
      }
      pass->output_buffer->output_generation = pass->output_buffers->blend_generation;
    } else {
      pass->output_buffers->blend_valid = false;
      pass->output_buffer->output_generation = 0;
    }
  }
  struct fx_offscreen_buffers* fbos =
      pass->fx_offscreen_buffers != NULL ? pass->fx_offscreen_buffers : pass->output_buffers;
  if (fbos != NULL) {
    if (pass->blur_saved_pixels_buffer != NULL) {
      fx_scratch_release(fbos, pass->blur_saved_pixels_buffer);
      pass->blur_saved_pixels_buffer = NULL;
    }
    if (pass->shadow_caster_fb != NULL) {
      fx_scratch_release(fbos, pass->shadow_caster_fb);
      pass->shadow_caster_fb = NULL;
    }
    fx_scratch_end_frame(fbos, pass->defer_scratch_retirement ? UINT32_MAX : FX_SCRATCH_IDLE_FRAME_LIMIT);
  }

  TRACY_ZONE_END;

  wlr_drm_syncobj_timeline_unref(pass->signal_timeline);
  wlr_buffer_unlock(pass->output_buffer->buffer);
  wlr_color_transform_unref(pass->color_transform);

  pass->fx_offscreen_buffers = NULL;
  pixman_region32_fini(&pass->blur_padding_region);
  pixman_region32_fini(&pass->updated_region);

  free(pass);

  return ok;
}

static void
render_pass_add_texture(struct wlr_render_pass* wlr_pass, const struct wlr_render_texture_options* options) {
  struct fx_render_pass* pass = fx_get_render_pass(wlr_pass);
  const struct fx_render_texture_options fx_options = fx_render_texture_options_default(options);
  // Re-use fx function but with default options
  // TODO: Simplified version?
  fx_render_pass_add_texture(pass, &fx_options);
}

static void render_pass_add_rect(struct wlr_render_pass* wlr_pass, const struct wlr_render_rect_options* options) {
  struct fx_render_pass* pass = fx_get_render_pass(wlr_pass);
  const struct fx_render_rect_options fx_options = fx_render_rect_options_default(options);
  // Re-use fx function but with default options
  // TODO: Simplified version?
  fx_render_pass_add_rect(pass, &fx_options);
}

static const struct wlr_render_pass_impl render_pass_impl = {
    .submit = render_pass_submit,
    .add_texture = render_pass_add_texture,
    .add_rect = render_pass_add_rect,
};

///
/// FX pass functions
///

static void make_tex_matrix(float tex_matrix[9], enum wl_output_transform trans, const struct wlr_fbox* box) {
  wlr_matrix_identity(tex_matrix);
  wlr_matrix_translate(tex_matrix, box->x, box->y);
  wlr_matrix_scale(tex_matrix, box->width, box->height);
  wlr_matrix_translate(tex_matrix, .5, .5);

  // since textures have a different origin point we have to transform
  // differently if we are rotating
  if (trans & WL_OUTPUT_TRANSFORM_90) {
    wlr_matrix_transform(tex_matrix, wlr_output_transform_invert(trans));
  } else {
    wlr_matrix_transform(tex_matrix, trans);
  }
  wlr_matrix_translate(tex_matrix, -.5, -.5);
}

static bool push_capture(struct fx_render_pass* pass, const struct wlr_box* box, bool group) {
  if (pass->fx_offscreen_buffers == NULL
      || pass->animation_depth == FX_ANIMATION_DEPTH
      || (group && pass->group_depth != 0)
      || pass->buffer->renderer->fail_animation_capture_for_test
      || box->width <= 0
      || box->height <= 0) {
    pass->animation_failed = true;
    return false;
  }
  const int width = box->width, height = box->height;
  struct fx_framebuffer* target = acquire_scratch_buffer(pass, true, width, height);
  if (target == NULL) {
    return false;
  }
  struct wlr_texture* texture = fx_texture_from_framebuffer(target->renderer, target, target->buffer);
  if (texture == NULL) {
    fx_scratch_release(pass->fx_offscreen_buffers, target);
    pass->animation_failed = true;
    wlr_log(WLR_ERROR, "Cannot sample animation target; using normal presentation");
    return false;
  }
  pass->animation_buffers[pass->animation_depth] = target;
  pass->animation_textures[pass->animation_depth] = texture;
  pass->animation_parents[pass->animation_depth] = pass->buffer;
  pass->animation_suppress[pass->animation_depth] = pass->suppress_updated;
  pass->animation_has_draws[pass->animation_depth] = false;
  pass->animation_boxes[pass->animation_depth] = *box;
  pass->animation_depth++;
  if (group) {
    pass->group_depth = pass->animation_depth;
  }
  pass->buffer = target;
  pass->suppress_updated = true;
  matrix_projection(pass->projection_matrix, width, height, WL_OUTPUT_TRANSFORM_FLIPPED_180);
  vk_clear_image((VkCommandBuffer)pass->vk_cmd, &target->image, 0.0F, 0.0F, 0.0F, 0.0F);
  return true;
}

bool fx_render_pass_begin_capture(struct fx_render_pass* pass, const struct wlr_box* box) {
  return push_capture(pass, box, true);
}

bool fx_render_pass_begin_animation(struct fx_render_pass* pass) {
  const struct wlr_box box = {.width = fb_width(pass->buffer), .height = fb_height(pass->buffer)};
  return push_capture(pass, &box, false);
}

bool fx_render_pass_begin_animation_box(struct fx_render_pass* pass, const struct wlr_box* box) {
  return push_capture(pass, box, false);
}

bool fx_render_pass_begin_isolation(struct fx_render_pass* pass) {
  if (pass->isolation_depth != 0 || !fx_render_pass_begin_animation(pass)) {
    pass->animation_failed = true;
    return false;
  }
  pass->isolation_depth = pass->animation_depth;
  return true;
}

// Buffer pixels per logical pixel. Summing both sides keeps the ratio when a
// 90 or 270 degree output swaps the buffer box's width and height.
static float animation_box_scale(const struct wlr_box* box, const struct wlr_box* logical_box) {
  const int buffer = box->width + box->height;
  const int logical = logical_box->width + logical_box->height;
  return buffer > 0 && logical > 0 ? (float)buffer / logical : 1.0F;
}

// Grows the node boxes by `expand` logical pixels on every side. The buffer box
// scales by the box's own scale so a fractional output keeps whole pixels.
static void expand_animation_boxes(struct wlr_box* box, struct wlr_box* logical_box, int expand) {
  if (expand <= 0) {
    return;
  }
  const float scale = animation_box_scale(box, logical_box);
  const int buffer_expand = (int)ceilf(expand * scale);
  box->x -= buffer_expand;
  box->y -= buffer_expand;
  box->width += 2 * buffer_expand;
  box->height += 2 * buffer_expand;
  logical_box->x -= expand;
  logical_box->y -= expand;
  logical_box->width += 2 * expand;
  logical_box->height += 2 * expand;
}

struct wlr_box fx_effect_composite_drawn_box(const struct wlr_box* box, const struct wlr_box* logical_box, int expand) {
  struct wlr_box drawn = *box;
  struct wlr_box logical = *logical_box;
  expand_animation_boxes(&drawn, &logical, expand);
  return drawn;
}

static void write_std140_mat3(uint8_t* dst, const float m[9]) {
  float cols[12] = {
      m[0], m[1], m[2], 0.0F,
      m[3], m[4], m[5], 0.0F,
      m[6], m[7], m[8], 0.0F,
  };
  memcpy(dst, cols, sizeof(cols));
}

static void draw_animation_texture_to(
    struct fx_render_pass* pass, struct fx_vk_image* target_img, struct wlr_texture* wlr_texture,
    struct fx_effect_shader* shader, const struct fx_animation_parameters* parameters, const struct wlr_box* box,
    const struct wlr_box* source_box, const struct wlr_box* logical_box, int expand,
    const struct fx_effect_geometry* geometry, const float* corner_radius, const float* pointer,
    const struct fx_cursor_path* pointer_path, const float* audio, enum wl_output_transform transform,
    const pixman_region32_t* clip, struct wlr_texture* previous_texture, const struct wlr_box* previous_source_box,
    const float projection[9], bool blend, bool mark_updated, struct wlr_texture* blurred_texture,
    const struct fx_effect_composite* material
) {
  TRACY_ZONE_START;
  struct fx_texture* texture = fx_get_texture(wlr_texture);
  struct fx_renderer* renderer = pass->buffer->renderer;
  if (target_img == NULL) {
    target_img = &pass->buffer->image;
  }

  fx_effect_shader_bind_parameters(shader, parameters);
  static const float silent_audio[FX_AUDIO_VALUES] = {0};
  const float* audio_input = audio != NULL ? audio : silent_audio;

  struct fx_vk_image* audio_img = NULL;
  if (audio != NULL) {
    struct fx_vk_pass_state* state = (struct fx_vk_pass_state*)pass->vk_desc_set;
    if (state != NULL) {
      if (!state->has_audio_image) {
        if (fx_vk_image_create_2d(
                renderer->vk, FX_AUDIO_BANDS, 1, DRM_FORMAT_ABGR8888,
                VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, &state->audio_image
            )) {
          state->has_audio_image = true;
        }
      }
      if (state->has_audio_image) {
        uint8_t rgba[FX_AUDIO_BANDS * 4];
        for (unsigned i = 0; i < FX_AUDIO_BANDS; i++) {
          uint8_t v = (uint8_t)lroundf(fminf(1.0F, fmaxf(0.0F, audio_input[i])) * 255.0F);
          rgba[i * 4 + 0] = v;
          rgba[i * 4 + 1] = v;
          rgba[i * 4 + 2] = v;
          rgba[i * 4 + 3] = 255;
        }
        vk_pass_flush_and_rebegin(pass);
        fx_vk_image_upload_shm(&state->audio_image, rgba, FX_AUDIO_BANDS * 4, 0, 0, FX_AUDIO_BANDS, 1);
        audio_img = &state->audio_image;
      }
    }
  }
  fx_effect_shader_bind_uniform_data(
      shader, "umbriel_audio_ready", FX_UNIFORM_FLOAT, 1, &audio_input[FX_AUDIO_BANDS], sizeof(*audio_input)
  );

  fx_effect_shader_bind_uniform_data(
      shader, "umbriel_progress", FX_UNIFORM_FLOAT, 1, &parameters->progress, sizeof(parameters->progress)
  );
  fx_effect_shader_bind_uniform_data(
      shader, "umbriel_linear_progress", FX_UNIFORM_FLOAT, 1, &parameters->linear_progress,
      sizeof(parameters->linear_progress)
  );
  fx_effect_shader_bind_uniform_data(
      shader, "umbriel_direction", FX_UNIFORM_FLOAT, 1, &parameters->direction, sizeof(parameters->direction)
  );
  const float effect_scale = parameters->scale > 0.0F ? parameters->scale : 1.0F;
  const float size_vec[2] = {logical_box->width / effect_scale, logical_box->height / effect_scale};
  fx_effect_shader_bind_uniform_data(shader, "umbriel_size", FX_UNIFORM_VEC2, 1, size_vec, sizeof(size_vec));
  const float expand_vec[2] = {
      logical_box->width > 0 ? (float)expand / logical_box->width : 0.0F,
      logical_box->height > 0 ? (float)expand / logical_box->height : 0.0F,
  };
  fx_effect_shader_bind_uniform_data(shader, "umbriel_expand", FX_UNIFORM_VEC2, 1, expand_vec, sizeof(expand_vec));

  if (shader->kind == FX_EFFECT_BORDER) {
    static const struct fx_effect_geometry no_hole = {0};
    const struct fx_effect_geometry* border = geometry != NULL ? geometry : &no_hole;
    int width = box->width, height = box->height;
    wlr_output_transform_coords(transform, &width, &height);
    struct fx_uniform hole = {.name = "umbriel_border_hole", .type = FX_UNIFORM_VEC4, .count = 1};
    hole.floats[0] = width > 0 ? (float)border->hole.x / width : 0;
    hole.floats[1] = height > 0 ? (float)border->hole.y / height : 0;
    hole.floats[2] = width > 0 ? (float)border->hole.width / width : 0;
    hole.floats[3] = height > 0 ? (float)border->hole.height / height : 0;
    fx_effect_shader_bind_uniform(shader, &hole);
    struct fx_uniform radius = {.name = "umbriel_border_radius", .type = FX_UNIFORM_VEC4, .count = 1};
    for (unsigned i = 0; i < 4; i++) {
      radius.floats[i] = border->radius[i] / (animation_box_scale(box, logical_box) * effect_scale);
    }
    fx_effect_shader_bind_uniform(shader, &radius);
  }
  if (shader->kind == FX_EFFECT_WINDOW || shader->kind == FX_EFFECT_BACKDROP || shader->kind == FX_EFFECT_CURSOR) {
    struct fx_uniform corners = {.name = "umbriel_corner_radius", .type = FX_UNIFORM_VEC4, .count = 1};
    if (corner_radius != NULL) {
      for (unsigned i = 0; i < 4; i++) {
        corners.floats[i] = corner_radius[i] / effect_scale;
      }
    }
    fx_effect_shader_bind_uniform(shader, &corners);
  }
  if (shader->kind == FX_EFFECT_BORDER || shader->kind == FX_EFFECT_WINDOW || shader->kind == FX_EFFECT_CURSOR) {
    struct fx_uniform shape = {
        .name = "umbriel_corner_shape",
        .type = FX_UNIFORM_INT,
        .count = 1,
        .ints = {(int)renderer->corner_shape}
    };
    fx_effect_shader_bind_uniform(shader, &shape);
  }
  if (shader->kind == FX_EFFECT_CURSOR) {
    struct fx_uniform at = {.name = "umbriel_pointer", .type = FX_UNIFORM_VEC2, .count = 1};
    if (pointer != NULL) {
      memcpy(at.floats, pointer, 2 * sizeof(*pointer));
    }
    fx_effect_shader_bind_uniform(shader, &at);
    if (pointer_path != NULL && pointer_path->count > 0) {
      fx_effect_shader_bind_uniform_data(
          shader, "umbriel_pointer_path", FX_UNIFORM_VEC4, pointer_path->count, pointer_path->points,
          sizeof(pointer_path->points)
      );
    }
  }

  const float scale_val = animation_box_scale(box, logical_box) * effect_scale;
  fx_effect_shader_bind_uniform_data(shader, "umbriel_scale", FX_UNIFORM_FLOAT, 1, &scale_val, sizeof(scale_val));
  fx_effect_shader_bind_uniform_data(
      shader, "umbriel_random_seed", FX_UNIFORM_VEC4, 1, parameters->random_seed, sizeof(parameters->random_seed)
  );

  const struct wlr_fbox unit = {.width = 1, .height = 1};
  float uv_matrix[9], inverse[9], sample_matrix[9];
  make_tex_matrix(uv_matrix, transform, &unit);
  matrix_invert(inverse, uv_matrix);
  wlr_matrix_identity(sample_matrix);
  wlr_matrix_translate(
      sample_matrix, (float)source_box->x / wlr_texture->width, (float)source_box->y / wlr_texture->height
  );
  wlr_matrix_scale(
      sample_matrix, (float)source_box->width / wlr_texture->width, (float)source_box->height / wlr_texture->height
  );
  wlr_matrix_multiply(sample_matrix, sample_matrix, inverse);
  write_std140_mat3(shader->ubo_data + 16, sample_matrix);

  struct wlr_texture* incoming = pass->workspace_incoming != NULL ? pass->workspace_incoming : wlr_texture;
  struct wlr_texture* raw =
      (material != NULL && material->raw_texture != NULL) ? material->raw_texture : wlr_texture;
  struct wlr_texture* blurred = blurred_texture != NULL ? blurred_texture : raw;
  if (previous_texture == NULL || previous_source_box == NULL) {
    previous_texture = wlr_texture;
    previous_source_box = source_box;
  }

  // Previous sample matrix (offset 48)
  wlr_matrix_identity(sample_matrix);
  wlr_matrix_translate(
      sample_matrix, (float)previous_source_box->x / previous_texture->width,
      (float)previous_source_box->y / previous_texture->height
  );
  wlr_matrix_scale(
      sample_matrix, (float)previous_source_box->width / previous_texture->width,
      (float)previous_source_box->height / previous_texture->height
  );
  wlr_matrix_multiply(sample_matrix, sample_matrix, inverse);
  write_std140_mat3(shader->ubo_data + 64, sample_matrix);

  if (shader->kind == FX_EFFECT_WINDOW || shader->kind == FX_EFFECT_BACKDROP) {
    int32_t apply_mask = (material == NULL || !material->mask_disabled) ? 1 : 0;
    fx_effect_shader_bind_uniform_data(
        shader, "umbriel_apply_mask", FX_UNIFORM_BOOL, 1, &apply_mask, sizeof(apply_mask)
    );

    wlr_matrix_identity(sample_matrix);
    wlr_matrix_translate(sample_matrix, (float)source_box->x / raw->width, (float)source_box->y / raw->height);
    wlr_matrix_scale(sample_matrix, (float)source_box->width / raw->width, (float)source_box->height / raw->height);
    wlr_matrix_multiply(sample_matrix, sample_matrix, inverse);
    write_std140_mat3(shader->ubo_data + 112, sample_matrix);

    const float padding = shader->backdrop_padding * animation_box_scale(box, logical_box);
    float left = fmaxf(0.5F, source_box->x - padding + 0.5F);
    float top = fmaxf(0.5F, source_box->y - padding + 0.5F);
    float right = fminf(raw->width - 0.5F, source_box->x + source_box->width + padding - 0.5F);
    float bottom = fminf(raw->height - 0.5F, source_box->y + source_box->height + padding - 0.5F);
    const float backdrop_bounds[4] = {left / raw->width, top / raw->height, right / raw->width, bottom / raw->height};
    fx_effect_shader_bind_uniform_data(
        shader, "umbriel_backdrop_bounds", FX_UNIFORM_VEC4, 1, backdrop_bounds, sizeof(backdrop_bounds)
    );

    const float divisor = blurred_texture != NULL ? 2.0F : 1.0F;
    wlr_matrix_identity(sample_matrix);
    wlr_matrix_translate(
        sample_matrix, source_box->x / (divisor * blurred->width), source_box->y / (divisor * blurred->height)
    );
    wlr_matrix_scale(
        sample_matrix, source_box->width / (divisor * blurred->width), source_box->height / (divisor * blurred->height)
    );
    wlr_matrix_multiply(sample_matrix, sample_matrix, inverse);
    write_std140_mat3(shader->ubo_data + 160, sample_matrix);

    const float blurred_bounds[4] = {
        fmaxf(0.5F, left / divisor) / blurred->width,
        fmaxf(0.5F, top / divisor) / blurred->height,
        fminf(blurred->width - 0.5F, right / divisor) / blurred->width,
        fminf(blurred->height - 0.5F, bottom / divisor) / blurred->height,
    };
    fx_effect_shader_bind_uniform_data(
        shader, "umbriel_blurred_bounds", FX_UNIFORM_VEC4, 1, blurred_bounds, sizeof(blurred_bounds)
    );
  }

  struct vk_vert_ubo vert = {0};
  make_proj_mat4(vert.proj, projection, box);
  mat3_affine_to_mat4(vert.tex_proj, uv_matrix);

  struct fx_vk_sampler_binding samplers[FX_VK_MAX_SAMPLERS] = {
      [0] = {.image = fx_texture_vk_image(texture), .nearest = false},
      [1] = {.image = fx_texture_vk_image(fx_get_texture(incoming)), .nearest = false},
      [2] = {.image = fx_texture_vk_image(fx_get_texture(previous_texture)), .nearest = false},
      [3] = {.image = audio_img, .nearest = true},
      [4] = {.image = fx_texture_vk_image(fx_get_texture(raw)), .nearest = false},
      [5] = {.image = fx_texture_vk_image(fx_get_texture(blurred)), .nearest = false},
  };

  if (mark_updated) {
    render_pass_mark_updated(pass, box, clip);
  }

  VkPipeline pipeline = fx_effect_shader_get_pipeline(
      shader, target_img->format, blend ? FX_VK_BLEND_PREMULTIPLIED : FX_VK_BLEND_NONE
  );
  vk_draw_quad_pipeline(
      pass, target_img, pipeline, &vert, shader->ubo_data, shader->ubo_size, samplers, box, clip
  );
  TRACY_ZONE_END;
}

static void draw_animation_texture(
    struct fx_render_pass* pass, struct wlr_texture* wlr_texture, struct fx_effect_shader* shader,
    const struct fx_animation_parameters* parameters, const struct wlr_box* box, const struct wlr_box* source_box,
    const struct wlr_box* logical_box, int expand, const struct fx_effect_geometry* geometry,
    const float* corner_radius, const float* pointer, const struct fx_cursor_path* pointer_path, const float* audio,
    enum wl_output_transform transform, const pixman_region32_t* clip, struct wlr_texture* previous_texture,
    const struct wlr_box* previous_source_box, const float projection[9], bool blend, bool mark_updated,
    struct wlr_texture* blurred_texture, const struct fx_effect_composite* material
) {
  draw_animation_texture_to(
      pass, &pass->buffer->image, wlr_texture, shader, parameters, box, source_box, logical_box, expand, geometry,
      corner_radius, pointer, pointer_path, audio, transform, clip, previous_texture, previous_source_box, projection,
      blend, mark_updated, blurred_texture, material
  );
}

static struct wlr_texture* pop_animation_capture_fb(struct fx_render_pass* pass, struct fx_framebuffer** out_fb) {
  assert(pass->animation_depth > 0);
  pass->animation_depth--;
  if (pass->animation_depth < pass->group_depth) {
    pass->group_depth = 0;
  }
  struct fx_framebuffer* fb = pass->animation_buffers[pass->animation_depth];
  pass->animation_buffers[pass->animation_depth] = NULL;
  if (out_fb != NULL) {
    *out_fb = fb;
  } else {
    fx_scratch_release(pass->fx_offscreen_buffers, fb);
  }
  pass->buffer = pass->animation_parents[pass->animation_depth];
  pass->suppress_updated = pass->animation_suppress[pass->animation_depth];
  const int width = fb_width(pass->buffer), height = fb_height(pass->buffer);
  matrix_projection(pass->projection_matrix, width, height, WL_OUTPUT_TRANSFORM_FLIPPED_180);
  return pass->animation_textures[pass->animation_depth];
}

static struct wlr_texture* pop_animation_capture(struct fx_render_pass* pass) {
  return pop_animation_capture_fb(pass, NULL);
}

void fx_render_pass_cancel_isolation(struct fx_render_pass* pass) {
  assert(pass->isolation_depth == pass->animation_depth);
  wlr_texture_destroy(pop_animation_capture(pass));
  pass->isolation_depth = 0;
  pass->isolation_content = false;
}

void fx_render_pass_end_capture(
    struct fx_render_pass* pass, const struct wlr_box* box, const pixman_region32_t* clip
) {
  struct wlr_texture* texture = pop_animation_capture(pass);
  const struct fx_render_texture_options options = {
      .base = {
          .texture = texture,
          .dst_box = *box,
          .clip = clip,
          .filter_mode = WLR_SCALE_FILTER_NEAREST,
          .blend_mode = WLR_RENDER_BLEND_MODE_PREMULTIPLIED,
          .transfer_function = pass->has_color_transform ? WLR_COLOR_TRANSFER_FUNCTION_EXT_LINEAR : 0,
      },
  };
  fx_render_pass_add_texture(pass, &options);
  wlr_texture_destroy(texture);
}

static bool light_target_init(struct fx_vk_device* vk, struct fx_vk_image* img, int width, int height, uint32_t* fmt) {
  const VkImageUsageFlags usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT
      | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
  if (fx_vk_image_create_2d(vk, width, height, *fmt, usage, img)) {
    return true;
  }
  if (*fmt != DRM_FORMAT_ABGR16161616F) {
    return false;
  }
  *fmt = DRM_FORMAT_ABGR8888;
  return fx_vk_image_create_2d(vk, width, height, *fmt, usage, img);
}

static void light_cache_forget(struct fx_effect_light_cache* cache) {
  memset(cache->images, 0, sizeof(cache->images));
  memset(&cache->emission_image, 0, sizeof(cache->emission_image));
  cache->emission_width = cache->emission_height = 0;
  cache->valid = false;
  cache->failed = false;
}

static void light_cache_release(struct fx_effect_light_cache* cache) {
  fx_vk_image_destroy(&cache->emission_image);
  for (int i = 0; i <= FX_LIGHT_LEVELS; i++) {
    fx_vk_image_destroy(&cache->images[i]);
  }
  light_cache_forget(cache);
}

static void light_cache_detach(struct fx_effect_light_cache* cache) {
  light_cache_release(cache);
  wl_list_remove(&cache->renderer_destroy.link);
  cache->renderer = NULL;
}

static void light_cache_renderer_destroy(struct wl_listener* listener, void* data) {
  struct fx_effect_light_cache* cache = wl_container_of(listener, cache, renderer_destroy);
  light_cache_detach(cache);
}

struct fx_effect_light_cache* fx_effect_light_cache_create(struct fx_renderer* renderer) {
  struct fx_effect_light_cache* cache = calloc(1, sizeof(*cache));
  if (cache == NULL) {
    return NULL;
  }
  cache->renderer = renderer;
  cache->renderer_destroy.notify = light_cache_renderer_destroy;
  wl_signal_add(&renderer->wlr_renderer.events.destroy, &cache->renderer_destroy);
  return cache;
}

void fx_effect_light_cache_destroy(struct fx_effect_light_cache* cache) {
  if (cache == NULL) {
    return;
  }
  if (cache->renderer != NULL) {
    light_cache_detach(cache);
  }
  free(cache);
}

static bool
light_cache_prepare(struct fx_effect_light_cache* cache, int width, int height, int margin, float spread_px) {
  const int full_width = width + 2 * margin;
  const int full_height = height + 2 * margin;
  const float radius = spread_px * 0.5F;
  int levels = (int)ceilf(log2f(radius / 3 + 1));
  levels = levels < 1 ? 1 : (levels > FX_LIGHT_LEVELS ? FX_LIGHT_LEVELS : levels);
  if (cache->emission_width == width
      && cache->emission_height == height
      && cache->margin == margin
      && cache->levels == levels) {
    return !cache->failed;
  }
  light_cache_release(cache);
  cache->emission_width = width;
  cache->emission_height = height;
  cache->margin = margin;
  cache->levels = levels;
  uint32_t fmt = DRM_FORMAT_ABGR16161616F;
  bool ok = light_target_init(cache->renderer->vk, &cache->emission_image, width, height, &fmt);
  const int w = (full_width + 1) / 2, h = (full_height + 1) / 2;
  for (int i = 0; ok && i <= levels; i++) {
    cache->widths[i] = (w + (1 << i) - 1) >> i;
    cache->heights[i] = (h + (1 << i) - 1) >> i;
    if (cache->widths[i] < 1) {
      cache->widths[i] = 1;
    }
    if (cache->heights[i] < 1) {
      cache->heights[i] = 1;
    }
    ok = light_target_init(cache->renderer->vk, &cache->images[i], cache->widths[i], cache->heights[i], &fmt);
  }
  cache->failed = !ok;
  if (!ok) {
    wlr_log(WLR_ERROR, "Cannot allocate effect light buffers; keeping the plain border");
  }
  return ok;
}

static void light_blur(
    struct fx_render_pass* pass, struct fx_effect_light_cache* cache, int source, int target,
    enum fx_vk_shader_id shader_id, float offset, bool down
) {
  float projection[9];
  matrix_projection(projection, cache->widths[target], cache->heights[target], WL_OUTPUT_TRANSFORM_FLIPPED_180);
  const struct wlr_box box = {.width = cache->widths[target], .height = cache->heights[target]};
  const struct wlr_fbox uv = {.width = down ? 0.5 : 2, .height = down ? 0.5 : 2};

  struct vk_vert_ubo vert = {0};
  make_proj_mat4(vert.proj, projection, &box);
  make_tex_mat4(vert.tex_proj, WL_OUTPUT_TRANSFORM_NORMAL, &uv);

  const float ws = cache->widths[source], hs = cache->heights[source];
  struct fx_vk_sampler_binding samplers[FX_VK_MAX_SAMPLERS] = {
      [0] = {.image = &cache->images[source], .nearest = false},
  };

  if (shader_id == FX_VK_SHADER_BLUR1) {
    struct vk_blur1_frag_ubo frag = {
        .sample_bounds = {0.5F / ws, 0.5F / hs, 1.0F - 0.5F / ws, 1.0F - 0.5F / hs},
        .halfpixel = {0.5F / ws, 0.5F / hs},
        .radius = offset,
    };
    vk_draw_quad(
        pass, &cache->images[target], shader_id, FX_VK_BLEND_NONE, &vert, &frag, sizeof(frag), samplers, &box, NULL
    );
  } else {
    struct vk_blur2_frag_ubo frag = {
        .sample_bounds = {0.5F / ws, 0.5F / hs, 1.0F - 0.5F / ws, 1.0F - 0.5F / hs},
        .halfpixel = {0.5F / ws, 0.5F / hs},
        .radius = offset,
        .alpha = 1.0F,
    };
    vk_draw_quad(
        pass, &cache->images[target], shader_id, FX_VK_BLEND_NONE, &vert, &frag, sizeof(frag), samplers, &box, NULL
    );
  }
}

// The pass sdr_tf when the pass works in linear light, or 0 (no transfer
// function) when its target holds encoded values.
static enum wlr_color_transfer_function linear_sdr_tf(const struct fx_render_pass* pass) {
  return pass->has_color_transform ? pass->sdr_tf : 0;
}

static void emit_light(
    struct fx_render_pass* pass, const struct fx_effect_composite* composite, struct wlr_texture* texture,
    const struct wlr_box* source_box, struct wlr_texture* previous_texture, const struct wlr_box* previous_box,
    const struct wlr_box* box, const struct wlr_box* logical_box, const struct fx_effect_geometry* geometry
) {
  struct fx_effect_light_cache* cache = composite->light;
  struct fx_renderer* renderer = pass->buffer->renderer;
  const struct fx_effect_light* light = &composite->parameters->light;
  if (cache->renderer != renderer || box->width <= 0 || box->height <= 0) {
    return;
  }
  const float scale = animation_box_scale(box, logical_box);
  const float spread_px = light->spread * scale;
  const int margin = (int)ceilf(ceilf(light->spread * 2 + 8) * scale);
  if (pass->vk_cmd != NULL) {
    vk_pass_flush_and_rebegin(pass);
  }
  if (!light_cache_prepare(cache, box->width, box->height, margin, spread_px)) {
    return;
  }
  // 1. Program into the emission texture, unblended, no history write.
  vk_clear_image((VkCommandBuffer)pass->vk_cmd, &cache->emission_image, 0.0F, 0.0F, 0.0F, 0.0F);
  float projection[9];
  matrix_projection(projection, box->width, box->height, WL_OUTPUT_TRANSFORM_FLIPPED_180);
  const struct wlr_box local = {.width = box->width, .height = box->height};
  draw_animation_texture_to(
      pass, &cache->emission_image, texture, composite->shader, composite->parameters, &local, source_box, logical_box,
      composite->expand, geometry, composite->corner_radius, composite->pointer, composite->pointer_path,
      composite->audio, composite->transform, NULL, previous_texture, previous_box, projection, false, false, NULL, NULL
  );
  // 2. Threshold into level 0 (half resolution, margin around).
  vk_clear_image((VkCommandBuffer)pass->vk_cmd, &cache->images[0], 0.0F, 0.0F, 0.0F, 0.0F);
  const float full_w = box->width + 2.0F * margin, full_h = box->height + 2.0F * margin;
  float level_projection[9];
  matrix_projection(level_projection, cache->widths[0], cache->heights[0], WL_OUTPUT_TRANSFORM_FLIPPED_180);
  const struct wlr_box level = {.width = cache->widths[0], .height = cache->heights[0]};
  const struct wlr_fbox unit = {.width = 1, .height = 1};
  struct vk_vert_ubo vert = {0};
  make_proj_mat4(vert.proj, level_projection, &level);
  make_tex_mat4(vert.tex_proj, WL_OUTPUT_TRANSFORM_NORMAL, &unit);
  struct vk_effect_light_frag_ubo frag = {
      .source_region = {margin / full_w, margin / full_h, box->width / full_w, box->height / full_h},
      .emission = 1,
      .source_linear = (int32_t)linear_sdr_tf(pass),
      .threshold = light->threshold,
  };
  struct fx_vk_sampler_binding samplers[FX_VK_MAX_SAMPLERS] = {
      [0] = {.image = &cache->emission_image, .nearest = false},
  };
  vk_draw_quad(
      pass, &cache->images[0], FX_VK_SHADER_EFFECT_LIGHT, FX_VK_BLEND_NONE, &vert, &frag, sizeof(frag), samplers,
      &level, NULL
  );
  // 3. Kawase down then up.
  const float offset = (spread_px * 0.5F) / (3 * ((1 << cache->levels) - 1));
  for (int i = 1; i <= cache->levels; i++) {
    light_blur(pass, cache, i - 1, i, FX_VK_SHADER_BLUR1, offset, true);
  }
  for (int i = cache->levels; i > 0; i--) {
    light_blur(pass, cache, i, i - 1, FX_VK_SHADER_BLUR2, offset, false);
  }
  cache->valid = true;
}

void fx_render_pass_add_effect_light(
    struct fx_render_pass* pass, struct fx_effect_light_cache* cache, const struct fx_effect_light* light,
    const struct wlr_box* box, const pixman_region32_t* clip
) {
  struct fx_renderer* renderer = pass->buffer->renderer;
  if (cache == NULL || !cache->valid || cache->renderer != renderer) {
    return;
  }
  const struct wlr_fbox uv = {.width = 1, .height = 1};
  struct vk_vert_ubo vert = {0};
  make_proj_mat4(vert.proj, pass->projection_matrix, box);
  make_tex_mat4(vert.tex_proj, WL_OUTPUT_TRANSFORM_NORMAL, &uv);
  struct vk_effect_light_frag_ubo frag = {
      .gain = light->intensity,
      .linear = (int32_t)linear_sdr_tf(pass),
      .emission = 0,
  };
  struct fx_vk_sampler_binding samplers[FX_VK_MAX_SAMPLERS] = {
      [0] = {.image = &cache->images[0], .nearest = false},
  };
  render_pass_mark_updated(pass, box, clip);
  vk_draw_quad(
      pass, &pass->buffer->image, FX_VK_SHADER_EFFECT_LIGHT, FX_VK_BLEND_SCREEN, &vert, &frag, sizeof(frag), samplers,
      box, clip
  );
}

// Draws `texture` through the composite's program over `composite->box`, the
// drawn box. `source_box` is the region of `texture` that maps onto it.
static bool effect_cache_key_equal(const struct fx_effect_cache_key* a, const struct fx_effect_cache_key* b) {
  return a->serial == b->serial
      && a->shader == b->shader
      && wlr_box_equal(&a->box, &b->box)
      && wlr_box_equal(&a->logical_box, &b->logical_box)
      && a->scale == b->scale
      && a->transform == b->transform
      && a->expand == b->expand
      && a->has_geometry == b->has_geometry
      && (!a->has_geometry
          || (wlr_box_equal(&a->geometry.hole, &b->geometry.hole)
              && memcmp(a->geometry.radius, b->geometry.radius, sizeof(a->geometry.radius)) == 0));
}

static void effect_composite(
    struct fx_render_pass* pass, const struct fx_effect_composite* composite, struct wlr_texture* texture,
    const struct wlr_box* source_box
) {
  struct fx_effect_shader* shader = composite->shader;
  const struct fx_animation_parameters* parameters = composite->parameters;
  const enum wl_output_transform transform = composite->transform;
  const pixman_region32_t* capture_clip = composite->capture_clip;
  const pixman_region32_t* output_clip = composite->output_clip;
  const int expand = composite->expand;
  const bool update_history = composite->update_history;
  const float* corner_radius = composite->corner_radius;
  const struct wlr_box* box = &composite->box;
  const struct wlr_box* logical_box = &composite->logical_box;
  const struct fx_effect_geometry* geometry = composite->geometry;
  struct fx_renderer* renderer = pass->buffer->renderer;
  struct fx_animation_output_history* output_history = NULL;
  struct wlr_texture* previous_texture = NULL;
  struct wlr_box previous_box = {0};
  const uint32_t format = offscreen_buffer_format(pass, true);
  // A kept result goes through the history entry's result buffer, as a
  // history program's result goes through its own buffers.
  const bool cacheable = composite->cache != NULL && update_history && !fx_effect_shader_uses_history(shader);
  bool cache_result = false;
  if ((shader->uses_history || cacheable) && composite->history != NULL && composite->output != NULL) {
    output_history =
        animation_history_get_output(composite->history, composite->output, renderer, composite->role, update_history);
    if (output_history != NULL && update_history && !animation_history_matches(output_history, format, transform)) {
      animation_history_set_format(output_history, format, transform);
    }
    if (output_history != NULL && cacheable) {
      const bool repeated =
          output_history->has_last_key && effect_cache_key_equal(&output_history->last_key, composite->cache);
      if (!repeated) {
        // The kept result belongs to inputs that are gone.
        animation_output_history_drop_result(output_history);
        output_history->last_key = *composite->cache;
        output_history->has_last_key = true;
      }
      cache_result = repeated && composite->cache_complete;
    }
    if (shader->uses_history
        && output_history != NULL
        && output_history->valid
        && animation_history_matches(output_history, format, transform)) {
      struct fx_framebuffer* previous = output_history->buffers[output_history->previous];
      previous_texture = fx_texture_from_framebuffer(renderer, previous, previous->buffer);
      if (previous_texture != NULL) {
        previous_box = (struct wlr_box){
            .width = previous_texture->width,
            .height = previous_texture->height,
        };
      }
    }
  }
  const bool write_history =
      update_history && !(parameters->freeze_history && output_history != NULL && output_history->valid);
  if (output_history != NULL
      && write_history
      && !output_history->allocation_failed
      && box->width > 0
      && box->height > 0
      && pass->fx_offscreen_buffers != NULL
      && pass->fx_offscreen_buffers->allocator != NULL) {
    const unsigned write = output_history->valid ? output_history->previous ^ 1 : 0;
    struct fx_framebuffer** target = cache_result ? &output_history->result : &output_history->buffers[write];
    if (cache_result) {
      // Overwritten below; valid again only once this pass submits.
      output_history->result_valid = false;
    }
    bool failed = false;
    fx_framebuffer_get_or_create_custom(
        renderer, pass->fx_offscreen_buffers->allocator, box->width, box->height, format, target, &failed
    );
    output_history->allocation_failed = failed;
    struct fx_framebuffer* result = *target;
    struct wlr_texture* result_texture =
        !failed && result != NULL ? fx_texture_from_framebuffer(renderer, result, result->buffer) : NULL;
    if (result_texture != NULL) {
      const bool queued = cache_result
          ? animation_history_queue_result(
                pass, output_history, composite->cache, linear_sdr_tf(pass), pass->has_color_transform
            )
          : animation_history_queue_update(pass, output_history, write);
      if (!queued) {
        pass->animation_failed = true;
        wlr_texture_destroy(result_texture);
        goto fallback;
      }
      vk_clear_image((VkCommandBuffer)pass->vk_cmd, &result->image, 0.0F, 0.0F, 0.0F, 0.0F);
      float history_projection[9];
      matrix_projection(history_projection, box->width, box->height, WL_OUTPUT_TRANSFORM_FLIPPED_180);
      const struct wlr_box history_box = {
          .width = box->width,
          .height = box->height,
      };
      pixman_region32_t history_clip;
      const pixman_region32_t* history_clip_ptr = NULL;
      if (capture_clip != NULL) {
        pixman_region32_init(&history_clip);
        pixman_region32_copy(&history_clip, capture_clip);
        pixman_region32_translate(&history_clip, -box->x, -box->y);
        pixman_region32_intersect_rect(&history_clip, &history_clip, 0, 0, box->width, box->height);
        history_clip_ptr = &history_clip;
      }
      draw_animation_texture_to(
          pass, &result->image, texture, shader, parameters, &history_box, source_box, logical_box, expand, geometry,
          corner_radius, composite->pointer, composite->pointer_path, composite->audio, transform, history_clip_ptr,
          previous_texture, previous_texture != NULL ? &previous_box : NULL, history_projection, false, false,
          composite->blurred_texture, composite
      );
      if (history_clip_ptr != NULL) {
        pixman_region32_fini(&history_clip);
      }
      struct fx_render_texture_options result_options = {
          .base = {
              .texture = result_texture,
              .dst_box = *box,
              .clip = output_clip,
              .filter_mode = WLR_SCALE_FILTER_NEAREST,
              .blend_mode = composite->replace ? WLR_RENDER_BLEND_MODE_NONE : WLR_RENDER_BLEND_MODE_PREMULTIPLIED,
              .transfer_function = pass->has_color_transform ? WLR_COLOR_TRANSFER_FUNCTION_EXT_LINEAR : 0,
          },
      };
      fx_render_pass_add_texture(pass, &result_options);
      wlr_texture_destroy(result_texture);
      if (composite->light != NULL) {
        emit_light(
            pass, composite, texture, source_box, previous_texture, previous_texture != NULL ? &previous_box : NULL,
            box, logical_box, geometry
        );
      }
      if (previous_texture != NULL) {
        wlr_texture_destroy(previous_texture);
      }
      return;
    }
    if (result_texture != NULL) {
      wlr_texture_destroy(result_texture);
    }
    pass->animation_failed = true;
    if (!failed) {
      output_history->allocation_failed = true;
    }
  }
fallback:
  draw_animation_texture(
      pass, texture, shader, parameters, box, source_box, logical_box, expand, geometry, corner_radius,
      composite->pointer, composite->pointer_path, composite->audio, transform, output_clip, previous_texture,
      previous_texture != NULL ? &previous_box : NULL, pass->projection_matrix, !composite->replace, true,
      composite->blurred_texture, composite
  );
  if (composite->light != NULL) {
    emit_light(
        pass, composite, texture, source_box, previous_texture, previous_texture != NULL ? &previous_box : NULL, box,
        logical_box, geometry
    );
  }
  if (previous_texture != NULL) {
    wlr_texture_destroy(previous_texture);
  }
}

// Looks the entry up without creating it or adopting `renderer`.
static struct fx_animation_output_history* effect_cache_lookup(
    struct fx_animation_history* history, struct wlr_output* output, struct fx_renderer* renderer, unsigned role,
    const struct fx_effect_cache_key* key, const struct fx_effect_light_cache* light,
    const struct fx_render_pass* pass
) {
  if (history == NULL || output == NULL || key == NULL) {
    return NULL;
  }
  struct fx_animation_output_history* output_history;
  wl_list_for_each(output_history, &history->outputs, link) {
    if (output_history->output != output || output_history->role != role) {
      continue;
    }
    if (output_history->renderer != renderer
        || !output_history->result_valid
        || output_history->result == NULL
        || !effect_cache_key_equal(&output_history->result_key, key)) {
      return NULL;
    }
    // The light pyramid holds the emission of the last composite; a new or
    // reset cache has none, and only a composite fills it.
    if (light != NULL && (!light->valid || light->renderer != renderer)) {
      return NULL;
    }
    if (pass != NULL
        && (output_history->format != offscreen_buffer_format(pass, true)
            || output_history->result_sdr_tf != linear_sdr_tf(pass)
            || output_history->result_linear != pass->has_color_transform)) {
      return NULL;
    }
    return output_history;
  }
  return NULL;
}

bool fx_effect_cache_matches(
    struct fx_animation_history* history, struct wlr_output* output, struct fx_renderer* renderer, unsigned role,
    const struct fx_effect_cache_key* key, const struct fx_effect_light_cache* light,
    const struct fx_render_pass* pass
) {
  return effect_cache_lookup(history, output, renderer, role, key, light, pass) != NULL;
}

bool fx_render_pass_draw_effect_cache(struct fx_render_pass* pass, const struct fx_effect_composite* composite) {
  struct fx_renderer* renderer = pass->buffer->renderer;
  struct fx_animation_output_history* output_history = effect_cache_lookup(
      composite->history, composite->output, renderer, composite->role, composite->cache, composite->light, pass
  );
  if (output_history == NULL) {
    return false;
  }
  struct wlr_texture* texture =
      fx_texture_from_framebuffer(renderer, output_history->result, output_history->result->buffer);
  if (texture == NULL) {
    // Recompute on the next frame instead of failing again.
    animation_output_history_drop_result(output_history);
    return false;
  }
  struct wlr_box box = composite->box;
  struct wlr_box logical_box = composite->logical_box;
  expand_animation_boxes(&box, &logical_box, composite->expand);
  struct fx_render_texture_options options = {
      .base = {
          .texture = texture,
          .dst_box = box,
          .clip = composite->output_clip,
          .filter_mode = WLR_SCALE_FILTER_NEAREST,
          .blend_mode = WLR_RENDER_BLEND_MODE_PREMULTIPLIED,
          .transfer_function = pass->has_color_transform ? WLR_COLOR_TRANSFER_FUNCTION_EXT_LINEAR : 0,
      },
  };
  fx_render_pass_add_texture(pass, &options);
  wlr_texture_destroy(texture);
  return true;
}

void fx_render_pass_end_workspace(struct fx_render_pass* pass, const struct fx_effect_composite* composite) {
  struct wlr_texture* incoming = pop_animation_capture(pass);
  struct wlr_texture* outgoing = pop_animation_capture(pass);
  pass->workspace_incoming = incoming;
  effect_composite(pass, composite, outgoing, &composite->box);
  pass->workspace_incoming = NULL;
  wlr_texture_destroy(outgoing);
  wlr_texture_destroy(incoming);
}

// One preset per scene slot. Each pass reads the previous result and can
// sample the original input. Only the final pass writes to the destination.
static bool material_composite(
    struct fx_render_pass* pass, const struct fx_effect_composite* composite, struct wlr_texture* source,
    struct fx_framebuffer* target
) {
  const struct fx_effect_shader* head = composite->shader;
  if (head->pass_count == 0 && target == pass->buffer) {
    effect_composite(pass, composite, source, &composite->box);
    return true;
  }
  struct fx_animation_history* history = composite->history;
  if (history != NULL && head->pass_count > 0 && head->uses_history && history->pass_count != head->pass_count) {
    fx_animation_history_reset(history);
    history->passes = calloc(head->pass_count, sizeof(*history->passes));
    if (history->passes == NULL) {
      pass->animation_failed = true;
      return false;
    }
    history->pass_count = head->pass_count;
    for (unsigned i = 0; i < history->pass_count; ++i) {
      fx_animation_history_init(&history->passes[i]);
    }
  }

  struct fx_framebuffer* saved = pass->buffer;
  const bool suppress = pass->suppress_updated;
  struct fx_framebuffer* buffers[2] = {0};
  struct wlr_texture* textures[2] = {0};
  bool ok = true;
  for (unsigned i = 0; i < 2 && i < head->pass_count; ++i) {
    buffers[i] = acquire_scratch_buffer(pass, true, fb_width(target), fb_height(target));
    if (buffers[i] != NULL) {
      textures[i] = fx_texture_from_framebuffer(target->renderer, buffers[i], buffers[i]->buffer);
    }
    if (textures[i] == NULL) {
      ok = false;
      break;
    }
  }

  // A later pass can sample anywhere inside the preset's box, even on partial damage.
  const struct wlr_box* box = &composite->box;
  pixman_region32_t complete;
  pixman_region32_init_rect(&complete, box->x, box->y, box->width, box->height);
  for (unsigned i = 0; ok && i <= head->pass_count; ++i) {
    const bool last = i == head->pass_count;
    struct fx_effect_composite draw = *composite;
    draw.raw_texture = source;
    if (i > 0) {
      draw.shader = head->passes[i - 1];
      draw.history = history != NULL && history->passes != NULL ? &history->passes[i - 1] : NULL;
    }
    if (!last) {
      draw.mask_disabled = true;
      draw.capture_clip = &complete;
      draw.output_clip = &complete;
    }
    pass->buffer = last ? target : buffers[i % 2];
    pass->suppress_updated = suppress || pass->buffer != saved;
    effect_composite(pass, &draw, i == 0 ? source : textures[(i - 1) % 2], box);
  }
  pixman_region32_fini(&complete);
  pass->buffer = saved;
  pass->suppress_updated = suppress;
  for (unsigned i = 0; i < 2; ++i) {
    if (textures[i] != NULL) {
      wlr_texture_destroy(textures[i]);
    }
    fx_scratch_release(pass->fx_offscreen_buffers, buffers[i]);
  }
  if (!ok) {
    pass->animation_failed = true;
  }
  return ok;
}

void fx_render_pass_end_effect(struct fx_render_pass* pass, const struct fx_effect_composite* composite) {
  struct fx_effect_composite drawn = *composite;
  expand_animation_boxes(&drawn.box, &drawn.logical_box, composite->expand);
  struct fx_effect_geometry shifted;
  if (composite->geometry != NULL) {
    shifted = *composite->geometry;
    int dx = (drawn.box.width - composite->box.width) / 2;
    int dy = (drawn.box.height - composite->box.height) / 2;
    wlr_output_transform_coords(composite->transform, &dx, &dy);
    shifted.hole.x += dx;
    shifted.hole.y += dy;
    drawn.geometry = &shifted;
  }
  const struct wlr_box capture_box = pass->animation_boxes[pass->animation_depth - 1];
  struct wlr_texture* texture = pop_animation_capture(pass);
  if (pass->isolation_content && pass->animation_depth == pass->isolation_depth) {
    fx_render_pass_cancel_isolation(pass);
  }
  struct wlr_box source_box = drawn.box;
  source_box.x -= capture_box.x;
  source_box.y -= capture_box.y;
  effect_composite(pass, &drawn, texture, &source_box);
  wlr_texture_destroy(texture);
}

void fx_render_pass_effect_in_place(struct fx_render_pass* pass, const struct fx_effect_composite* composite) {
  if (pass->fx_offscreen_buffers == NULL) {
    return;
  }
  // umbriel_mask rounds umbriel_size, so the drawn box is the node box.
  struct fx_effect_composite in_place = *composite;
  in_place.expand = 0;
  in_place.replace = true;
  const struct wlr_box target_box = {.width = fb_width(pass->buffer), .height = fb_height(pass->buffer)};
  struct wlr_box visible;
  if (!wlr_box_intersection(&visible, &in_place.box, &target_box)) {
    return;
  }
  // Sampled from a copy: a program may read any texel of its rectangle while
  // writing others, which GL forbids on the bound target.
  struct fx_framebuffer* source =
      acquire_scratch_buffer(pass, true, fb_width(pass->buffer), fb_height(pass->buffer));
  if (source == NULL) {
    return;
  }
  pixman_region32_t region;
  pixman_region32_init_rect(&region, visible.x, visible.y, visible.width, visible.height);
  const bool copied = fx_render_pass_read_to_buffer(pass, &region, source, pass->buffer);
  pixman_region32_fini(&region);
  struct wlr_texture* texture =
      copied ? fx_texture_from_framebuffer(pass->buffer->renderer, source, source->buffer) : NULL;
  // Without a copy of this frame's pixels the subtree stays as drawn.
  if (texture == NULL) {
    fx_scratch_release(pass->fx_offscreen_buffers, source);
    pass->animation_failed = true;
    struct fx_renderer* renderer = pass->buffer->renderer;
    if (!renderer->in_place_copy_failure_logged) {
      renderer->in_place_copy_failure_logged = true;
      wlr_log(WLR_ERROR, "Cannot copy the target for an in-place effect; drawing it without the effect");
    }
    return;
  }
  material_composite(pass, &in_place, texture, pass->buffer);
  wlr_texture_destroy(texture);
  fx_scratch_release(pass->fx_offscreen_buffers, source);
}

void fx_render_pass_end_animation(
    struct fx_render_pass* pass, struct fx_effect_shader* shader, const struct fx_animation_parameters* parameters,
    const struct wlr_box* box, const struct wlr_box* logical_box, enum wl_output_transform transform,
    const pixman_region32_t* clip, int expand
) {
  const struct fx_effect_composite composite = {
      .shader = shader,
      .parameters = parameters,
      .box = *box,
      .logical_box = *logical_box,
      .transform = transform,
      .expand = expand,
      .capture_clip = clip,
      .output_clip = clip,
  };
  fx_render_pass_end_effect(pass, &composite);
}

// Decodes an SDR color channel with the pass sdr_tf.
static float sdr_to_linear(const struct fx_render_pass* pass, float electrical) {
  electrical = fmaxf(electrical, 0.0F);
  if (pass->sdr_tf == WLR_COLOR_TRANSFER_FUNCTION_GAMMA22) {
    return powf(electrical, 2.2F);
  }
  return electrical <= 0.04045F ? electrical / 12.92F : powf((electrical + 0.055F) / 1.055F, 2.4F);
}

bool fx_render_pass_end_animation_shadow(
    struct fx_render_pass* pass, float softness, float offset_x, float offset_y, const float color[4],
    const pixman_region32_t* clip, struct wlr_texture** out_caster
) {
  if (out_caster != NULL) {
    *out_caster = NULL;
  }
  struct fx_renderer* renderer = pass->buffer->renderer;
  if (!renderer->animation_shadow_attempted) {
    renderer->animation_shadow_attempted = true;
    // Two bounded separable passes, independent of shadow softness. The
    // analytic shadow also uses sigma = softness / 2 and a finite extent.
    renderer->animation_shadow_horizontal = fx_effect_shader_create(
        &renderer->wlr_renderer, FX_EFFECT_ANIMATION,
        "uniform vec2 shadow_step;\n"
        "vec4 animation(vec2 uv) {\n"
        " float a = 0.0; float total = 0.0;\n"
        " for (int i = -8; i <= 8; i++) {\n"
        "  float distance = float(i) / 4.0;\n"
        "  float weight = exp(-0.5 * distance * distance);\n"
        "  a += umbriel_sample(clamp(uv + float(i) * shadow_step,\n"
        "       vec2(0.5) / umbriel_size, vec2(1.0) - vec2(0.5) / umbriel_size)).a * weight;\n"
        "  total += weight;\n"
        " } return vec4(a / total);\n"
        "}\n",
        "internal shadow horizontal"
    );
    renderer->animation_shadow_vertical = fx_effect_shader_create(
        &renderer->wlr_renderer, FX_EFFECT_ANIMATION,
        "uniform vec2 shadow_step; uniform vec2 shadow_offset;\n"
        "uniform vec4 shadow_color;\n"
        "vec4 animation(vec2 uv) {\n"
        " float hole = 1.0 - smoothstep(0.0, 0.003921569, umbriel_sample_previous(uv).a);\n"
        " if (hole <= 0.0) return vec4(0.0);\n"
        " float a = 0.0; float total = 0.0;\n"
        " for (int i = -8; i <= 8; i++) {\n"
        "  float distance = float(i) / 4.0;\n"
        "  float weight = exp(-0.5 * distance * distance);\n"
        "  a += umbriel_sample(clamp(uv - shadow_offset + float(i) * shadow_step,\n"
        "       vec2(0.5) / umbriel_size, vec2(1.0) - vec2(0.5) / umbriel_size)).a * weight;\n"
        "  total += weight;\n"
        " } return shadow_color * (a / total) * hole;\n"
        "}\n",
        "internal shadow vertical"
    );
  }
  struct fx_effect_shader* horizontal = renderer->animation_shadow_horizontal;
  struct fx_effect_shader* vertical = renderer->animation_shadow_vertical;
  const struct wlr_box caster_box = pass->animation_boxes[pass->animation_depth - 1];
  struct wlr_texture* caster = pass->animation_textures[pass->animation_depth - 1];
  const struct wlr_box full = {.width = caster->width, .height = caster->height};
  const float reduction = fmaxf(1.0F, softness / 8.0F);
  const struct wlr_box reduced = {
      .width = (int)ceilf(full.width / reduction),
      .height = (int)ceilf(full.height / reduction),
  };
  if (horizontal == NULL || vertical == NULL || !push_capture(pass, &reduced, false)) {
    wlr_texture_destroy(pop_animation_capture(pass));
    return false;
  }
  const struct fx_animation_parameters params = {0};
  const float h_step[2] = {softness / (8.0F * full.width), 0.0F};
  fx_effect_shader_bind_uniform_data(horizontal, "shadow_step", FX_UNIFORM_VEC2, 1, h_step, sizeof(h_step));
  draw_animation_texture(
      pass, caster, horizontal, &params, &reduced, &full, &full, 0, NULL, NULL, NULL, NULL, NULL,
      WL_OUTPUT_TRANSFORM_NORMAL, NULL, NULL, NULL, pass->projection_matrix, true, true, NULL, NULL
  );
  struct wlr_texture* blurred = pop_animation_capture(pass);
  struct fx_framebuffer* caster_fb = NULL;
  pop_animation_capture_fb(pass, &caster_fb);
  const float v_step[2] = {0.0F, softness / (8.0F * full.height)};
  const float v_offset[2] = {offset_x / full.width, offset_y / full.height};
  float premult[4] = {color[0], color[1], color[2], color[3]};
  for (unsigned i = 0; i < 3; i++) {
    premult[i] = (pass->has_color_transform ? sdr_to_linear(pass, premult[i]) : premult[i]) * premult[3];
  }
  fx_effect_shader_bind_uniform_data(vertical, "shadow_step", FX_UNIFORM_VEC2, 1, v_step, sizeof(v_step));
  fx_effect_shader_bind_uniform_data(vertical, "shadow_offset", FX_UNIFORM_VEC2, 1, v_offset, sizeof(v_offset));
  fx_effect_shader_bind_uniform_data(vertical, "shadow_color", FX_UNIFORM_VEC4, 1, premult, sizeof(premult));
  draw_animation_texture(
      pass, blurred, vertical, &params, &caster_box, &reduced, &reduced, 0, NULL, NULL, NULL, NULL, NULL,
      WL_OUTPUT_TRANSFORM_NORMAL, clip, caster, &full, pass->projection_matrix, true, true, NULL, NULL
  );
  wlr_texture_destroy(blurred);
  if (out_caster != NULL) {
    assert(pass->shadow_caster_fb == NULL);
    pass->shadow_caster_fb = caster_fb;
    *out_caster = caster;
  } else {
    wlr_texture_destroy(caster);
    fx_scratch_release(pass->fx_offscreen_buffers, caster_fb);
  }
  return true;
}

static void
render_pass_mark_updated(struct fx_render_pass* pass, const struct wlr_box* box, const pixman_region32_t* clip) {
  if (pass->animation_depth > 0
      && !pass->suppress_capture_draws
      && box != NULL
      && box->width > 0
      && box->height > 0
      && (clip == NULL || pixman_region32_not_empty(clip))) {
    pass->animation_has_draws[pass->animation_depth - 1] = true;
  }
  if ((!pass->has_color_transform && !pass->offscreen_composition) || pass->suppress_updated) {
    return;
  }
  pixman_region32_t region;
  pixman_region32_init_rect(&region, box->x, box->y, box->width, box->height);
  if (clip != NULL) {
    pixman_region32_intersect(&region, &region, clip);
  }
  pixman_region32_union(&pass->updated_region, &pass->updated_region, &region);
  pixman_region32_fini(&region);
}

static float color_to_linear_premult(const struct fx_render_pass* pass, float electrical, float alpha) {
  return alpha == 0.0F ? 0.0F : sdr_to_linear(pass, electrical / alpha) * alpha;
}

static struct wlr_render_color pass_color(struct fx_render_pass* pass, const struct wlr_render_color* color) {
  if (!pass->has_color_transform) {
    return *color;
  }
  return (struct wlr_render_color){
      .r = color_to_linear_premult(pass, color->r, color->a),
      .g = color_to_linear_premult(pass, color->g, color->a),
      .b = color_to_linear_premult(pass, color->b, color->a),
      .a = color->a,
  };
}

static float* pass_gradient_colors(struct fx_render_pass* pass, const struct fx_gradient* gradient) {
  if (!pass->has_color_transform) {
    return gradient->colors;
  }
  float* colors = calloc(gradient->count * 4, sizeof(float));
  if (colors == NULL) {
    return NULL;
  }
  for (int i = 0; i < gradient->count; i++) {
    const float* input = &gradient->colors[i * 4];
    float* output = &colors[i * 4];
    output[0] = color_to_linear_premult(pass, input[0], input[3]);
    output[1] = color_to_linear_premult(pass, input[1], input[3]);
    output[2] = color_to_linear_premult(pass, input[2], input[3]);
    output[3] = input[3];
  }
  return colors;
}

static bool apply_clip_region(
    pixman_region32_t* clip_region, const struct wlr_box* clipped_region_box, const struct fx_corner_fradii* corners,
    bool inside
) {
  if (wlr_box_empty(clipped_region_box)) {
    return false;
  }

  if (inside) {
    pixman_region32_intersect_rect(
        clip_region, clip_region, clipped_region_box->x, clipped_region_box->y, clipped_region_box->width,
        clipped_region_box->height
    );
    return true;
  }

  // The shader owns the rounded boundary. Remove only the central cross that
  // is certainly inside the hole, leaving every corner pixel for exact GPU
  // coverage. Smooth G2 corners extend up to FX_SMOOTH_CORNER_EXTENT * r
  // (clamped to half_min) from each edge.
  const float half_min = (float)fmin(clipped_region_box->width, clipped_region_box->height) * 0.5f;
  const int top = ceilf(fminf(fmaxf(corners->top_left, corners->top_right) * (float)FX_SMOOTH_CORNER_EXTENT, half_min));
  const int bottom =
      ceilf(fminf(fmaxf(corners->bottom_left, corners->bottom_right) * (float)FX_SMOOTH_CORNER_EXTENT, half_min));
  const int left =
      ceilf(fminf(fmaxf(corners->top_left, corners->bottom_left) * (float)FX_SMOOTH_CORNER_EXTENT, half_min));
  const int right =
      ceilf(fminf(fmaxf(corners->top_right, corners->bottom_right) * (float)FX_SMOOTH_CORNER_EXTENT, half_min));

  const int horizontal_height = clipped_region_box->height - top - bottom;
  if (horizontal_height > 0) {
    pixman_region32_t horizontal;
    pixman_region32_init_rect(
        &horizontal, clipped_region_box->x, clipped_region_box->y + top, clipped_region_box->width, horizontal_height
    );
    pixman_region32_subtract(clip_region, clip_region, &horizontal);
    pixman_region32_fini(&horizontal);
  }

  const int vertical_width = clipped_region_box->width - left - right;
  if (vertical_width > 0) {
    pixman_region32_t vertical;
    pixman_region32_init_rect(
        &vertical, clipped_region_box->x + left, clipped_region_box->y, vertical_width, clipped_region_box->height
    );
    pixman_region32_subtract(clip_region, clip_region, &vertical);
    pixman_region32_fini(&vertical);
  }

  return true;
}

static bool color_primaries_equal(const struct wlr_color_primaries* a, const struct wlr_color_primaries* b) {
  return a->red.x == b->red.x
      && a->red.y == b->red.y
      && a->green.x == b->green.x
      && a->green.y == b->green.y
      && a->blue.x == b->blue.x
      && a->blue.y == b->blue.y
      && a->white.x == b->white.x
      && a->white.y == b->white.y;
}

static void transpose_color_matrix(float out[static 9], const float matrix[static 9]) {
  out[0] = matrix[0];
  out[1] = matrix[3];
  out[2] = matrix[6];
  out[3] = matrix[1];
  out[4] = matrix[4];
  out[5] = matrix[7];
  out[6] = matrix[2];
  out[7] = matrix[5];
  out[8] = matrix[8];
}

struct output_transform_state {
  float matrix[9];
  enum wlr_color_transfer_function tf;
  struct wlr_color_transform_lut_3x1d* lut;
  struct wlr_color_transform* icc;
  bool has_matrix;
  bool has_eotf;
};

static bool output_transform_collect(struct output_transform_state* state, struct wlr_color_transform* transform) {
  switch (transform->type) {
  case COLOR_TRANSFORM_MATRIX: {
    if (state->has_matrix || state->has_eotf || state->icc != NULL || state->lut != NULL) {
      return false;
    }
    struct wlr_color_transform_matrix* matrix = wl_container_of(transform, matrix, base);
    transpose_color_matrix(state->matrix, matrix->matrix);
    state->has_matrix = true;
    return true;
  }
  case COLOR_TRANSFORM_INVERSE_EOTF: {
    if (state->has_eotf || state->icc != NULL || state->lut != NULL) {
      return false;
    }
    struct wlr_color_transform_inverse_eotf* eotf = wlr_color_transform_inverse_eotf_from_base(transform);
    state->tf = eotf->tf;
    state->has_eotf = true;
    return true;
  }
  case COLOR_TRANSFORM_LUT_3X1D:
    if (state->lut != NULL) {
      return false;
    }
    state->lut = color_transform_lut_3x1d_from_base(transform);
    return state->lut->dim > 0;
  case COLOR_TRANSFORM_PIPELINE: {
    struct wlr_color_transform_pipeline* pipeline = wl_container_of(transform, pipeline, base);
    for (size_t i = 0; i < pipeline->len; i++) {
      if (!output_transform_collect(state, pipeline->transforms[i])) {
        return false;
      }
    }
    return true;
  }
  case COLOR_TRANSFORM_LCMS2:
    if (state->icc != NULL || state->has_matrix || state->has_eotf || state->lut != NULL) {
      return false;
    }
    state->icc = transform;
    return true;
  }
  return false;
}

static void log_unsupported_output_transform(void) {
  static struct timespec last_log;
  struct timespec now;
  clock_gettime(CLOCK_MONOTONIC, &now);
  if (last_log.tv_sec != 0 && now.tv_sec - last_log.tv_sec < 5) {
    return;
  }
  last_log = now;
  wlr_log(WLR_ERROR, "Unsupported output color transform");
}

static bool upload_color_table(
    struct fx_vk_device* vk, size_t width, size_t height, const uint8_t* rgba_data, struct fx_vk_image* out
) {
  if (width == 0 || height == 0 || width > INT32_MAX || height > INT32_MAX) {
    return false;
  }
  const VkImageUsageFlags usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
  if (!fx_vk_image_create_2d(vk, (int)width, (int)height, DRM_FORMAT_ABGR8888, usage, out)) {
    return false;
  }
  if (!fx_vk_image_upload_shm(out, rgba_data, (uint32_t)(width * 4), 0, 0, (int)width, (int)height)) {
    fx_vk_image_destroy(out);
    return false;
  }
  return true;
}

static bool
upload_lut_texture(struct fx_vk_device* vk, const struct wlr_color_transform_lut_3x1d* lut, struct fx_vk_image* out) {
  if (lut->dim > INT32_MAX / 12) {
    return false;
  }
  uint8_t* data = malloc(lut->dim * 3 * 4);
  if (data == NULL) {
    return false;
  }
  for (size_t i = 0; i < lut->dim * 3; i++) {
    uint8_t hi = lut->lut_3x1d[i] >> 8;
    uint8_t lo = lut->lut_3x1d[i] & 0xFF;
    data[i * 4 + 0] = hi;
    data[i * 4 + 1] = hi;
    data[i * 4 + 2] = hi;
    data[i * 4 + 3] = lo;
  }
  const bool uploaded = upload_color_table(vk, lut->dim, 3, data, out);
  free(data);
  return uploaded;
}

enum { ICC_LUT_DIM = 65, ICC_LUT_TILES_PER_ROW = 8 };

static float icc_input_coordinate(size_t index, bool decode) {
  const float value = (float)index / (ICC_LUT_DIM - 1);
  if (decode) {
    return value;
  }
  return value <= 0.04045f ? value / 12.92f : powf((value + 0.055f) / 1.055f, 2.4f);
}

static bool upload_icc_lut_texture(
    struct fx_vk_device* vk, struct wlr_color_transform* transform, bool decode, struct fx_vk_image* out
) {
  const size_t dim = ICC_LUT_DIM;
  const size_t columns = ICC_LUT_TILES_PER_ROW;
  const size_t width = 2 * columns * dim;
  const size_t height = ((dim + columns - 1) / columns) * dim;
  uint8_t* data = calloc(width * height, 4);
  if (data == NULL) {
    return false;
  }
  float coordinates[ICC_LUT_DIM];
  for (size_t i = 0; i < dim; i++) {
    coordinates[i] = icc_input_coordinate(i, decode);
  }
  for (size_t b = 0; b < dim; b++) {
    const size_t tile_x = 2 * (b % columns) * dim;
    const size_t tile_y = (b / columns) * dim;
    for (size_t g = 0; g < dim; g++) {
      for (size_t r = 0; r < dim; r++) {
        const float in[3] = {coordinates[r], coordinates[g], coordinates[b]};
        float out_rgb[3];
        wlr_color_transform_eval(transform, out_rgb, in);
        uint8_t* high = &data[4 * ((tile_y + g) * width + tile_x + r)];
        uint8_t* low = high + 4 * dim;
        for (size_t channel = 0; channel < 3; channel++) {
          if (!isfinite(out_rgb[channel])) {
            free(data);
            return false;
          }
          const float value = decode ? (out_rgb[channel] + 1.0f) / 3.0f : out_rgb[channel];
          const uint16_t code = lroundf(fminf(fmaxf(value, 0.0f), 1.0f) * UINT16_MAX);
          high[channel] = code >> 8;
          low[channel] = code & 0xff;
        }
        high[3] = 255;
        low[3] = 255;
      }
    }
  }
  const bool uploaded = upload_color_table(vk, width, height, data, out);
  free(data);
  return uploaded;
}

void fx_lut_texture_destroy(struct fx_lut_texture* lut) {
  wl_list_remove(&lut->link);
  wlr_addon_finish(&lut->addon);
  fx_vk_image_destroy(&lut->image);
  free(lut);
}

static void lut_texture_handle_destroy(struct wlr_addon* addon) {
  struct fx_lut_texture* lut = wl_container_of(addon, lut, addon);
  fx_lut_texture_destroy(lut);
}

static const struct wlr_addon_interface lut_texture_addon_impl = {
    .name = "fx_lut_texture",
    .destroy = lut_texture_handle_destroy,
};

static struct fx_lut_texture*
get_or_create_lut_texture(struct fx_renderer* renderer, struct wlr_color_transform* transform, bool decode) {
  struct wlr_addon* addon = wlr_addon_find(&transform->addons, renderer, &lut_texture_addon_impl);
  if (addon != NULL) {
    struct fx_lut_texture* lut = NULL;
    return wl_container_of(addon, lut, addon);
  }

  struct fx_lut_texture* lut = calloc(1, sizeof(*lut));
  if (lut == NULL) {
    return NULL;
  }
  lut->renderer = renderer;
  bool uploaded;
  if (transform->type == COLOR_TRANSFORM_LCMS2) {
    lut->dim = ICC_LUT_DIM;
    uploaded = upload_icc_lut_texture(renderer->vk, transform, decode, &lut->image);
  } else {
    struct wlr_color_transform_lut_3x1d* table = color_transform_lut_3x1d_from_base(transform);
    lut->dim = table->dim;
    uploaded = upload_lut_texture(renderer->vk, table, &lut->image);
  }
  if (!uploaded) {
    free(lut);
    return NULL;
  }

  wlr_addon_init(&lut->addon, &transform->addons, renderer, &lut_texture_addon_impl);
  wl_list_insert(&renderer->lut_textures, &lut->link);
  return lut;
}

void fx_render_pass_add_texture(struct fx_render_pass* pass, const struct fx_render_texture_options* fx_options) {
  const struct wlr_render_texture_options* options = &fx_options->base;
  struct fx_renderer* renderer = pass->buffer->renderer;
  struct fx_vk_device* vk = renderer->vk;
  struct fx_texture* texture = fx_get_texture(options->texture);
  if (texture->capture_blocked) {
    pass->capture_blocked = true;
    return;
  }

  if (options->wait_timeline != NULL && vk->procs.import_semaphore_fd != NULL) {
    int sync_fd = wlr_drm_syncobj_timeline_export_sync_file(options->wait_timeline, options->wait_point);
    if (sync_fd >= 0) {
      vk_pass_add_wait_sync_file(pass, sync_fd);
    }
  } else if (texture->buffer != NULL && texture->buffer->buffer != NULL && vk->procs.import_semaphore_fd != NULL) {
    struct wlr_dmabuf_attributes dmabuf = {0};
    if (wlr_buffer_get_dmabuf(texture->buffer->buffer, &dmabuf) && dmabuf.n_planes > 0 && dmabuf.fd[0] >= 0) {
      struct dma_buf_export_sync_file export_args = {
          .flags = DMA_BUF_SYNC_READ,
          .fd = -1,
      };
      if (ioctl(dmabuf.fd[0], DMA_BUF_IOCTL_EXPORT_SYNC_FILE, &export_args) == 0 && export_args.fd >= 0) {
        vk_pass_add_wait_sync_file(pass, export_args.fd);
      }
    }
  }

  const bool has_sampling_clip = !wlr_fbox_empty(&fx_options->sampling_clip_box);
  bool use_effects = has_sampling_clip
      || !fx_corner_fradii_is_empty(&fx_options->corners)
      || clipped_fregion_is_valid(&fx_options->clipped_region);
  bool use_clamp = !wlr_fbox_empty(&fx_options->sample_box);
  bool use_box = fx_options->downsample_box;
  int source = texture->has_alpha ? 1 : 2; // 1 = RGBA, 2 = RGBX
  enum fx_vk_shader_id shader_id = fx_vk_tex_shader_id(source, use_effects, use_clamp, use_box);

  struct wlr_box dst_box;
  struct wlr_fbox src_fbox;
  wlr_render_texture_options_get_src_box(options, &src_fbox);
  wlr_render_texture_options_get_dst_box(options, &dst_box);
  float alpha = wlr_render_texture_options_get_alpha(options);

  float box_ratio_x = 1.0f, box_ratio_y = 1.0f;
  if (use_box) {
    int dst_width = dst_box.width, dst_height = dst_box.height;
    wlr_output_transform_coords(options->transform, &dst_width, &dst_height);
    box_ratio_x = fmax(src_fbox.width / dst_width, 1.0);
    box_ratio_y = fmax(src_fbox.height / dst_height, 1.0);
  }

  const struct wlr_box* clip_box = &dst_box;
  if (!wlr_box_empty(fx_options->clip_box)) {
    clip_box = fx_options->clip_box;
  }

  src_fbox.x /= options->texture->width;
  src_fbox.y /= options->texture->height;
  src_fbox.width /= options->texture->width;
  src_fbox.height /= options->texture->height;

  const struct wlr_fbox sample_box = fx_options->sample_box;
  const float sample_bounds[4] = {
      (sample_box.x + 0.5) / options->texture->width,
      (sample_box.y + 0.5) / options->texture->height,
      (sample_box.x + sample_box.width - 0.5) / options->texture->width,
      (sample_box.y + sample_box.height - 0.5) / options->texture->height,
  };

  TRACY_ZONE_START;

  bool has_alpha = texture->has_alpha || alpha < 1.0 || use_effects;
  enum fx_vk_blend_mode blend = vk_blend_from_wlr(!has_alpha ? WLR_RENDER_BLEND_MODE_NONE : options->blend_mode);

  pixman_region32_t clip_region;
  if (options->clip) {
    pixman_region32_init(&clip_region);
    pixman_region32_copy(&clip_region, options->clip);
  } else {
    pixman_region32_init_rect(&clip_region, dst_box.x, dst_box.y, dst_box.width, dst_box.height);
  }
  if (has_sampling_clip) {
    const struct wlr_fbox* s = &fx_options->sampling_clip_box;
    const int left = (int)floor(s->x);
    const int top = (int)floor(s->y);
    const int right = (int)ceil(s->x + s->width);
    const int bottom = (int)ceil(s->y + s->height);
    pixman_region32_intersect_rect(
        &clip_region, &clip_region, left, top, right > left ? right - left : 0, bottom > top ? bottom - top : 0
    );
  } else if (!fx_corner_fradii_is_empty(&fx_options->corners)) {
    pixman_region32_intersect_rect(
        &clip_region, &clip_region, clip_box->x, clip_box->y, clip_box->width, clip_box->height
    );
  }
  const struct wlr_box clipped_region_box = fx_options->clipped_region.area;
  struct fx_corner_fradii clipped_region_corners = fx_options->clipped_region.corners;
  apply_clip_region(&clip_region, &clipped_region_box, &clipped_region_corners, fx_options->clipped_region.inside);
  render_pass_mark_updated(pass, &dst_box, &clip_region);

  const bool source_power = fx_options->transfer_function_power > 0.0F;
  struct wlr_color_transform* decode = fx_options->decode_transform;
  const bool source_icc = decode != NULL && decode->type == COLOR_TRANSFORM_LCMS2;
  struct fx_lut_texture* source_lut = NULL;
  if (source_icc || (decode != NULL && decode->type == COLOR_TRANSFORM_LUT_3X1D)) {
    source_lut = get_or_create_lut_texture(renderer, decode, true);
  }
  if (fx_options->decode_transform != NULL && source_lut == NULL && !renderer->content_decode_fallback_logged) {
    renderer->content_decode_fallback_logged = true;
    wlr_log(WLR_ERROR, "Cannot apply the content decode transform; content decodes through the frame's SDR curve");
  }

  struct wlr_color_primaries primaries_srgb;
  wlr_color_primaries_from_named(&primaries_srgb, WLR_COLOR_NAMED_PRIMARIES_SRGB);
  const float lum_multiplier = options->luminance_multiplier != NULL ? *options->luminance_multiplier : 1.0F;
  const bool primaries_passthrough =
      options->primaries == NULL || color_primaries_equal(options->primaries, &primaries_srgb);
  enum wlr_color_transfer_function source_tf = options->transfer_function;
  if (source_tf == 0) {
    source_tf = pass->sdr_tf;
  }
  const enum wlr_color_transfer_function target_tf =
      pass->has_color_transform ? WLR_COLOR_TRANSFER_FUNCTION_EXT_LINEAR : pass->sdr_tf;
  const bool color_passthrough = source_tf == target_tf
      && primaries_passthrough
      && lum_multiplier == 1.0F
      && !fx_options->map_hdr_to_sdr
      && !source_power
      && source_lut == NULL;

  float primaries_matrix[9];
  if (primaries_passthrough) {
    wlr_matrix_identity(primaries_matrix);
  } else {
    float matrix[9];
    color_primaries_transform_relative_colorimetric(options->primaries, &primaries_srgb, matrix);
    transpose_color_matrix(primaries_matrix, matrix);
  }
  const int lut_tf = source_icc ? FX_TRANSFER_FUNCTION_ICC_LUT : FX_TRANSFER_FUNCTION_LUT;
  const int decode_tf = source_power ? FX_TRANSFER_FUNCTION_POWER : source_lut != NULL ? lut_tf : 0;

  struct vk_tex_frag_ubo frag = {0};
  mat3_colmajor_to_mat4(frag.primaries_matrix, primaries_matrix);
  frag.alpha = alpha;
  frag.source_tf = color_passthrough ? 0 : (decode_tf != 0 ? decode_tf : (int32_t)source_tf);
  frag.source_tf_power = source_power ? fx_options->transfer_function_power : 1.0F;
  frag.lum_multiplier = lum_multiplier;
  frag.source_luminances[0] = fx_options->luminances != NULL ? fx_options->luminances->min : 0.01F;
  frag.source_luminances[1] = fx_options->luminances != NULL ? fx_options->luminances->max : 100.0F;
  frag.target_tf = color_passthrough ? 0 : (int32_t)target_tf;
  frag.map_hdr_to_sdr = fx_options->map_hdr_to_sdr ? 1 : 0;
  frag.source_lut_dim = source_lut != NULL ? source_lut->dim : 0.0F;
  frag.discard_transparent = fx_options->discard_transparent;
  if (use_box) {
    frag.box_ratio[0] = box_ratio_x;
    frag.box_ratio[1] = box_ratio_y;
    frag.box_texture_size[0] = (float)options->texture->width;
    frag.box_texture_size[1] = (float)options->texture->height;
    frag.box_tf = color_passthrough ? (int32_t)target_tf : 0;
  }
  if (use_clamp) {
    memcpy(frag.sample_bounds, sample_bounds, sizeof(sample_bounds));
  }
  if (use_effects) {
    struct fx_corner_fradii corners = fx_options->corners;
    if (has_sampling_clip) {
      frag.size[0] = (float)fx_options->sampling_clip_box.width;
      frag.size[1] = (float)fx_options->sampling_clip_box.height;
      frag.position[0] = (float)fx_options->sampling_clip_box.x;
      frag.position[1] = (float)fx_options->sampling_clip_box.y;
    } else {
      frag.size[0] = (float)clip_box->width;
      frag.size[1] = (float)clip_box->height;
      frag.position[0] = (float)clip_box->x;
      frag.position[1] = (float)clip_box->y;
    }
    frag.radius_top_left = corners.top_left;
    frag.radius_top_right = corners.top_right;
    frag.radius_bottom_left = corners.bottom_left;
    frag.radius_bottom_right = corners.bottom_right;
    frag.clip_size[0] = (float)clipped_region_box.width;
    frag.clip_size[1] = (float)clipped_region_box.height;
    frag.clip_inside = fx_options->clipped_region.inside ? 1 : 0;
    frag.clip_position[0] = (float)clipped_region_box.x;
    frag.clip_position[1] = (float)clipped_region_box.y;
    frag.clip_radius_top_left = clipped_region_corners.top_left;
    frag.clip_radius_top_right = clipped_region_corners.top_right;
    frag.clip_radius_bottom_left = clipped_region_corners.bottom_left;
    frag.clip_radius_bottom_right = clipped_region_corners.bottom_right;
    frag.umbriel_corner_shape = (int32_t)renderer->corner_shape;
  }

  struct vk_vert_ubo vert = {0};
  make_proj_mat4(vert.proj, pass->projection_matrix, &dst_box);
  if (!wlr_fbox_empty(&fx_options->sampling_box)) {
    const struct wlr_fbox sampling_box = fx_options->sampling_box;
    float tex_matrix[9];
    make_tex_matrix(tex_matrix, options->transform, &src_fbox);
    wlr_matrix_translate(
        tex_matrix, (dst_box.x - sampling_box.x) / sampling_box.width,
        (dst_box.y - sampling_box.y) / sampling_box.height
    );
    wlr_matrix_scale(tex_matrix, dst_box.width / sampling_box.width, dst_box.height / sampling_box.height);
    mat3_affine_to_mat4(vert.tex_proj, tex_matrix);
  } else {
    make_tex_mat4(vert.tex_proj, options->transform, &src_fbox);
  }

  struct fx_vk_sampler_binding samplers[FX_VK_MAX_SAMPLERS] = {
      [0] = {.image = fx_texture_vk_image(texture), .nearest = options->filter_mode == WLR_SCALE_FILTER_NEAREST},
      [1] = {.image = source_lut != NULL ? &source_lut->image : NULL, .nearest = !source_icc},
  };

  vk_draw_quad(
      pass, &pass->buffer->image, shader_id, blend, &vert, &frag, sizeof(frag), samplers, &dst_box, &clip_region
  );
  pixman_region32_fini(&clip_region);

  TRACY_ZONE_END;
}

// Expands clip by the blur kernel and clamps it to the target. With no clip the
// fallback box bounds the damage, and with neither the whole target is damaged:
// a caller that has a dst box pays only for the kernel halo around it.
static void init_blur_damage_region(
    pixman_region32_t* damage, const pixman_region32_t* clip, const struct wlr_box* fallback, int padding, int width,
    int height
) {
  if (clip != NULL) {
    pixman_region32_init(damage);
    pixman_region32_copy(damage, clip);
  } else if (fallback != NULL) {
    pixman_region32_init_rect(damage, fallback->x, fallback->y, fallback->width, fallback->height);
  } else {
    pixman_region32_init_rect(damage, 0, 0, width, height);
  }
  wlr_region_expand(damage, damage, padding);
  pixman_region32_intersect_rect(damage, damage, 0, 0, width, height);
}

// Backdrop blur inside a captured group must see the scene beneath the group,
// plus already rendered siblings in every enclosing capture, not transparent
// scratch storage. Build that view without applying the pending parent effects.
static struct fx_framebuffer* animation_backdrop(
    struct fx_render_pass* pass, const struct fx_render_blur_pass_options* fx_options, int padding,
    bool* out_leased
) {
  *out_leased = false;
  if (pass->animation_depth == 0) {
    return pass->buffer;
  }
  if (pass->animation_depth == 1
      && pass->group_depth == 0
      && pass->isolation_depth == 0
      && !pass->animation_has_draws[0]
      && pass->animation_boxes[0].x == 0
      && pass->animation_boxes[0].y == 0
      && pass->animation_boxes[0].width == fb_width(pass->animation_parents[0])
      && pass->animation_boxes[0].height == fb_height(pass->animation_parents[0])) {
    return pass->animation_parents[0];
  }
  struct fx_framebuffer* saved = pass->buffer;
  struct fx_framebuffer* target =
      acquire_scratch_buffer(pass, true, fb_width(pass->buffer), fb_height(pass->buffer));
  if (target == NULL) {
    return saved;
  }
  *out_leased = true;
  pixman_region32_t backdrop_clip;
  init_blur_damage_region(
      &backdrop_clip, fx_options->tex_options.base.clip, &fx_options->tex_options.base.dst_box, padding,
      fb_width(target), fb_height(target)
  );
  const bool prev_suppress_capture = pass->suppress_capture_draws;
  pass->suppress_capture_draws = true;
  pass->buffer = target;
  for (unsigned i = pass->isolation_depth; i <= pass->animation_depth; i++) {
    if (i > pass->isolation_depth && !pass->animation_has_draws[i - 1]) {
      continue;
    }
    struct fx_framebuffer* layer = i == pass->animation_depth ? saved : pass->animation_parents[i];
    struct wlr_box layer_box = {.width = fb_width(layer), .height = fb_height(layer)};
    for (unsigned j = i; j < pass->animation_depth; j++) {
      layer_box.x -= pass->animation_boxes[j].x;
      layer_box.y -= pass->animation_boxes[j].y;
    }
    const bool first = i == pass->isolation_depth;
    const bool covers_target = first
        && layer_box.x <= 0
        && layer_box.y <= 0
        && layer_box.x + layer_box.width >= fb_width(target)
        && layer_box.y + layer_box.height >= fb_height(target);
    if (first && !covers_target) {
      const struct fx_render_rect_options clear_options = {
          .base = {
              .box = {.width = fb_width(target), .height = fb_height(target)},
              .color = {0, 0, 0, 0},
              .clip = &backdrop_clip,
              .blend_mode = WLR_RENDER_BLEND_MODE_NONE,
          },
      };
      fx_render_pass_add_rect(pass, &clear_options);
    }
    struct wlr_texture* texture = fx_texture_from_framebuffer(target->renderer, layer, layer->buffer);
    if (texture == NULL) {
      pass->animation_failed = true;
      continue;
    }
    struct wlr_render_texture_options options = {
        .texture = texture,
        .dst_box = layer_box,
        .clip = &backdrop_clip,
        .transfer_function =
            pass->has_color_transform ? WLR_COLOR_TRANSFER_FUNCTION_EXT_LINEAR : WLR_COLOR_TRANSFER_FUNCTION_SRGB,
        .blend_mode = covers_target ? WLR_RENDER_BLEND_MODE_NONE : WLR_RENDER_BLEND_MODE_PREMULTIPLIED,
    };
    struct fx_render_texture_options fx_options_copy = fx_render_texture_options_default(&options);
    fx_render_pass_add_texture(pass, &fx_options_copy);
    wlr_texture_destroy(texture);
  }
  pixman_region32_fini(&backdrop_clip);
  pass->buffer = saved;
  pass->suppress_capture_draws = prev_suppress_capture;
  return target;
}

void fx_render_pass_add_rect(struct fx_render_pass* pass, const struct fx_render_rect_options* fx_options) {
  const struct wlr_render_rect_options* options = &fx_options->base;
  struct fx_renderer* renderer = pass->buffer->renderer;

  const struct wlr_render_color converted_color = pass_color(pass, &options->color);
  const struct wlr_render_color* color = &converted_color;
  struct wlr_box box;
  pass_rect_options_get_box(options, pass->buffer, &box);

  const bool should_clip = clipped_fregion_is_valid(&fx_options->clipped_region);

  enum wlr_render_blend_mode blend_mode =
      (color->a == 1.0 && !should_clip) ? WLR_RENDER_BLEND_MODE_NONE : options->blend_mode;
  const bool use_fast_clear = blend_mode == WLR_RENDER_BLEND_MODE_NONE
      && options->clip == NULL
      && box.x == 0
      && box.y == 0
      && box.width == fb_width(pass->buffer)
      && box.height == fb_height(pass->buffer);

  TRACY_ZONE_START;
  if (use_fast_clear) {
    render_pass_mark_updated(pass, &box, NULL);
    vk_clear_image((VkCommandBuffer)pass->vk_cmd, &pass->buffer->image, color->r, color->g, color->b, color->a);
  } else {
    const struct wlr_box* clipped_region_box = &fx_options->clipped_region.area;
    const struct fx_corner_fradii* clipped_region_corners = &fx_options->clipped_region.corners;

    pixman_region32_t clip_region;
    if (options->clip) {
      pixman_region32_init(&clip_region);
      pixman_region32_copy(&clip_region, options->clip);
    } else {
      pixman_region32_init_rect(&clip_region, box.x, box.y, box.width, box.height);
    }

    apply_clip_region(&clip_region, clipped_region_box, clipped_region_corners, fx_options->clipped_region.inside);
    render_pass_mark_updated(pass, &box, &clip_region);

    struct vk_vert_ubo vert = {0};
    make_proj_mat4(vert.proj, pass->projection_matrix, &box);

    struct vk_quad_frag_ubo frag = {
        .color = {color->r, color->g, color->b, color->a},
    };
    if (should_clip) {
      frag.clip_size[0] = (float)clipped_region_box->width;
      frag.clip_size[1] = (float)clipped_region_box->height;
      frag.clip_inside = fx_options->clipped_region.inside ? 1 : 0;
      frag.clip_position[0] = (float)clipped_region_box->x;
      frag.clip_position[1] = (float)clipped_region_box->y;
      frag.clip_radius_top_left = clipped_region_corners->top_left;
      frag.clip_radius_top_right = clipped_region_corners->top_right;
      frag.clip_radius_bottom_left = clipped_region_corners->bottom_left;
      frag.clip_radius_bottom_right = clipped_region_corners->bottom_right;
      frag.umbriel_corner_shape = (int32_t)renderer->corner_shape;
    }

    vk_draw_quad(
        pass, &pass->buffer->image, should_clip ? FX_VK_SHADER_QUAD_CLIP : FX_VK_SHADER_QUAD,
        vk_blend_from_wlr(blend_mode), &vert, &frag, sizeof(frag), NULL, &box, &clip_region
    );

    pixman_region32_fini(&clip_region);
  }
  TRACY_ZONE_END;
}

void fx_render_pass_add_rect_grad(
    struct fx_render_pass* pass, const struct fx_render_rect_grad_options* fx_options
) {
  const struct wlr_render_rect_options* options = &fx_options->base;

  struct wlr_box box;
  pass_rect_options_get_box(options, pass->buffer, &box);
  float* gradient_colors = pass_gradient_colors(pass, &fx_options->gradient);
  if (gradient_colors == NULL) {
    return;
  }
  render_pass_mark_updated(pass, &box, options->clip);

  TRACY_ZONE_START;
  struct vk_vert_ubo vert = {0};
  make_proj_mat4(vert.proj, pass->projection_matrix, &box);

  struct vk_quad_grad_frag_ubo frag = {0};
  int count = fx_options->gradient.count;
  if (count > VK_GRADIENT_MAX_COLORS) {
    count = VK_GRADIENT_MAX_COLORS;
  }
  if (count > 0) {
    memcpy(frag.colors, gradient_colors, (size_t)count * 4 * sizeof(float));
  }
  frag.count = count;
  frag.size[0] = (float)fx_options->gradient.range.width;
  frag.size[1] = (float)fx_options->gradient.range.height;
  frag.degree = fx_options->gradient.degree;
  frag.linear = fx_options->gradient.linear;
  frag.blend = fx_options->gradient.blend;
  frag.grad_box[0] = (float)fx_options->gradient.range.x;
  frag.grad_box[1] = (float)fx_options->gradient.range.y;
  frag.origin[0] = fx_options->gradient.origin[0];
  frag.origin[1] = fx_options->gradient.origin[1];

  vk_draw_quad(
      pass, &pass->buffer->image, FX_VK_SHADER_QUAD_GRAD, vk_blend_from_wlr(options->blend_mode), &vert, &frag,
      sizeof(frag), NULL, &box, options->clip
  );
  if (gradient_colors != fx_options->gradient.colors) {
    free(gradient_colors);
  }
  TRACY_ZONE_END;
}

void fx_render_pass_add_rounded_rect(
    struct fx_render_pass* pass, const struct fx_render_rounded_rect_options* fx_options
) {
  const struct wlr_render_rect_options* options = &fx_options->base;
  struct fx_renderer* renderer = pass->buffer->renderer;

  const struct wlr_render_color converted_color = pass_color(pass, &options->color);
  const struct wlr_render_color* color = &converted_color;
  struct wlr_box box;
  pass_rect_options_get_box(options, pass->buffer, &box);

  pixman_region32_t clip_region;
  if (options->clip) {
    pixman_region32_init(&clip_region);
    pixman_region32_copy(&clip_region, options->clip);
  } else {
    pixman_region32_init_rect(&clip_region, box.x, box.y, box.width, box.height);
  }
  const struct wlr_box* clipped_region_box = &fx_options->clipped_region.area;
  const struct fx_corner_fradii* clipped_region_corners = &fx_options->clipped_region.corners;
  apply_clip_region(&clip_region, clipped_region_box, clipped_region_corners, fx_options->clipped_region.inside);
  render_pass_mark_updated(pass, &box, &clip_region);

  TRACY_ZONE_START;
  struct vk_vert_ubo vert = {0};
  make_proj_mat4(vert.proj, pass->projection_matrix, &box);

  struct vk_quad_round_frag_ubo frag = {
      .color = {color->r, color->g, color->b, color->a},
      .size = {(float)box.width, (float)box.height},
      .position = {(float)box.x, (float)box.y},
      .radius_top_left = fx_options->corners.top_left,
      .radius_top_right = fx_options->corners.top_right,
      .radius_bottom_left = fx_options->corners.bottom_left,
      .radius_bottom_right = fx_options->corners.bottom_right,
      .clip_size = {(float)clipped_region_box->width, (float)clipped_region_box->height},
      .clip_position = {(float)clipped_region_box->x, (float)clipped_region_box->y},
      .clip_radius_top_left = clipped_region_corners->top_left,
      .clip_radius_top_right = clipped_region_corners->top_right,
      .clip_radius_bottom_left = clipped_region_corners->bottom_left,
      .clip_radius_bottom_right = clipped_region_corners->bottom_right,
      .clip_inside = fx_options->clipped_region.inside ? 1 : 0,
      .umbriel_corner_shape = (int32_t)renderer->corner_shape,
  };

  vk_draw_quad(
      pass, &pass->buffer->image, FX_VK_SHADER_QUAD_ROUND, FX_VK_BLEND_PREMULTIPLIED, &vert, &frag, sizeof(frag), NULL,
      &box, &clip_region
  );
  pixman_region32_fini(&clip_region);
  TRACY_ZONE_END;
}

void fx_render_pass_add_border(struct fx_render_pass* pass, const struct fx_render_border_options* options) {
  struct fx_renderer* renderer = pass->buffer->renderer;
  const struct wlr_render_color inner_color = pass_color(pass, &options->inner_color);
  const struct wlr_render_color outer_color = pass_color(pass, &options->outer_color);

  pixman_region32_t clip_region;
  if (options->clip != NULL) {
    pixman_region32_init(&clip_region);
    pixman_region32_copy(&clip_region, options->clip);
  } else {
    pixman_region32_init_rect(&clip_region, options->box.x, options->box.y, options->box.width, options->box.height);
  }
  const bool has_sampling_hole = !wlr_fbox_empty(&options->sampling_hole);
  const struct wlr_fbox hole = has_sampling_hole ? options->sampling_hole
                                                 : (struct wlr_fbox){
                                                       .x = options->clipped_region.area.x,
                                                       .y = options->clipped_region.area.y,
                                                       .width = options->clipped_region.area.width,
                                                       .height = options->clipped_region.area.height,
                                                   };
  struct wlr_box cpu_clip = options->clipped_region.area;
  if (has_sampling_hole) {
    const int left = (int)ceil(hole.x);
    const int top = (int)ceil(hole.y);
    const int right = (int)floor(hole.x + hole.width);
    const int bottom = (int)floor(hole.y + hole.height);
    cpu_clip = (struct wlr_box){
        .x = left,
        .y = top,
        .width = right > left ? right - left : 0,
        .height = bottom > top ? bottom - top : 0,
    };
  }
  apply_clip_region(&clip_region, &cpu_clip, &options->clipped_region.corners, false);
  render_pass_mark_updated(pass, &options->box, &clip_region);

  TRACY_ZONE_START;
  struct vk_vert_ubo vert = {0};
  make_proj_mat4(vert.proj, pass->projection_matrix, &options->box);

  struct vk_border_frag_ubo frag = {
      .color = {outer_color.r, outer_color.g, outer_color.b, outer_color.a},
      .inner_color = {inner_color.r, inner_color.g, inner_color.b, inner_color.a},
      .clip_size = {(float)hole.width, (float)hole.height},
      .clip_position = {(float)hole.x, (float)hole.y},
      .inner_radius_top_left = options->clipped_region.corners.top_left,
      .inner_radius_top_right = options->clipped_region.corners.top_right,
      .inner_radius_bottom_left = options->clipped_region.corners.bottom_left,
      .inner_radius_bottom_right = options->clipped_region.corners.bottom_right,
      .seam_radius_top_left = options->seam_corners.top_left,
      .seam_radius_top_right = options->seam_corners.top_right,
      .seam_radius_bottom_left = options->seam_corners.bottom_left,
      .seam_radius_bottom_right = options->seam_corners.bottom_right,
      .outer_radius_top_left = options->outer_corners.top_left,
      .outer_radius_top_right = options->outer_corners.top_right,
      .outer_radius_bottom_left = options->outer_corners.bottom_left,
      .outer_radius_bottom_right = options->outer_corners.bottom_right,
      .inner_width = options->inner_width,
      .outer_width = options->outer_width,
      .umbriel_corner_shape = (int32_t)renderer->corner_shape,
  };

  vk_draw_quad(
      pass, &pass->buffer->image, FX_VK_SHADER_BORDER, FX_VK_BLEND_PREMULTIPLIED, &vert, &frag, sizeof(frag), NULL,
      &options->box, &clip_region
  );
  pixman_region32_fini(&clip_region);
  TRACY_ZONE_END;
}

void fx_render_pass_add_rounded_rect_grad(
    struct fx_render_pass* pass, const struct fx_render_rounded_rect_grad_options* fx_options
) {
  const struct wlr_render_rect_options* options = &fx_options->base;
  struct fx_renderer* renderer = pass->buffer->renderer;

  struct wlr_box box;
  pass_rect_options_get_box(options, pass->buffer, &box);
  float* gradient_colors = pass_gradient_colors(pass, &fx_options->gradient);
  if (gradient_colors == NULL) {
    return;
  }
  render_pass_mark_updated(pass, &box, options->clip);

  TRACY_ZONE_START;
  struct vk_vert_ubo vert = {0};
  make_proj_mat4(vert.proj, pass->projection_matrix, &box);

  const struct wlr_render_color converted_color = pass_color(pass, &options->color);
  struct vk_quad_grad_round_frag_ubo frag = {
      .color = {converted_color.r, converted_color.g, converted_color.b, converted_color.a},
  };
  int count = fx_options->gradient.count;
  if (count > VK_GRADIENT_MAX_COLORS) {
    count = VK_GRADIENT_MAX_COLORS;
  }
  if (count > 0) {
    memcpy(frag.colors, gradient_colors, (size_t)count * 4 * sizeof(float));
  }
  frag.size[0] = (float)box.width;
  frag.size[1] = (float)box.height;
  frag.position[0] = (float)box.x;
  frag.position[1] = (float)box.y;
  frag.radius_top_left = fx_options->corners.top_left;
  frag.radius_top_right = fx_options->corners.top_right;
  frag.radius_bottom_left = fx_options->corners.bottom_left;
  frag.radius_bottom_right = fx_options->corners.bottom_right;
  frag.grad_size[0] = (float)fx_options->gradient.range.width;
  frag.grad_size[1] = (float)fx_options->gradient.range.height;
  frag.grad_box[0] = (float)fx_options->gradient.range.x;
  frag.grad_box[1] = (float)fx_options->gradient.range.y;
  frag.origin[0] = fx_options->gradient.origin[0];
  frag.origin[1] = fx_options->gradient.origin[1];
  frag.degree = fx_options->gradient.degree;
  frag.linear = fx_options->gradient.linear;
  frag.blend = fx_options->gradient.blend;
  frag.count = count;
  frag.umbriel_corner_shape = (int32_t)renderer->corner_shape;

  vk_draw_quad(
      pass, &pass->buffer->image, FX_VK_SHADER_QUAD_GRAD_ROUND, FX_VK_BLEND_PREMULTIPLIED, &vert, &frag, sizeof(frag),
      NULL, &box, options->clip
  );
  if (gradient_colors != fx_options->gradient.colors) {
    free(gradient_colors);
  }
  TRACY_ZONE_END;
}

void fx_render_pass_add_box_shadow(
    struct fx_render_pass* pass, const struct fx_render_box_shadow_options* options
) {
  struct fx_renderer* renderer = pass->buffer->renderer;

  struct wlr_box box = options->box;
  assert(box.width > 0 && box.height > 0);

  pixman_region32_t clip_region;
  if (options->clip) {
    pixman_region32_init(&clip_region);
    pixman_region32_copy(&clip_region, options->clip);
  } else {
    pixman_region32_init_rect(&clip_region, box.x, box.y, box.width, box.height);
  }
  const struct wlr_box clipped_region_box = options->clipped_region.area;
  struct fx_corner_fradii clipped_region_corners = options->clipped_region.corners;
  const float outset = options->clip_outset;
  const struct wlr_fbox shader_clip = {
      .x = clipped_region_box.x - outset,
      .y = clipped_region_box.y - outset,
      .width = clipped_region_box.width + 2 * outset,
      .height = clipped_region_box.height + 2 * outset,
  };
  struct wlr_box cpu_clip = {
      .x = ceilf(shader_clip.x + 0.5F),
      .y = ceilf(shader_clip.y + 0.5F),
  };
  cpu_clip.width = floorf(shader_clip.x + shader_clip.width - 0.5F) - cpu_clip.x;
  cpu_clip.height = floorf(shader_clip.y + shader_clip.height - 0.5F) - cpu_clip.y;
  if (options->clipped_region.inside) {
    cpu_clip = clipped_region_box;
  }
  if (!wlr_box_empty(&clipped_region_box)) {
    apply_clip_region(&clip_region, &cpu_clip, &clipped_region_corners, options->clipped_region.inside);
  }
  render_pass_mark_updated(pass, &box, &clip_region);

  TRACY_ZONE_START;
  const struct wlr_render_color converted_color = pass_color(pass, &options->color);
  const struct wlr_render_color* color = &converted_color;
  const bool has_cutout = !wlr_box_empty(&clipped_region_box);

  struct vk_vert_ubo vert = {0};
  make_proj_mat4(vert.proj, pass->projection_matrix, &box);

  struct vk_box_shadow_frag_ubo frag = {
      .color = {color->r, color->g, color->b, color->a},
      .position = {
          has_cutout ? (float)(shader_clip.x + options->offset_x) : box.x + options->blur_sigma,
          has_cutout ? (float)(shader_clip.y + options->offset_y) : box.y + options->blur_sigma,
      },
      .size = {
          has_cutout ? (float)shader_clip.width : box.width - 2 * options->blur_sigma,
          has_cutout ? (float)shader_clip.height : box.height - 2 * options->blur_sigma,
      },
      .clip_position = {(float)shader_clip.x, (float)shader_clip.y},
      .clip_size = {(float)shader_clip.width, (float)shader_clip.height},
      .clip_radius_top_left = clipped_region_corners.top_left,
      .clip_radius_top_right = clipped_region_corners.top_right,
      .clip_radius_bottom_left = clipped_region_corners.bottom_left,
      .clip_radius_bottom_right = clipped_region_corners.bottom_right,
      .blur_sigma = options->blur_sigma,
      .corner_radius = (float)options->corner_radius,
      .clip_inside = options->clipped_region.inside ? 1 : 0,
      .umbriel_corner_shape = (int32_t)renderer->corner_shape,
  };

  vk_draw_quad(
      pass, &pass->buffer->image, FX_VK_SHADER_BOX_SHADOW, FX_VK_BLEND_PREMULTIPLIED, &vert, &frag, sizeof(frag), NULL,
      &box, &clip_region
  );
  pixman_region32_fini(&clip_region);
  TRACY_ZONE_END;
}

struct temp_viewport {
  bool active;
  int saved_w;
  int saved_h;
  int prev_viewport_w;
  int prev_viewport_h;
  float saved_projection[9];
};

static struct temp_viewport temp_viewport_begin(struct fx_render_pass* pass, int width, int height) {
  struct fx_vk_pass_state* state = (struct fx_vk_pass_state*)pass->vk_desc_set;
  struct temp_viewport vp = {
      .saved_w = (state != NULL && state->viewport_w > 0) ? state->viewport_w : fb_width(pass->buffer),
      .saved_h = (state != NULL && state->viewport_h > 0) ? state->viewport_h : fb_height(pass->buffer),
      .prev_viewport_w = state != NULL ? state->viewport_w : 0,
      .prev_viewport_h = state != NULL ? state->viewport_h : 0,
  };
  if (width != vp.saved_w || height != vp.saved_h) {
    vp.active = true;
    memcpy(vp.saved_projection, pass->projection_matrix, sizeof(vp.saved_projection));
    matrix_projection(pass->projection_matrix, width, height, WL_OUTPUT_TRANSFORM_FLIPPED_180);
    if (state != NULL) {
      state->viewport_w = width;
      state->viewport_h = height;
    }
  }
  return vp;
}

static void temp_viewport_end(struct fx_render_pass* pass, const struct temp_viewport* vp) {
  if (!vp->active) {
    return;
  }
  memcpy(pass->projection_matrix, vp->saved_projection, sizeof(vp->saved_projection));
  struct fx_vk_pass_state* state = (struct fx_vk_pass_state*)pass->vk_desc_set;
  if (state != NULL) {
    state->viewport_w = vp->prev_viewport_w;
    state->viewport_h = vp->prev_viewport_h;
  }
}

// Renders one blur pass for the damaged clip into dst_buffer and advances
// fx_options->current_buffer. full_bounds is the unscaled source size divided
// by sample_divisor / dst_divisor.
static void render_blur_segments(
    struct fx_render_pass* pass, struct fx_render_blur_pass_options* fx_options, enum fx_vk_shader_id shader_id,
    bool with_effects, int sample_divisor, int dst_divisor, const struct wlr_box* full_bounds,
    struct fx_framebuffer* dst_buffer
) {
  struct fx_render_texture_options* tex_options = &fx_options->tex_options;
  struct wlr_render_texture_options* options = &tex_options->base;
  struct blur_data* blur_data = fx_options->blur_data;

  TRACY_ZONE_START;

  const int dst_w = blur_level_dim(full_bounds->width, dst_divisor);
  const int dst_h = blur_level_dim(full_bounds->height, dst_divisor);
  const struct temp_viewport vp = temp_viewport_begin(pass, dst_w, dst_h);

  struct fx_framebuffer* src_fb = fx_options->current_buffer;
  const int src_w = fb_width(src_fb);
  const int src_h = fb_height(src_fb);

  const struct wlr_box dst_box = {.width = dst_w, .height = dst_h};
  const struct wlr_fbox src_fbox = {
      .width = (double)dst_w / src_w,
      .height = (double)dst_h / src_h,
  };

  struct vk_vert_ubo vert = {0};
  make_proj_mat4(vert.proj, pass->projection_matrix, &dst_box);
  make_tex_mat4(vert.tex_proj, options->transform, &src_fbox);

  const int sample_width = blur_level_dim(full_bounds->width, sample_divisor);
  const int sample_height = blur_level_dim(full_bounds->height, sample_divisor);
  const float sb[4] = {
      0.5F / src_w,
      0.5F / src_h,
      (sample_width - 0.5F) / src_w,
      (sample_height - 0.5F) / src_h,
  };

  struct fx_vk_sampler_binding samplers[FX_VK_MAX_SAMPLERS] = {
      [0] = {.image = &src_fb->image, .nearest = false},
  };

  if (shader_id == FX_VK_SHADER_BLUR1) {
    struct vk_blur1_frag_ubo frag = {
        .sample_bounds = {sb[0], sb[1], sb[2], sb[3]},
        .halfpixel = {0.5F / (src_w / 2.0F), 0.5F / (src_h / 2.0F)},
        .radius = blur_data->radius,
    };
    vk_draw_quad(
        pass, &dst_buffer->image, FX_VK_SHADER_BLUR1, FX_VK_BLEND_NONE, &vert, &frag, sizeof(frag), samplers, &dst_box,
        options->clip
    );
  } else {
    bool use_eff = with_effects && blur_data_should_parameters_blur_effects(blur_data);
    enum fx_vk_shader_id id = use_eff ? FX_VK_SHADER_BLUR2_EFFECTS : FX_VK_SHADER_BLUR2;
    struct vk_blur2_frag_ubo frag = {
        .sample_bounds = {sb[0], sb[1], sb[2], sb[3]},
        .halfpixel = {0.5F / (src_w * 2.0F), 0.5F / (src_h * 2.0F)},
        .radius = blur_data->radius,
        .brightness = blur_data->brightness,
        .contrast = blur_data->contrast,
        .saturation = blur_data->saturation,
        .noise = blur_data->noise,
        .linear = (int32_t)linear_sdr_tf(pass),
        .alpha = 1.0F,
    };
    vk_draw_quad(
        pass, &dst_buffer->image, id, FX_VK_BLEND_NONE, &vert, &frag, sizeof(frag), samplers, &dst_box, options->clip
    );
  }

  temp_viewport_end(pass, &vp);
  TRACY_ZONE_END;

  fx_options->current_buffer = dst_buffer;
}

// Blurs the fx_options current_buffer content and returns a leased scratch
// framebuffer (caller must release via fx_scratch_release), or NULL when the
// blur parameters reach 0. When skip_final_upsample is true, the returned
// framebuffer holds the half-resolution level and the caller performs the final
// upsample; final_upsample (when non-NULL) receives strength-adjusted parameters.
static struct fx_framebuffer* get_main_buffer_blur(
    struct fx_render_pass* pass, struct fx_render_blur_pass_options* fx_options, bool skip_final_upsample,
    struct blur_data* final_upsample
) {
  if (pass->fx_offscreen_buffers == NULL) {
    wlr_log(WLR_ERROR, "FX Pass offscreen buffers not initialized. Skipping getting blur...");
    return NULL;
  }

  struct fx_render_blur_pass_options local_options = *fx_options;
  fx_options = &local_options;

  struct wlr_box buffer_bounds = {
      0, 0, fb_width(fx_options->current_buffer), fb_height(fx_options->current_buffer)
  };

  // We don't want to affect the reference blur_data
  struct blur_data blur_data = blur_data_apply_strength(fx_options->blur_data, fx_options->blur_strength);
  if (fx_options->blur_strength <= 0 || !is_scene_blur_enabled(&blur_data)) {
    return NULL;
  }
  fx_options->blur_data = &blur_data;

  struct fx_offscreen_buffers* fbos = pass->fx_offscreen_buffers;
  const int half_w = blur_level_dim(buffer_bounds.width, 2);
  const int half_h = blur_level_dim(buffer_bounds.height, 2);
  const bool need_swapped = blur_data.num_passes > 1;
  const int swap_w = blur_level_dim(buffer_bounds.width, 4);
  const int swap_h = blur_level_dim(buffer_bounds.height, 4);
  struct fx_framebuffer* half_buf = acquire_scratch_buffer(pass, true, half_w, half_h);
  struct fx_framebuffer* swap_buf = need_swapped ? acquire_scratch_buffer(pass, true, swap_w, swap_h) : NULL;
  struct fx_framebuffer* full_buf =
      !skip_final_upsample ? acquire_scratch_buffer(pass, true, buffer_bounds.width, buffer_bounds.height) : NULL;
  if (half_buf == NULL || (need_swapped && swap_buf == NULL) || (!skip_final_upsample && full_buf == NULL)) {
    fx_scratch_release(fbos, half_buf);
    fx_scratch_release(fbos, swap_buf);
    fx_scratch_release(fbos, full_buf);
    return NULL;
  }

  // The clip and current buffer are already in physical render-target
  // coordinates. The incoming transform belongs to the optional surface mask
  // and must not rotate either the full-framebuffer samples or their damage.
  fx_options->tex_options.base.transform = WL_OUTPUT_TRANSFORM_NORMAL;

  pixman_region32_t damage;
  init_blur_damage_region(
      &damage, fx_options->tex_options.base.clip, NULL, blur_data_calc_size(&blur_data), buffer_bounds.width,
      buffer_bounds.height
  );

  // damage region will be scaled, make a temp
  pixman_region32_t scaled_damage;
  pixman_region32_init(&scaled_damage);

  fx_options->tex_options.base.src_box = (struct wlr_fbox){
      0,
      0,
      buffer_bounds.width,
      buffer_bounds.height,
  };
  fx_options->tex_options.base.dst_box = buffer_bounds;
  // Clip the blur to the damage
  fx_options->tex_options.base.clip = &scaled_damage;
  // Artifacts with NEAREST filter
  fx_options->tex_options.base.filter_mode = WLR_SCALE_FILTER_BILINEAR;

  TRACY_ZONE_START;
  TRACY_ZONE_TEXT_f(
      "dst_box (WxH, X, Y): %dx%d, %d, %d", fx_options->tex_options.base.dst_box.width,
      fx_options->tex_options.base.dst_box.height, fx_options->tex_options.base.dst_box.x,
      fx_options->tex_options.base.dst_box.y
  );
  TRACY_ZONE_TEXT_f(
      "clip_box (WxH, X, Y): %dx%d, %d, %d", fx_options->tex_options.clip_box->width,
      fx_options->tex_options.clip_box->height, fx_options->tex_options.clip_box->x, fx_options->tex_options.clip_box->y
  );
  TRACY_ZONE_TEXT_f(
      "Corners (TL, TR, BL, BR): %f, %f, %f, %f", fx_options->corners.top_left, fx_options->corners.top_right,
      fx_options->corners.bottom_left, fx_options->corners.bottom_right
  );
  TRACY_ZONE_TEXT_f(
      "src_box (WxH, X, Y): %lfx%lf, %lf, %lf", fx_options->tex_options.base.src_box.width,
      fx_options->tex_options.base.src_box.height, fx_options->tex_options.base.src_box.x,
      fx_options->tex_options.base.src_box.y
  );
  TRACY_ZONE_TEXT_f("Ignore Alpha: %f", fx_options->ignore_alpha);
  TRACY_ZONE_TEXT_f("Discard Transparent: %f", fx_options->tex_options.discard_transparent);
  TRACY_ZONE_TEXT_f("Use Optimized Blur: %d", fx_options->use_optimized_blur);
  TRACY_ZONE_TEXT_f("Blur Options:");
  TRACY_ZONE_TEXT_f("\tNum Blur Passes: %d", fx_options->blur_data->num_passes);
  TRACY_ZONE_TEXT_f("\tBlur Radius: %f", fx_options->blur_data->radius);
  TRACY_ZONE_TEXT_f("\tBrightness: %f", fx_options->blur_data->brightness);
  TRACY_ZONE_TEXT_f("\tContrast: %f", fx_options->blur_data->contrast);
  TRACY_ZONE_TEXT_f("\tNoise: %f", fx_options->blur_data->noise);
  TRACY_ZONE_TEXT_f("\tSaturation: %f", fx_options->blur_data->saturation);
  // Downscale
  for (int i = 0; i < blur_data.num_passes; ++i) {
    wlr_region_scale(&scaled_damage, &damage, 1.0F / (1 << (i + 1)));
    struct fx_framebuffer* dst = fx_options->current_buffer == half_buf ? swap_buf : half_buf;
    render_blur_segments(pass, fx_options, FX_VK_SHADER_BLUR1, false, 1 << i, 1 << (i + 1), &buffer_bounds, dst);
  }

  // Upscale
  const int last_upsample = skip_final_upsample ? 1 : 0;
  for (int i = blur_data.num_passes - 1; i >= last_upsample; --i) {
    wlr_region_scale(&scaled_damage, &damage, 1.0F / (1 << i));
    struct fx_framebuffer* dst = i == 0 ? full_buf : (fx_options->current_buffer == half_buf ? swap_buf : half_buf);
    render_blur_segments(
        pass, fx_options, FX_VK_SHADER_BLUR2, i == 0, 1 << (i + 1), 1 << i, &buffer_bounds, dst
    );
  }
  if (final_upsample != NULL) {
    *final_upsample = blur_data;
  }

  pixman_region32_fini(&scaled_damage);

  pixman_region32_fini(&damage);

  TRACY_ZONE_END;

  struct fx_framebuffer* result = fx_options->current_buffer;
  if (half_buf != result) {
    fx_scratch_release(fbos, half_buf);
  }
  if (swap_buf != result) {
    fx_scratch_release(fbos, swap_buf);
  }
  if (full_buf != result) {
    fx_scratch_release(fbos, full_buf);
  }
  return result;
}

static bool offscreen_buffer_matches(
    const struct fx_render_pass* pass, const struct fx_framebuffer* buffer, int width, int height
) {
  return buffer != NULL
      && fb_width(buffer) == width
      && fb_height(buffer) == height
      && buffer->drm_format == offscreen_buffer_format(pass, false);
}

static void output_target_size(const struct fx_render_pass* pass, int* out_w, int* out_h) {
  const struct fx_framebuffer* target = pass->output_buffer != NULL ? pass->output_buffer : pass->buffer;
  *out_w = fb_width(target);
  *out_h = fb_height(target);
}

static bool optimized_blur_target_offset(const struct fx_render_pass* pass, int* out_x, int* out_y) {
  if (pass->group_depth != 0 || pass->isolation_depth != 0) {
    return false;
  }
  int ox = 0;
  int oy = 0;
  for (unsigned i = 0; i < pass->animation_depth; i++) {
    ox += pass->animation_boxes[i].x;
    oy += pass->animation_boxes[i].y;
  }
  int out_w, out_h;
  output_target_size(pass, &out_w, &out_h);
  if (pass->animation_depth == 0 && (fb_width(pass->buffer) != out_w || fb_height(pass->buffer) != out_h)) {
    return false;
  }
  *out_x = ox;
  *out_y = oy;
  return true;
}

static bool optimized_blur_target_aligned(const struct fx_render_pass* pass) {
  int ox, oy;
  if (!optimized_blur_target_offset(pass, &ox, &oy) || ox != 0 || oy != 0) {
    return false;
  }
  int out_w, out_h;
  output_target_size(pass, &out_w, &out_h);
  return fb_width(pass->buffer) == out_w && fb_height(pass->buffer) == out_h;
}

static bool optimized_buffers_fit(const struct fx_render_pass* pass, const struct fx_offscreen_buffers* fbos) {
  int width, height;
  output_target_size(pass, &width, &height);
  return offscreen_buffer_matches(
             pass, fbos->optimized_blur_buffer, blur_level_dim(width, 2), blur_level_dim(height, 2)
         )
      && fbos->optimized_blur_source_width == width
      && fbos->optimized_blur_source_height == height;
}

// True when fx_render_pass_add_texture would draw the full-resolution blur
// level with nothing beyond the alpha, corners, clipped region and blending
// that render_blur_composite reproduces.
static bool
blur_composite_is_copy(const struct fx_render_pass* pass, const struct fx_render_texture_options* options) {
  const struct wlr_render_texture_options* base = &options->base;
  struct wlr_color_primaries srgb;
  wlr_color_primaries_from_named(&srgb, WLR_COLOR_NAMED_PRIMARIES_SRGB);
  return !pass->buffer->renderer->split_blur_composite_for_test
      && options->discard_transparent <= 0.0F
      && wlr_fbox_empty(&options->sample_box)
      && base->wait_timeline == NULL
      && (pass->has_color_transform
          || base->transfer_function == 0
          || base->transfer_function == WLR_COLOR_TRANSFER_FUNCTION_SRGB)
      && (base->primaries == NULL || color_primaries_equal(base->primaries, &srgb))
      && (base->luminance_multiplier == NULL || *base->luminance_multiplier == 1.0F);
}

static void shell_color_fill(const struct fx_render_pass* pass, float out[4], const float color[4]) {
  out[3] = color[3];
  for (int i = 0; i < 3; ++i) {
    out[i] = (pass->has_color_transform ? sdr_to_linear(pass, color[i]) : color[i]) * color[3];
  }
}

static void render_shell(
    struct fx_render_pass* pass, const struct fx_render_blur_pass_options* options, enum fx_vk_shader_id shader_id,
    enum fx_vk_blend_mode blend, const struct vk_vert_ubo* vert, struct vk_blur2_frag_ubo* frag,
    struct fx_vk_image* blur_img, const struct wlr_box* dst, const pixman_region32_t* clip
) {
  const struct fx_shell_material* m = options->shell;
  const struct wlr_box box = options->tex_options.base.dst_box;
  const int edge = m->tile_count ? 0 : m->edge;
  const bool vertical = edge >= 2;
  const bool reverse = edge == 1 || edge == 3;
  const bool swap = vertical != (bool)(options->shell_transform & WL_OUTPUT_TRANSFORM_90);
  const int width = swap ? box.height : box.width;
  const int height = swap ? box.width : box.height;

  struct wlr_box basis[] = {{0}, {.x = 1}, {.y = 1}};
  float local[9] = {0};
  for (int i = 0; i < 3; i++) {
    struct wlr_box* b = &basis[i];
    wlr_box_transform(b, b, options->shell_transform, box.width, box.height);
    const float x = vertical ? b->y : b->x;
    const float y = vertical ? b->x : b->y;
    int col = i == 0 ? 6 : 3 * (i - 1);
    local[col] = x - local[6];
    local[col + 1] = (reverse ? height - y : y) - local[7];
  }
  local[6] -= box.x * local[0] + box.y * local[3];
  local[7] -= box.x * local[1] + box.y * local[4];
  local[8] = 1;
  mat3_colmajor_to_mat4(frag->local, local);
  const float shadow[4] = {m->shadow_color[0], m->shadow_color[1], m->shadow_color[2], m->shadow_alpha};
  shell_color_fill(pass, frag->shadow_color, shadow);
  shell_color_fill(pass, frag->tint, m->tint);
  shell_color_fill(pass, frag->outline, m->border);

  if (m->tile_count) {
    const enum wl_output_transform inverse = wlr_output_transform_invert(options->shell_transform);
    for (size_t i = 0; i < m->tile_count; i++) {
      const struct fx_shell_tile* tile = &m->tiles[i];
      const struct wlr_box* b = &tile->box;
      struct wlr_box bounds;
      wlr_box_transform(&bounds, b, inverse, width, height);
      pixman_region32_t region;
      pixman_region32_init_rect(&region, bounds.x + box.x, bounds.y + box.y, bounds.width, bounds.height);
      if (clip && !pixman_region32_intersect(&region, &region, clip)) {
        pixman_region32_fini(&region);
        pass->animation_failed = true;
        pass->require_animation_success = true;
        break;
      }
      if (!pixman_region32_empty(&region)) {
        struct fx_texture* texture = fx_get_texture(tile->texture);
        frag->mask_box[0] = (float)b->x;
        frag->mask_box[1] = (float)b->y;
        frag->mask_box[2] = (float)b->width;
        frag->mask_box[3] = (float)b->height;
        struct fx_vk_sampler_binding samplers[FX_VK_MAX_SAMPLERS] = {
            [0] = {.image = blur_img, .nearest = false},
            [1] = {.image = fx_texture_vk_image(texture), .nearest = true},
        };
        vk_draw_quad(pass, &pass->buffer->image, shader_id, blend, vert, frag, sizeof(*frag), samplers, dst, &region);
      }
      pixman_region32_fini(&region);
    }
    return;
  }

  frag->mask_box[0] = frag->mask_box[1] = frag->mask_box[2] = frag->mask_box[3] = 0.0F;
  frag->extent[0] = (float)width;
  frag->extent[1] = (float)height;
  const float s = options->shell_scale;
  const float x = (vertical ? m->y : m->x) * s;
  const float y = (vertical ? m->x : m->y) * s;
  const bool right = m->x + m->width == options->shell_width;
  const bool bottom = m->y + m->height == options->shell_height;
  const float w = (vertical ? bottom : right) ? width - x : (vertical ? m->height : m->width) * s;
  const float h = (vertical ? right : bottom) ? height - y : (vertical ? m->width : m->height) * s;
  const float top = reverse ? height - y - h : y;
  frag->bar[0] = x;
  frag->bar[1] = top;
  frag->bar[2] = x + w;
  frag->bar[3] = top + h;
  frag->card[0] = m->panel_start * s;
  frag->card[1] = m->panel_end * s;
  frag->card[2] = m->depth * s;
  frag->card[3] = m->panel_radius * s;
  static const int order[4][4] = {{0, 1, 2, 3}, {3, 2, 1, 0}, {0, 3, 2, 1}, {1, 2, 3, 0}};
  const int* corners = order[(vertical ? 2 : 0) + reverse];
  const float limit = 0.5f * fminf(w, h);
  for (int i = 0; i < 4; ++i) {
    const float r = (m->detached ? m->radius : m->corners[corners[i]]) * s;
    frag->radii[i] = fmaxf(-limit, fminf(limit, r));
  }
  frag->style[0] = m->frame * s;
  frag->style[1] = m->border_width * s;
  frag->style[2] = m->detached ? top + m->reveal * s : (float)height;
  frag->shadow[0] = (vertical ? m->shadow_y : m->shadow_x) * s;
  frag->shadow[1] = (vertical ? m->shadow_x : m->shadow_y) * (reverse ? -s : s);
  frag->shadow[2] = m->shadow_softness * s;
  frag->shadow[3] = (float)m->detached;
  frag->umbriel_corner_shape = 1;

  struct fx_vk_sampler_binding samplers[FX_VK_MAX_SAMPLERS] = {
      [0] = {.image = blur_img, .nearest = false},
  };
  vk_draw_quad(pass, &pass->buffer->image, shader_id, blend, vert, frag, sizeof(*frag), samplers, dst, clip);
}

static void render_shell_fill(struct fx_render_pass* pass, const struct fx_render_blur_pass_options* options) {
  const struct wlr_render_texture_options* tex = &options->tex_options.base;
  struct vk_vert_ubo vert = {0};
  make_proj_mat4(vert.proj, pass->projection_matrix, &tex->dst_box);
  struct vk_blur2_frag_ubo frag = {
      .alpha = wlr_render_texture_options_get_alpha(tex),
  };
  render_pass_mark_updated(pass, &tex->dst_box, tex->clip);
  render_shell(
      pass, options, FX_VK_SHADER_SHELL_FILL, vk_blend_from_wlr(tex->blend_mode), &vert, &frag, NULL, &tex->dst_box,
      tex->clip
  );
}

static void render_blur_composite(
    struct fx_render_pass* pass, struct fx_render_blur_pass_options* fx_options, struct fx_framebuffer* level,
    struct fx_texture* texture, struct blur_data* blur_data, int source_width, int source_height, int offset_x,
    int offset_y
) {
  const struct fx_render_texture_options* tex_options = &fx_options->tex_options;
  const struct wlr_render_texture_options* options = &tex_options->base;
  struct fx_renderer* renderer = pass->buffer->renderer;

  const bool effects = fx_options->shell != NULL || blur_data_should_parameters_blur_effects(blur_data);
  const bool corners =
      !fx_corner_fradii_is_empty(&tex_options->corners) || clipped_fregion_is_valid(&fx_options->clipped_region);
  enum fx_vk_shader_id shader_id = fx_options->shell != NULL ? FX_VK_SHADER_SHELL_BLUR
      : effects ? (corners ? FX_VK_SHADER_BLUR2_EFFECTS_COMP_CORNERS : FX_VK_SHADER_BLUR2_EFFECTS_COMP)
                : (corners ? FX_VK_SHADER_BLUR2_COMP_CORNERS : FX_VK_SHADER_BLUR2_COMP);

  const int width = fb_width(pass->buffer);
  const int height = fb_height(pass->buffer);
  const int level_width = fb_width(level);
  const int level_height = fb_height(level);
  const struct wlr_box dst_box = {.width = width, .height = height};
  const struct wlr_box* clip_box = wlr_box_empty(tex_options->clip_box) ? &dst_box : tex_options->clip_box;

  TRACY_ZONE_START;

  pixman_region32_t clip_region;
  if (options->clip) {
    pixman_region32_init(&clip_region);
    pixman_region32_copy(&clip_region, options->clip);
  } else {
    pixman_region32_init_rect(&clip_region, dst_box.x, dst_box.y, dst_box.width, dst_box.height);
  }
  const struct wlr_box clipped_region_box = fx_options->clipped_region.area;
  struct fx_corner_fradii clipped_region_corners = fx_options->clipped_region.corners;
  apply_clip_region(&clip_region, &clipped_region_box, &clipped_region_corners, fx_options->clipped_region.inside);
  render_pass_mark_updated(pass, &dst_box, &clip_region);

  const int sample_width = blur_level_dim(source_width, 2);
  const int sample_height = blur_level_dim(source_height, 2);

  struct vk_blur2_frag_ubo frag = {
      .sample_bounds = {
          0.5F / level_width,
          0.5F / level_height,
          (sample_width - 0.5F) / level_width,
          (sample_height - 0.5F) / level_height,
      },
      .halfpixel = {0.5F / (level_width * 2.0F), 0.5F / (level_height * 2.0F)},
      .radius = blur_data->radius,
      .alpha = wlr_render_texture_options_get_alpha(options),
      .clamp_level = level->drm_format != DRM_FORMAT_ABGR16161616F ? 1 : 0,
  };
  if (effects) {
    frag.noise = blur_data->noise;
    frag.brightness = blur_data->brightness;
    frag.contrast = blur_data->contrast;
    frag.saturation = blur_data->saturation;
    frag.linear = (int32_t)linear_sdr_tf(pass);
  }
  if (fx_options->shell == NULL && corners) {
    frag.size[0] = (float)clip_box->width;
    frag.size[1] = (float)clip_box->height;
    frag.position[0] = (float)clip_box->x;
    frag.position[1] = (float)clip_box->y;
    frag.radius_top_left = tex_options->corners.top_left;
    frag.radius_top_right = tex_options->corners.top_right;
    frag.radius_bottom_left = tex_options->corners.bottom_left;
    frag.radius_bottom_right = tex_options->corners.bottom_right;
    frag.clip_size[0] = (float)clipped_region_box.width;
    frag.clip_size[1] = (float)clipped_region_box.height;
    frag.clip_inside = fx_options->clipped_region.inside ? 1 : 0;
    frag.clip_position[0] = (float)clipped_region_box.x;
    frag.clip_position[1] = (float)clipped_region_box.y;
    frag.clip_radius_top_left = clipped_region_corners.top_left;
    frag.clip_radius_top_right = clipped_region_corners.top_right;
    frag.clip_radius_bottom_left = clipped_region_corners.bottom_left;
    frag.clip_radius_bottom_right = clipped_region_corners.bottom_right;
    frag.umbriel_corner_shape = (int32_t)renderer->corner_shape;
  }

  struct vk_vert_ubo vert = {0};
  make_proj_mat4(vert.proj, pass->projection_matrix, &dst_box);
  make_tex_mat4(
      vert.tex_proj, WL_OUTPUT_TRANSFORM_NORMAL,
      &(struct wlr_fbox){
          .x = (double)offset_x / level_width,
          .y = (double)offset_y / level_height,
          .width = (double)width / level_width,
          .height = (double)height / level_height,
      }
  );

  enum fx_vk_blend_mode blend = vk_blend_from_wlr(options->blend_mode);
  if (fx_options->shell != NULL) {
    render_shell(pass, fx_options, shader_id, blend, &vert, &frag, fx_texture_vk_image(texture), &dst_box, &clip_region);
  } else {
    struct fx_vk_sampler_binding samplers[FX_VK_MAX_SAMPLERS] = {
        [0] = {.image = fx_texture_vk_image(texture), .nearest = false},
    };
    vk_draw_quad(
        pass, &pass->buffer->image, shader_id, blend, &vert, &frag, sizeof(frag), samplers, &dst_box, &clip_region
    );
  }
  pixman_region32_fini(&clip_region);
  TRACY_ZONE_END;
}

void fx_render_pass_add_blur(struct fx_render_pass* pass, struct fx_render_blur_pass_options* fx_options) {
  if (fx_options->shell != NULL && fx_options->blur_strength <= 0.0f) {
    render_shell_fill(pass, fx_options);
    return;
  }
  const bool backdrop = fx_options->backdrop != NULL;
  if (!backdrop && (fx_options->blur_data == NULL || fx_options->blur_strength <= 0.0F)) {
    return;
  }
  const bool has_strength = !backdrop && fx_options->blur_strength < 1.0F;
  struct blur_data effective_blur = {0};
  if (has_strength) {
    effective_blur = blur_data_apply_strength(fx_options->blur_data, fx_options->blur_strength);
  } else if (fx_options->blur_data != NULL) {
    effective_blur = *fx_options->blur_data;
  }
  if (!backdrop && !is_scene_blur_enabled(&effective_blur)) {
    return;
  }
  if (pass->fx_offscreen_buffers == NULL) {
    wlr_log(WLR_ERROR, "FX Pass offscreen buffers not initialized. Skipping blur...");
    return;
  }

  struct fx_renderer* renderer = pass->buffer->renderer;
  struct fx_render_texture_options* tex_options = &fx_options->tex_options;

  TRACY_ZONE_START;

  struct fx_offscreen_buffers* fbos = pass->fx_offscreen_buffers;
  int out_w, out_h;
  output_target_size(pass, &out_w, &out_h);
  int opt_x = 0;
  int opt_y = 0;
  const bool can_sample_optimized =
      has_strength ? optimized_blur_target_aligned(pass) : optimized_blur_target_offset(pass, &opt_x, &opt_y);
  // The optimized buffers only hold content once an optimized blur node has
  // rendered on this output at the current size. Without that, blur the live
  // pass target rather than an empty buffer.
  const bool use_optimized = !backdrop
      && fx_options->use_optimized_blur
      && can_sample_optimized
      && fbos->optimized_blur_valid
      && fbos->optimized_blur_sdr_tf == linear_sdr_tf(pass)
      && optimized_buffers_fit(pass, fbos)
      && (!has_strength || offscreen_buffer_matches(pass, fbos->optimized_no_blur_buffer, out_w, out_h));
  struct fx_framebuffer* buffer = NULL;
  bool buffer_leased = false;
  // A backdrop program replaces the blur, so the composite always draws its buffer.
  const bool fuse =
      fx_options->shell != NULL || (fx_options->backdrop == NULL && blur_composite_is_copy(pass, tex_options));
  struct blur_data final_upsample = {0};
  TRACY_ZONE_TEXT_f("Use Optimized Blur: %d", fx_options->use_optimized_blur);
  TRACY_ZONE_TEXT_f("Fused Composite: %d", fuse);
  if (backdrop) {
    struct fx_effect_composite glass = *fx_options->backdrop;
    const struct fx_effect_shader* shader = glass.shader;
    const float scale = animation_box_scale(&glass.box, &glass.logical_box);
    struct blur_data input_blur = fx_effect_shader_backdrop_blur(shader, scale);
    const int support = fx_effect_shader_backdrop_support(shader, scale);
    bool source_leased = false;
    struct fx_render_blur_pass_options source_options = *fx_options;
    // Sampling covers the full material rectangle, not just its visible clip.
    source_options.tex_options.base.clip = NULL;
    struct fx_framebuffer* source = animation_backdrop(
        pass, &source_options, support > 0 ? support : blur_data_calc_size(&effective_blur), &source_leased
    );
    struct fx_framebuffer* blurred = NULL;
    struct wlr_texture* texture = fx_texture_from_framebuffer(renderer, source, source->buffer);
    if (shader->backdrop_radius > 0 && shader->uses_blur) {
      struct fx_render_blur_pass_options input = *fx_options;
      input.current_buffer = source;
      input.blur_data = &input_blur;
      input.blur_strength = 1.0F;
      pixman_region32_t sample_region;
      pixman_region32_init_rect(&sample_region, glass.box.x, glass.box.y, glass.box.width, glass.box.height);
      wlr_region_expand(&sample_region, &sample_region, (int)ceilf(shader->backdrop_padding * scale));
      input.tex_options.base.clip = &sample_region;
      blurred = get_main_buffer_blur(pass, &input, true, NULL);
      pixman_region32_fini(&sample_region);
      if (blurred != NULL) {
        glass.blurred_texture = fx_texture_from_framebuffer(renderer, blurred, blurred->buffer);
      }
      if (glass.blurred_texture == NULL) {
        pass->animation_failed = true;
        if (texture != NULL) {
          wlr_texture_destroy(texture);
        }
        fx_scratch_release(fbos, blurred);
        if (source_leased) {
          fx_scratch_release(fbos, source);
        }
        goto finish;
      }
    }
    buffer = acquire_scratch_buffer(pass, true, fb_width(pass->buffer), fb_height(pass->buffer));
    buffer_leased = buffer != NULL;
    const bool material_ok = texture != NULL && buffer != NULL && material_composite(pass, &glass, texture, buffer);
    if (texture != NULL) {
      wlr_texture_destroy(texture);
    }
    if (glass.blurred_texture != NULL) {
      wlr_texture_destroy(glass.blurred_texture);
    }
    fx_scratch_release(fbos, blurred);
    if (source_leased) {
      fx_scratch_release(fbos, source);
    }
    if (!material_ok) {
      pass->animation_failed = true;
      goto finish;
    }
  } else if (!use_optimized || has_strength) {
    // Render the blur into its own buffer
    struct fx_render_blur_pass_options blur_options = *fx_options;
    bool backdrop_leased = false;
    struct fx_framebuffer* backdrop = NULL;
    if (use_optimized) {
      // Re-blur the saved non-blurred version of the optimized blur.
      // Isn't as efficient as just using the optimized blur buffer
      blur_options.current_buffer = fbos->optimized_no_blur_buffer;
    } else {
      backdrop = animation_backdrop(pass, fx_options, blur_data_calc_size(&effective_blur), &backdrop_leased);
      blur_options.current_buffer = backdrop;
    }
    buffer = get_main_buffer_blur(pass, &blur_options, fuse, fuse ? &final_upsample : NULL);
    buffer_leased = buffer != NULL;
    if (backdrop_leased) {
      fx_scratch_release(fbos, backdrop);
    }
  } else {
    final_upsample = effective_blur;
    if (fuse) {
      buffer = fbos->optimized_blur_buffer;
    } else {
      const struct wlr_box full_bounds = {0, 0, out_w, out_h};
      struct fx_framebuffer* full_buffer = acquire_scratch_buffer(pass, true, full_bounds.width, full_bounds.height);
      if (full_buffer != NULL) {
        struct fx_render_blur_pass_options upsample_opts = *fx_options;
        pixman_region32_t shifted_clip;
        pixman_region32_t* clip_for_damage = NULL;
        if (fx_options->tex_options.base.clip != NULL) {
          pixman_region32_init(&shifted_clip);
          pixman_region32_copy(&shifted_clip, fx_options->tex_options.base.clip);
          pixman_region32_translate(&shifted_clip, opt_x, opt_y);
          clip_for_damage = &shifted_clip;
        }
        pixman_region32_t damage;
        init_blur_damage_region(
            &damage, clip_for_damage, NULL, blur_data_calc_size(&final_upsample), full_bounds.width, full_bounds.height
        );
        if (clip_for_damage != NULL) {
          pixman_region32_fini(&shifted_clip);
        }
        upsample_opts.current_buffer = fbos->optimized_blur_buffer;
        upsample_opts.blur_data = &final_upsample;
        upsample_opts.tex_options.base.transform = WL_OUTPUT_TRANSFORM_NORMAL;
        upsample_opts.tex_options.base.filter_mode = WLR_SCALE_FILTER_BILINEAR;
        upsample_opts.tex_options.base.clip = &damage;
        render_blur_segments(
            pass, &upsample_opts, FX_VK_SHADER_BLUR2, true, 2, 1, &full_bounds, full_buffer
        );
        pixman_region32_fini(&damage);
        buffer = full_buffer;
        buffer_leased = true;
      }
    }
  }
  TRACY_ZONE_TEXT_f("Optimized Blur Successfully Used: %d", buffer && use_optimized);
  if (!buffer) {
    pass->animation_failed = true;
    goto finish;
  }
  struct wlr_texture* wlr_texture = fx_texture_from_framebuffer(renderer, buffer, buffer->buffer);
  if (wlr_texture == NULL) {
    pass->animation_failed = true;
    goto finish;
  }
  struct fx_texture* blur_texture = fx_get_texture(wlr_texture);

  // Stencil masking is not used in the Vulkan dynamic rendering pass.

  // Visibility/damage regions can extend beyond the node at fractional
  // output scales. The full-output composite quad must still paint only the
  // original blur box; the expanded blur kernel is sampling support, not ink.
  const pixman_region32_t* original_clip = tex_options->base.clip;
  pixman_region32_t composite_clip;
  pixman_region32_init_rect(
      &composite_clip, tex_options->base.dst_box.x, tex_options->base.dst_box.y, tex_options->base.dst_box.width,
      tex_options->base.dst_box.height
  );
  if (original_clip != NULL) {
    pixman_region32_intersect(&composite_clip, &composite_clip, original_clip);
  }
  tex_options->base.clip = &composite_clip;

  const bool sampled_optimized = use_optimized && !has_strength;
  if (fuse) {
    render_blur_composite(
        pass, fx_options, buffer, blur_texture, &final_upsample,
        sampled_optimized ? out_w : fb_width(pass->buffer),
        sampled_optimized ? out_h : fb_height(pass->buffer), sampled_optimized ? opt_x : 0,
        sampled_optimized ? opt_y : 0
    );
  } else {
    const int src_x = sampled_optimized ? opt_x : 0;
    const int src_y = sampled_optimized ? opt_y : 0;
    const int draw_w = fb_width(pass->buffer) < fb_width(buffer) ? fb_width(pass->buffer) : fb_width(buffer);
    const int draw_h = fb_height(pass->buffer) < fb_height(buffer) ? fb_height(pass->buffer) : fb_height(buffer);
    // Draw the blurred texture
    tex_options->base.dst_box = (struct wlr_box){
        .x = 0,
        .y = 0,
        .width = draw_w,
        .height = draw_h,
    };
    tex_options->base.src_box = (struct wlr_fbox){
        .x = src_x,
        .y = src_y,
        .width = draw_w,
        .height = draw_h,
    };
    tex_options->base.texture = &blur_texture->wlr_texture;
    if (pass->has_color_transform) {
      tex_options->base.transfer_function = WLR_COLOR_TRANSFER_FUNCTION_EXT_LINEAR;
    }
    // since we're capturing from the fbo, transform will always be normal
    tex_options->base.transform = WL_OUTPUT_TRANSFORM_NORMAL;
    tex_options->clipped_region = fx_options->clipped_region;
    fx_render_pass_add_texture(pass, tex_options);
  }

  tex_options->base.clip = original_clip;
  pixman_region32_fini(&composite_clip);

  wlr_texture_destroy(&blur_texture->wlr_texture);

finish:
  if (buffer_leased) {
    fx_scratch_release(fbos, buffer);
  }
  TRACY_ZONE_END;
}

static bool optimized_blur_usable(const struct fx_render_pass* pass, const struct fx_offscreen_buffers* fbos) {
  return optimized_blur_target_aligned(pass)
      && fbos != NULL
      && fbos->optimized_blur_buffer != NULL
      && fbos->optimized_blur_valid
      && fbos->optimized_blur_sdr_tf == linear_sdr_tf(pass)
      && optimized_buffers_fit(pass, fbos);
}

bool fx_render_pass_has_usable_optimized_blur(
    const struct fx_render_pass* pass, const struct fx_offscreen_buffers* fbos
) {
  return optimized_blur_usable(pass, fbos);
}

bool fx_render_pass_add_optimized_blur(
    struct fx_render_pass* pass, struct fx_render_blur_pass_options* fx_options
) {
  if (!optimized_blur_target_aligned(pass)) {
    return false;
  }
  if (pass->fx_offscreen_buffers == NULL) {
    wlr_log(WLR_ERROR, "FX Pass offscreen buffers not initialized. Skipping optimized blur...");
    return false;
  }
  struct wlr_box dst_box = fx_options->tex_options.base.dst_box;

  TRACY_ZONE_START;
  TRACY_ZONE_TEXT_f(
      "dst_box (WxH, X, Y): %dx%d, %d, %d", fx_options->tex_options.base.dst_box.width,
      fx_options->tex_options.base.dst_box.height, fx_options->tex_options.base.dst_box.x,
      fx_options->tex_options.base.dst_box.y
  );
  TRACY_ZONE_TEXT_f(
      "clip_box (WxH, X, Y): %dx%d, %d, %d", fx_options->tex_options.clip_box->width,
      fx_options->tex_options.clip_box->height, fx_options->tex_options.clip_box->x, fx_options->tex_options.clip_box->y
  );
  TRACY_ZONE_TEXT_f(
      "src_box (WxH, X, Y): %lfx%lf, %lf, %lf", fx_options->tex_options.base.src_box.width,
      fx_options->tex_options.base.src_box.height, fx_options->tex_options.base.src_box.x,
      fx_options->tex_options.base.src_box.y
  );
  TRACY_ZONE_TEXT_f("Ignore Alpha: %f", fx_options->ignore_alpha);
  TRACY_ZONE_TEXT_f("Discard Transparent: %f", fx_options->tex_options.discard_transparent);
  TRACY_ZONE_TEXT_f("Use Optimized Blur: %d", fx_options->use_optimized_blur);
  TRACY_ZONE_TEXT_f("Blur Options:");
  TRACY_ZONE_TEXT_f("\tNum Blur Passes: %d", fx_options->blur_data->num_passes);
  TRACY_ZONE_TEXT_f("\tBlur Radius: %f", fx_options->blur_data->radius);
  TRACY_ZONE_TEXT_f("\tBrightness: %f", fx_options->blur_data->brightness);
  TRACY_ZONE_TEXT_f("\tContrast: %f", fx_options->blur_data->contrast);
  TRACY_ZONE_TEXT_f("\tNoise: %f", fx_options->blur_data->noise);
  TRACY_ZONE_TEXT_f("\tSaturation: %f", fx_options->blur_data->saturation);

  pixman_region32_t clip;
  pixman_region32_init_rect(&clip, dst_box.x, dst_box.y, dst_box.width, dst_box.height);

  // Render the half-resolution blur into optimized_blur_buffer so consumers
  // fuse the final upsample without storing a full-resolution copy.
  struct fx_offscreen_buffers* fbos = pass->fx_offscreen_buffers;
  const int half_w = blur_level_dim(fb_width(pass->buffer), 2);
  const int half_h = blur_level_dim(fb_height(pass->buffer), 2);
  if (!optimized_buffers_fit(pass, fbos)) {
    fbos->optimized_blur_valid = false;
  }
  struct fx_framebuffer* blur_buffer =
      ensure_offscreen_buffer_size(pass, &fbos->optimized_blur_buffer, false, half_w, half_h);
  if (blur_buffer != NULL) {
    fbos->optimized_blur_source_width = fb_width(pass->buffer);
    fbos->optimized_blur_source_height = fb_height(pass->buffer);
  }
  if (pass->skip_optimized_no_blur && fbos->optimized_no_blur_buffer != NULL) {
    if (fbos->optimized_no_blur_buffer->buffer != NULL) {
      wlr_buffer_drop(fbos->optimized_no_blur_buffer->buffer);
    } else {
      fx_framebuffer_destroy(fbos->optimized_no_blur_buffer);
    }
    fbos->optimized_no_blur_buffer = NULL;
  }
  struct fx_framebuffer* no_blur_buffer =
      pass->skip_optimized_no_blur ? NULL : ensure_offscreen_buffer(pass, &fbos->optimized_no_blur_buffer, false);
  struct fx_framebuffer* fx_buffer = NULL;
  struct fx_render_blur_pass_options blur_options = *fx_options;
  blur_options.tex_options.base.clip = &clip;
  bool backdrop_leased = false;
  struct fx_framebuffer* backdrop =
      animation_backdrop(pass, &blur_options, blur_data_calc_size(fx_options->blur_data), &backdrop_leased);
  if (blur_buffer != NULL && (pass->skip_optimized_no_blur || no_blur_buffer != NULL)) {
    blur_options.current_buffer = backdrop;
    fx_buffer = get_main_buffer_blur(pass, &blur_options, true, NULL);
  }
  bool rendered = false;
  if (fx_buffer != NULL) {
    // Include the Down/Up-sample kernel halo around dst_box so fused/split
    // consumers and partial-strength re-blurs near dst_box edges have valid neighbors.
    struct blur_data effective_blur = blur_data_apply_strength(fx_options->blur_data, fx_options->blur_strength);
    pixman_region32_t expanded_clip;
    init_blur_damage_region(
        &expanded_clip, &clip, NULL, blur_data_calc_size(&effective_blur), fb_width(pass->buffer),
        fb_height(pass->buffer)
    );

    pixman_region32_t half_clip;
    pixman_region32_init(&half_clip);
    wlr_region_scale(&half_clip, &expanded_clip, 0.5F);
    rendered = fx_render_pass_read_to_buffer(pass, &half_clip, blur_buffer, fx_buffer);
    pixman_region32_fini(&half_clip);

    if (!pass->skip_optimized_no_blur) {
      rendered = fx_render_pass_read_to_buffer(pass, &expanded_clip, no_blur_buffer, backdrop) && rendered;
    }
    pixman_region32_fini(&expanded_clip);
    fx_scratch_release(fbos, fx_buffer);
    fbos->optimized_blur_valid = rendered;
    fbos->optimized_blur_sdr_tf = linear_sdr_tf(pass);
  }
  if (backdrop_leased) {
    fx_scratch_release(fbos, backdrop);
  }

  pixman_region32_fini(&clip);

  TRACY_ZONE_END;
  return rendered;
}

bool fx_render_pass_read_to_buffer(
    struct fx_render_pass* pass, pixman_region32_t* _region, struct fx_framebuffer* dst_buffer,
    struct fx_framebuffer* src_buffer
) {
  if (!_region || !pixman_region32_not_empty(_region)) {
    return true;
  }
  bool copied = false;
  TRACY_ZONE_START;

  pixman_region32_t region;
  pixman_region32_init(&region);
  pixman_region32_copy(&region, _region);

  struct fx_renderer* renderer = pass->buffer->renderer;
  struct wlr_texture* src_tex = renderer->fail_target_copies_for_test
      ? NULL
      : fx_texture_from_framebuffer(renderer, src_buffer, src_buffer->buffer);
  if (src_tex == NULL) {
    goto done;
  }

  const int dst_w = fb_width(dst_buffer);
  const int dst_h = fb_height(dst_buffer);
  const int src_w = fb_width(src_buffer);
  const int src_h = fb_height(src_buffer);
  const int copy_w = dst_w < src_w ? dst_w : src_w;
  const int copy_h = dst_h < src_h ? dst_h : src_h;

  // These buffers hold whatever the pass target holds, so the copy must not
  // convert anything. In two-pass mode that is linear light: leaving the
  // transfer function unset would make the texture path treat the source as
  // sRGB-encoded and decode it, darkening the copied region on every hop.
  // EXT_LINEAR selects the identity conversion.
  struct wlr_render_texture_options options = {
      .texture = src_tex,
      .clip = &region,
      .transform = WL_OUTPUT_TRANSFORM_NORMAL,
      .blend_mode = WLR_RENDER_BLEND_MODE_NONE,
      // A 1:1 copy: bilinear taps blend in the empty texels next to a partial
      // region at large coordinates, and on 10-bit and FP16 targets that error
      // compounds across frames into a stripe along the region's edge.
      .filter_mode = WLR_SCALE_FILTER_NEAREST,
      .dst_box =
          (struct wlr_box){
              .x = 0,
              .y = 0,
              .width = copy_w,
              .height = copy_h,
          },
      .src_box = (struct wlr_fbox){
          .x = 0,
          .y = 0,
          .width = copy_w,
          .height = copy_h,
      },
  };
  if (pass->has_color_transform) {
    options.transfer_function = WLR_COLOR_TRANSFER_FUNCTION_EXT_LINEAR;
  }

  // Draw onto the dst_buffer. Only the pass target feeds the output
  // transform, so a copy into an offscreen buffer must not extend the
  // region that gets copied out at submit time.
  struct fx_framebuffer* saved_buffer = pass->buffer;
  const bool suppress_updated = pass->suppress_updated;
  const bool suppress_capture = pass->suppress_capture_draws;
  const struct temp_viewport vp = temp_viewport_begin(pass, copy_w, copy_h);
  pass->suppress_updated = suppress_updated || dst_buffer != saved_buffer;
  pass->suppress_capture_draws = suppress_capture || dst_buffer != saved_buffer;
  pass->buffer = dst_buffer;
  wlr_render_pass_add_texture(&pass->base, &options);
  pass->buffer = saved_buffer;
  pass->suppress_updated = suppress_updated;
  pass->suppress_capture_draws = suppress_capture;
  wlr_texture_destroy(src_tex);

  temp_viewport_end(pass, &vp);
  copied = true;

done:
  pass->animation_failed |= !copied;
  TRACY_ZONE_END;

  pixman_region32_fini(&region);
  return copied;
}

bool fx_render_pass_save_effect_capture(struct fx_render_pass* pass) {
  struct fx_framebuffer* output = pass->output_buffer;
  struct fx_renderer* renderer = output->renderer;
  struct fx_framebuffer** capture = &output->effect_capture_buffer;
  const int width = fb_width(output), height = fb_height(output);
  if (*capture != NULL && (*capture)->buffer != NULL && (*capture)->buffer->n_locks > 0) {
    // A reader still holds the previous copy; it keeps that one.
    fx_framebuffer_release_effect_capture(output);
  }
  struct wlr_allocator* allocator =
      pass->fx_offscreen_buffers != NULL ? pass->fx_offscreen_buffers->allocator : renderer->allocator;
  bool failed = allocator == NULL || renderer->fail_effect_capture_for_test, ok = false;
  fx_framebuffer_get_or_create_custom(renderer, allocator, width, height, output->drm_format, capture, &failed);
  if (!failed && *capture != NULL) {
    (*capture)->effect_capture_parent = output;
    if (!pass->has_color_transform) {
      ok = vk_pass_flush_and_rebegin(pass)
          && fx_framebuffer_copy(
              *capture, pass->buffer, WLR_COLOR_TRANSFER_FUNCTION_SRGB, WLR_COLOR_TRANSFER_FUNCTION_SRGB
          );
    } else if (output->capture_sdr) {
      // The SDR view of a transformed output: its linear blend buffer,
      // encoded with the curve its SDR content was decoded with.
      ok = vk_pass_flush_and_rebegin(pass)
          && fx_framebuffer_copy(*capture, pass->buffer, WLR_COLOR_TRANSFER_FUNCTION_EXT_LINEAR, pass->sdr_tf);
    } else {
      pass->output_buffer = *capture;
      ok = pixman_region32_not_empty(&pass->updated_region) && render_pass_apply_output_transform(pass);
      pass->output_buffer = output;
    }
  }
  pass->effect_capture_saved = ok;
  if (!ok && !renderer->effect_capture_failure_logged) {
    renderer->effect_capture_failure_logged = true;
    wlr_log(WLR_ERROR, "Cannot save an effect capture; captures and display show frames without in-place effects");
  }
  return ok;
}

void fx_renderer_fail_target_copies_for_test(struct wlr_renderer* renderer, bool fail) {
  fx_get_renderer(renderer)->fail_target_copies_for_test = fail;
}

void fx_renderer_fail_animation_capture_for_test(struct wlr_renderer* renderer, bool fail) {
  fx_get_renderer(renderer)->fail_animation_capture_for_test = fail;
}

void fx_render_pass_release_shadow_caster(struct fx_render_pass* pass, struct wlr_texture* caster) {
  if (caster != NULL) {
    wlr_texture_destroy(caster);
  }
  if (pass != NULL && pass->shadow_caster_fb != NULL) {
    fx_scratch_release(pass->fx_offscreen_buffers, pass->shadow_caster_fb);
    pass->shadow_caster_fb = NULL;
  }
}

void fx_renderer_fail_effect_capture_for_test(struct wlr_renderer* renderer, bool fail) {
  fx_get_renderer(renderer)->fail_effect_capture_for_test = fail;
}

void fx_renderer_split_blur_composite_for_test(struct wlr_renderer* renderer, bool split) {
  fx_get_renderer(renderer)->split_blur_composite_for_test = split;
}

struct fx_render_pass* fx_begin_buffer_pass(
    struct fx_framebuffer* buffer, void* unused_ctx, struct fx_render_timer* timer,
    struct wlr_drm_syncobj_timeline* signal_timeline, uint64_t signal_point,
    struct wlr_color_transform* color_transform, struct fx_offscreen_buffers* output_buffers,
    enum wlr_color_transfer_function pq_sdr_transfer, bool offscreen_composition
) {
  (void)unused_ctx;
  struct fx_renderer* renderer = buffer->renderer;
  struct fx_vk_device* vk = renderer->vk;
  struct wlr_buffer* wlr_buffer = buffer->buffer;
  const bool has_color_transform = color_transform != NULL;
  buffer->capture_sdr = false;
  buffer->sdr_capture_valid = false;
  buffer->effect_capture_valid = false;
  buffer->capture_protected = false;
  buffer->capture_policy_owner = NULL;
  buffer->output_buffers = has_color_transform ? output_buffers : NULL;
  buffer->output_generation = 0;

  struct fx_render_pass* pass = calloc(1, sizeof(*pass));
  if (pass == NULL) {
    return NULL;
  }

  struct fx_framebuffer* target = buffer;
  enum wlr_color_transfer_function sdr_tf = WLR_COLOR_TRANSFER_FUNCTION_SRGB;
  if (has_color_transform) {
    struct output_transform_state state = {
        .tf = WLR_COLOR_TRANSFER_FUNCTION_EXT_LINEAR,
    };
    wlr_matrix_identity(state.matrix);
    if (!output_transform_collect(&state, color_transform)) {
      log_unsupported_output_transform();
      free(pass);
      return NULL;
    }
    if (state.tf == WLR_COLOR_TRANSFER_FUNCTION_ST2084_PQ) {
      sdr_tf = pq_sdr_transfer;
    }
    struct wlr_allocator* allocator = output_buffers != NULL ? output_buffers->allocator : renderer->allocator;

    struct fx_framebuffer** blend_buffer =
        output_buffers != NULL ? &output_buffers->blend_buffer : &buffer->blend_buffer;
    const bool needs_full_damage = output_buffers != NULL
        && (*blend_buffer == NULL
            || fb_width(*blend_buffer) != wlr_buffer->width
            || fb_height(*blend_buffer) != wlr_buffer->height
            || (*blend_buffer)->drm_format != DRM_FORMAT_ABGR16161616F
            || !output_buffers->blend_valid
            || output_buffers->blend_sdr_tf != sdr_tf);
    bool failed = false;
    fx_framebuffer_get_or_create_custom(
        renderer, allocator, wlr_buffer->width, wlr_buffer->height, DRM_FORMAT_ABGR16161616F, blend_buffer, &failed
    );
    if (failed || *blend_buffer == NULL) {
      if (output_buffers != NULL) {
        output_buffers->blend_valid = false;
      }
      free(pass);
      return NULL;
    }
    if (output_buffers != NULL) {
      if (needs_full_damage) {
        output_buffers->blend_valid = false;
        output_buffers->sdr_capture_generation = 0;
      }
      output_buffers->blend_sdr_tf = sdr_tf;
      pass->needs_full_damage = needs_full_damage;
    } else {
      (*blend_buffer)->blend_parent = buffer;
    }
    target = *blend_buffer;
    memcpy(pass->output_matrix, state.matrix, sizeof(pass->output_matrix));
    pass->output_tf = state.tf;
    if (state.icc != NULL) {
      struct fx_lut_texture* lut = get_or_create_lut_texture(renderer, state.icc, false);
      if (lut == NULL) {
        free(pass);
        return NULL;
      }
      pass->output_icc_lut = &lut->image;
      pass->output_icc_lut_dim = lut->dim;
    }
    if (state.lut != NULL) {
      struct fx_lut_texture* lut = get_or_create_lut_texture(renderer, &state.lut->base, false);
      if (lut == NULL) {
        free(pass);
        return NULL;
      }
      pass->output_lut = &lut->image;
      pass->output_lut_dim = lut->dim;
    }
  } else if (offscreen_composition) {
    if (output_buffers == NULL) {
      free(pass);
      return NULL;
    }

    bool ten_bit_output = buffer->drm_format == DRM_FORMAT_XRGB2101010 || buffer->drm_format == DRM_FORMAT_XBGR2101010;
    const uint32_t format =
        ten_bit_output && renderer->wlr_renderer.features.output_color_transform
        ? DRM_FORMAT_ABGR16161616F
        : DRM_FORMAT_ABGR8888;
    struct fx_framebuffer** composition = &output_buffers->sdr_composition_buffer;
    pass->needs_full_damage = !output_buffers->sdr_composition_valid
        || *composition == NULL
        || fb_width(*composition) != wlr_buffer->width
        || fb_height(*composition) != wlr_buffer->height
        || (*composition)->drm_format != format;

    if (pass->needs_full_damage) {
      output_buffers->sdr_composition_valid = false;
    }

    bool failed = false;
    fx_framebuffer_get_or_create_custom(
        renderer, output_buffers->allocator, wlr_buffer->width, wlr_buffer->height, format, composition, &failed
    );
    if (failed || *composition == NULL) {
      output_buffers->sdr_composition_valid = false;
      free(pass);
      return NULL;
    }

    target = *composition;
    pass->offscreen_composition = true;
    wlr_matrix_identity(pass->output_matrix);
    pass->output_tf = WLR_COLOR_TRANSFER_FUNCTION_EXT_LINEAR;
  }

  if (target->image.view == VK_NULL_HANDLE) {
    if (pass->offscreen_composition) {
      output_buffers->sdr_composition_valid = false;
    }
    free(pass);
    return NULL;
  }

  VkCommandBufferAllocateInfo cmd_alloc = {
      .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
      .commandPool = vk->cmd_pool,
      .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
      .commandBufferCount = 1,
  };
  VkCommandBuffer cmd = VK_NULL_HANDLE;
  if (vkAllocateCommandBuffers(vk->dev, &cmd_alloc, &cmd) != VK_SUCCESS) {
    free(pass);
    return NULL;
  }
  VkCommandBufferBeginInfo begin_info = {
      .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
      .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
  };
  if (vkBeginCommandBuffer(cmd, &begin_info) != VK_SUCCESS) {
    vkFreeCommandBuffers(vk->dev, vk->cmd_pool, 1, &cmd);
    free(pass);
    return NULL;
  }

  struct fx_vk_pass_state* state = calloc(1, sizeof(*state));
  if (state == NULL) {
    vkEndCommandBuffer(cmd);
    vkFreeCommandBuffers(vk->dev, vk->cmd_pool, 1, &cmd);
    free(pass);
    return NULL;
  }

  fx_vk_ubo_ring_reset(&renderer->ubo_ring);

  wlr_render_pass_init(&pass->base, &render_pass_impl);
  wlr_buffer_lock(wlr_buffer);
  pass->buffer = target;
  pass->output_buffer = buffer;
  pass->vk_cmd = cmd;
  pass->vk_desc_set = state;
  pass->timer = timer;
  pass->has_color_transform = has_color_transform;
  pass->sdr_tf = sdr_tf;
  buffer->sdr_capture_tf = sdr_tf;
  pass->color_transform = has_color_transform ? wlr_color_transform_ref(color_transform) : NULL;
  pass->output_buffers = output_buffers;
  if (signal_timeline != NULL) {
    pass->signal_timeline = wlr_drm_syncobj_timeline_ref(signal_timeline);
    pass->signal_point = signal_point;
  }

  pass->fx_offscreen_buffers = NULL;
  pixman_region32_init(&pass->blur_padding_region);
  pixman_region32_init(&pass->updated_region);
  pass->has_blur = false;
  wl_list_init(&pass->animation_history_updates);

  matrix_projection(pass->projection_matrix, wlr_buffer->width, wlr_buffer->height, WL_OUTPUT_TRANSFORM_FLIPPED_180);

  return pass;
}
