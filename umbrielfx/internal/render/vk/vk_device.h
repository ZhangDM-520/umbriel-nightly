#ifndef UMBRIELFX_VK_DEVICE_H
#define UMBRIELFX_VK_DEVICE_H

#include <stdbool.h>
#include <stdint.h>
#include <vulkan/vulkan.h>
#include <wlr/render/drm_format_set.h>

#define FX_VK_MAX_SAMPLERS 6

struct fx_vk_format {
  uint32_t drm_format;
  VkFormat vk_format;
  bool has_alpha;
  uint32_t bytes_per_pixel;
  // For formats without alpha (XRGB/XBGR), component swizzle forces alpha to 1.0
  bool force_opaque;
};

struct fx_vk_device {
  VkInstance instance;
  VkPhysicalDevice phdev;
  VkDevice dev;
  uint32_t queue_family;
  VkQueue queue;
  VkCommandPool cmd_pool;
  VkDescriptorPool desc_pool;
  VkDescriptorSetLayout desc_layout;
  VkPipelineLayout pipe_layout;

  VkSampler sampler_linear;
  VkSampler sampler_nearest;

  VkPhysicalDeviceMemoryProperties mem_props;
  VkDeviceSize min_ubo_align;

  int drm_fd;
  bool has_drm_modifiers;
  bool has_external_memory_dma_buf;
  bool has_external_semaphore_fd;
  bool has_physical_device_drm;
  bool is_software;

  struct {
    PFN_vkGetMemoryFdPropertiesKHR get_memory_fd_properties;
    PFN_vkImportSemaphoreFdKHR import_semaphore_fd;
    PFN_vkGetSemaphoreFdKHR get_semaphore_fd;
    PFN_vkGetImageDrmFormatModifierPropertiesEXT get_image_drm_format_modifier_properties;
  } procs;

  struct wlr_drm_format_set shm_formats;
  struct wlr_drm_format_set dmabuf_texture_formats;
  struct wlr_drm_format_set dmabuf_render_formats;
};

struct fx_vk_device* fx_vk_device_create(int drm_fd);
void fx_vk_device_destroy(struct fx_vk_device* vk);

const struct fx_vk_format* fx_vk_format_from_drm(uint32_t drm_format);
uint32_t fx_vk_find_memory_type(
    const struct fx_vk_device* vk, uint32_t type_filter, VkMemoryPropertyFlags properties
);

bool fx_vk_create_buffer(
    struct fx_vk_device* vk, VkDeviceSize size, VkBufferUsageFlags usage,
    VkMemoryPropertyFlags properties, VkBuffer* out_buf, VkDeviceMemory* out_mem, void** out_mapped
);

VkCommandBuffer fx_vk_begin_oneshot(struct fx_vk_device* vk);
bool fx_vk_end_oneshot(struct fx_vk_device* vk, VkCommandBuffer cmd);

void fx_vk_cmd_transition_image(
    VkCommandBuffer cmd, VkImage image, VkImageLayout old_layout, VkImageLayout new_layout,
    VkPipelineStageFlags2 src_stage, VkAccessFlags2 src_access,
    VkPipelineStageFlags2 dst_stage, VkAccessFlags2 dst_access,
    VkImageAspectFlags aspect
);

#endif
