#ifndef UMBRIELFX_VK_IMAGE_H
#define UMBRIELFX_VK_IMAGE_H

#include "render/vk/vk_device.h"

#include <stdbool.h>
#include <stdint.h>
#include <vulkan/vulkan.h>
#include <wlr/render/dmabuf.h>

struct fx_vk_image {
  struct fx_vk_device* vk;
  VkImage image;
  VkDeviceMemory mem;
  VkDeviceMemory plane_mems[4];
  VkImageView view;
  VkFormat format;
  uint32_t drm_format;
  int width;
  int height;
  int depth; // 1 for 2D, >1 for 3D LUT
  VkImageLayout layout;
  bool owned;
  bool has_alpha;
};

bool fx_vk_image_create_2d(
    struct fx_vk_device* vk, int width, int height, uint32_t drm_format,
    VkImageUsageFlags usage, struct fx_vk_image* out
);

bool fx_vk_image_create_lut_3d(
    struct fx_vk_device* vk, uint32_t dim, const float* rgb_data, struct fx_vk_image* out
);

bool fx_vk_image_create_lut_1d(
    struct fx_vk_device* vk, uint32_t len, const float* rgb_data, struct fx_vk_image* out
);

bool fx_vk_image_import_dmabuf(
    struct fx_vk_device* vk, const struct wlr_dmabuf_attributes* attribs,
    VkImageUsageFlags usage, struct fx_vk_image* out
);

bool fx_vk_image_upload_shm(
    struct fx_vk_image* img, const void* data, uint32_t stride,
    int dst_x, int dst_y, int width, int height
);

bool fx_vk_image_readback(
    struct fx_vk_image* img, void* dst, uint32_t dst_stride,
    int src_x, int src_y, int width, int height
);

void fx_vk_image_destroy(struct fx_vk_image* img);

void fx_vk_image_transition(
    struct fx_vk_image* img, VkCommandBuffer cmd, VkImageLayout new_layout,
    VkPipelineStageFlags2 src_stage, VkAccessFlags2 src_access,
    VkPipelineStageFlags2 dst_stage, VkAccessFlags2 dst_access
);

#endif
