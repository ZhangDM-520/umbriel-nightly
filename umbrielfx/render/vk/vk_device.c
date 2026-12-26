#include "render/vk/vk_device.h"

#include <drm_fourcc.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <unistd.h>
#include <wlr/util/log.h>
#include <xf86drm.h>

static const struct fx_vk_format vk_formats[] = {
    {DRM_FORMAT_ARGB8888, VK_FORMAT_B8G8R8A8_UNORM, true, 4, false},
    {DRM_FORMAT_XRGB8888, VK_FORMAT_B8G8R8A8_UNORM, false, 4, true},
    {DRM_FORMAT_ABGR8888, VK_FORMAT_R8G8B8A8_UNORM, true, 4, false},
    {DRM_FORMAT_XBGR8888, VK_FORMAT_R8G8B8A8_UNORM, false, 4, true},
    {DRM_FORMAT_BGR888, VK_FORMAT_R8G8B8_UNORM, false, 3, true},
    {DRM_FORMAT_RGB565, VK_FORMAT_R5G6B5_UNORM_PACK16, false, 2, true},
    {DRM_FORMAT_ABGR2101010, VK_FORMAT_A2B10G10R10_UNORM_PACK32, true, 4, false},
    {DRM_FORMAT_XBGR2101010, VK_FORMAT_A2B10G10R10_UNORM_PACK32, false, 4, true},
    {DRM_FORMAT_ARGB2101010, VK_FORMAT_A2R10G10B10_UNORM_PACK32, true, 4, false},
    {DRM_FORMAT_XRGB2101010, VK_FORMAT_A2R10G10B10_UNORM_PACK32, false, 4, true},
    {DRM_FORMAT_ABGR16161616F, VK_FORMAT_R16G16B16A16_SFLOAT, true, 8, false},
    {DRM_FORMAT_XBGR16161616F, VK_FORMAT_R16G16B16A16_SFLOAT, false, 8, true},
    {DRM_FORMAT_ABGR16161616, VK_FORMAT_R16G16B16A16_UNORM, true, 8, false},
    {DRM_FORMAT_XBGR16161616, VK_FORMAT_R16G16B16A16_UNORM, false, 8, true},
};

const struct fx_vk_format* fx_vk_format_from_drm(uint32_t drm_format) {
  for (size_t i = 0; i < sizeof(vk_formats) / sizeof(vk_formats[0]); i++) {
    if (vk_formats[i].drm_format == drm_format) {
      return &vk_formats[i];
    }
  }
  return NULL;
}

uint32_t fx_vk_find_memory_type(
    const struct fx_vk_device* vk, uint32_t type_filter, VkMemoryPropertyFlags properties
) {
  for (uint32_t i = 0; i < vk->mem_props.memoryTypeCount; i++) {
    if ((type_filter & (1u << i)) &&
        (vk->mem_props.memoryTypes[i].propertyFlags & properties) == properties) {
      return i;
    }
  }
  return UINT32_MAX;
}

static bool has_device_ext(const VkExtensionProperties* exts, uint32_t count, const char* name) {
  for (uint32_t i = 0; i < count; i++) {
    if (strcmp(exts[i].extensionName, name) == 0) {
      return true;
    }
  }
  return false;
}

static bool find_graphics_queue_family(VkPhysicalDevice phdev, uint32_t* out_family) {
  uint32_t count = 0;
  vkGetPhysicalDeviceQueueFamilyProperties(phdev, &count, NULL);
  if (count == 0) {
    return false;
  }
  VkQueueFamilyProperties* props = calloc(count, sizeof(*props));
  if (!props) {
    return false;
  }
  vkGetPhysicalDeviceQueueFamilyProperties(phdev, &count, props);
  bool found = false;
  for (uint32_t i = 0; i < count; i++) {
    if ((props[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) != 0) {
      *out_family = i;
      found = true;
      break;
    }
  }
  free(props);
  return found;
}

static bool select_physical_device(
    VkInstance instance, int drm_fd, VkPhysicalDevice* out_phdev, uint32_t* out_queue_family,
    bool* out_is_software
) {
  uint32_t count = 0;
  if (vkEnumeratePhysicalDevices(instance, &count, NULL) != VK_SUCCESS || count == 0) {
    wlr_log(WLR_ERROR, "No Vulkan physical devices found");
    return false;
  }
  VkPhysicalDevice* devs = calloc(count, sizeof(*devs));
  if (!devs) {
    return false;
  }
  vkEnumeratePhysicalDevices(instance, &count, devs);

  struct stat drm_stat;
  bool have_drm_stat = (drm_fd >= 0 && fstat(drm_fd, &drm_stat) == 0);
  const char* force_sw_env = getenv("WLR_RENDERER_FORCE_SOFTWARE");
  bool force_software =
      force_sw_env != NULL && force_sw_env[0] != '\0' && strcmp(force_sw_env, "0") != 0;

  VkPhysicalDevice best = VK_NULL_HANDLE;
  uint32_t best_qf = 0;
  bool best_sw = false;

  for (uint32_t i = 0; i < count; i++) {
    uint32_t qf = 0;
    if (!find_graphics_queue_family(devs[i], &qf)) {
      continue;
    }

    bool has_drm_ext = false;
    uint32_t ext_count = 0;
    if (vkEnumerateDeviceExtensionProperties(devs[i], NULL, &ext_count, NULL) == VK_SUCCESS &&
        ext_count > 0) {
      VkExtensionProperties* exts = calloc(ext_count, sizeof(*exts));
      if (exts) {
        if (vkEnumerateDeviceExtensionProperties(devs[i], NULL, &ext_count, exts) == VK_SUCCESS) {
          has_drm_ext = has_device_ext(exts, ext_count, VK_EXT_PHYSICAL_DEVICE_DRM_EXTENSION_NAME);
        }
        free(exts);
      }
    }

    VkPhysicalDeviceDrmPropertiesEXT drm_props = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRM_PROPERTIES_EXT,
    };
    VkPhysicalDeviceProperties2 props2 = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2,
        .pNext = has_drm_ext ? &drm_props : NULL,
    };
    vkGetPhysicalDeviceProperties2(devs[i], &props2);

    if (props2.properties.apiVersion < VK_API_VERSION_1_3) {
      wlr_log(WLR_DEBUG, "Skipping Vulkan device %s (API < 1.3)", props2.properties.deviceName);
      continue;
    }

    bool is_sw = (props2.properties.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU);
    if (force_software && !is_sw) {
      continue;
    }

    if (have_drm_stat) {
      if (!has_drm_ext) {
        continue;
      }
      dev_t target_dev = drm_stat.st_rdev;
      bool match_primary = drm_props.hasPrimary &&
                           makedev(drm_props.primaryMajor, drm_props.primaryMinor) == target_dev;
      bool match_render = drm_props.hasRender &&
                          makedev(drm_props.renderMajor, drm_props.renderMinor) == target_dev;
      if (match_primary || match_render) {
        best = devs[i];
        best_qf = qf;
        best_sw = is_sw;
        wlr_log(WLR_INFO, "Selected Vulkan device by DRM FD: %s", props2.properties.deviceName);
        break;
      }
      continue;
    }

    if (best == VK_NULL_HANDLE || (best_sw && !is_sw)) {
      best = devs[i];
      best_qf = qf;
      best_sw = is_sw;
    }
  }

  free(devs);
  if (best == VK_NULL_HANDLE) {
    wlr_log(WLR_ERROR, "No suitable Vulkan 1.3 physical device found");
    return false;
  }

  *out_phdev = best;
  *out_queue_family = best_qf;
  *out_is_software = best_sw;
  return true;
}

static void query_supported_formats(struct fx_vk_device* vk) {
  for (size_t i = 0; i < sizeof(vk_formats) / sizeof(vk_formats[0]); i++) {
    const struct fx_vk_format* fmt = &vk_formats[i];

    VkDrmFormatModifierPropertiesListEXT mod_list = {
        .sType = VK_STRUCTURE_TYPE_DRM_FORMAT_MODIFIER_PROPERTIES_LIST_EXT,
    };
    VkFormatProperties2 props2 = {
        .sType = VK_STRUCTURE_TYPE_FORMAT_PROPERTIES_2,
        .pNext = vk->has_drm_modifiers ? &mod_list : NULL,
    };
    vkGetPhysicalDeviceFormatProperties2(vk->phdev, fmt->vk_format, &props2);

    const VkFormatFeatureFlags tex_flags =
        VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
    const VkFormatFeatureFlags render_flags =
        VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT | VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BLEND_BIT;

    if ((props2.formatProperties.optimalTilingFeatures & tex_flags) == tex_flags) {
      wlr_drm_format_set_add(&vk->shm_formats, fmt->drm_format, DRM_FORMAT_MOD_INVALID);
    }

    if (vk->has_drm_modifiers && mod_list.drmFormatModifierCount > 0) {
      VkDrmFormatModifierPropertiesEXT* mods =
          calloc(mod_list.drmFormatModifierCount, sizeof(*mods));
      if (mods) {
        mod_list.pDrmFormatModifierProperties = mods;
        vkGetPhysicalDeviceFormatProperties2(vk->phdev, fmt->vk_format, &props2);
        for (uint32_t m = 0; m < mod_list.drmFormatModifierCount; m++) {
          VkFormatFeatureFlags f = mods[m].drmFormatModifierTilingFeatures;
          if ((f & tex_flags) == tex_flags) {
            wlr_drm_format_set_add(&vk->dmabuf_texture_formats, fmt->drm_format,
                                   mods[m].drmFormatModifier);
          }
          if ((f & render_flags) == render_flags) {
            wlr_drm_format_set_add(&vk->dmabuf_render_formats, fmt->drm_format,
                                   mods[m].drmFormatModifier);
          }
        }
        free(mods);
      }
    } else {
      if ((props2.formatProperties.linearTilingFeatures & tex_flags) == tex_flags) {
        wlr_drm_format_set_add(&vk->dmabuf_texture_formats, fmt->drm_format, DRM_FORMAT_MOD_LINEAR);
      }
      if ((props2.formatProperties.linearTilingFeatures & render_flags) == render_flags) {
        wlr_drm_format_set_add(&vk->dmabuf_render_formats, fmt->drm_format, DRM_FORMAT_MOD_LINEAR);
      }
    }
  }
}

struct fx_vk_device* fx_vk_device_create(int drm_fd) {
  struct fx_vk_device* vk = calloc(1, sizeof(*vk));
  if (!vk) {
    return NULL;
  }
  vk->drm_fd = -1;
  if (drm_fd >= 0) {
    vk->drm_fd = fcntl(drm_fd, F_DUPFD_CLOEXEC, 0);
    if (vk->drm_fd < 0) {
      wlr_log_errno(WLR_ERROR, "Failed to duplicate DRM FD");
      free(vk);
      return NULL;
    }
  }

  VkApplicationInfo app_info = {
      .sType = VK_STRUCTURE_TYPE_APPLICATION_INFO,
      .pApplicationName = "umbrielfx",
      .applicationVersion = VK_MAKE_VERSION(1, 0, 0),
      .pEngineName = "umbrielfx-vk",
      .engineVersion = VK_MAKE_VERSION(1, 0, 0),
      .apiVersion = VK_API_VERSION_1_3,
  };
  VkInstanceCreateInfo inst_info = {
      .sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,
      .pApplicationInfo = &app_info,
  };
  VkResult res = vkCreateInstance(&inst_info, NULL, &vk->instance);
  if (res != VK_SUCCESS) {
    wlr_log(WLR_ERROR, "vkCreateInstance failed: %d", res);
    fx_vk_device_destroy(vk);
    return NULL;
  }

  if (!select_physical_device(vk->instance, vk->drm_fd, &vk->phdev, &vk->queue_family,
                              &vk->is_software)) {
    fx_vk_device_destroy(vk);
    return NULL;
  }

  VkPhysicalDeviceProperties props;
  vkGetPhysicalDeviceProperties(vk->phdev, &props);
  vk->min_ubo_align = props.limits.minUniformBufferOffsetAlignment;
  vkGetPhysicalDeviceMemoryProperties(vk->phdev, &vk->mem_props);

  uint32_t ext_count = 0;
  vkEnumerateDeviceExtensionProperties(vk->phdev, NULL, &ext_count, NULL);
  VkExtensionProperties* exts = calloc(ext_count, sizeof(*exts));
  if (exts) {
    vkEnumerateDeviceExtensionProperties(vk->phdev, NULL, &ext_count, exts);
  }

  const char* enabled_exts[16];
  uint32_t enabled_ext_count = 0;

  if (exts && has_device_ext(exts, ext_count, VK_KHR_EXTERNAL_MEMORY_FD_EXTENSION_NAME)) {
    enabled_exts[enabled_ext_count++] = VK_KHR_EXTERNAL_MEMORY_FD_EXTENSION_NAME;
  }
  if (exts && has_device_ext(exts, ext_count, VK_EXT_EXTERNAL_MEMORY_DMA_BUF_EXTENSION_NAME)) {
    enabled_exts[enabled_ext_count++] = VK_EXT_EXTERNAL_MEMORY_DMA_BUF_EXTENSION_NAME;
    vk->has_external_memory_dma_buf = true;
  }
  if (exts && has_device_ext(exts, ext_count, VK_EXT_IMAGE_DRM_FORMAT_MODIFIER_EXTENSION_NAME)) {
    enabled_exts[enabled_ext_count++] = VK_EXT_IMAGE_DRM_FORMAT_MODIFIER_EXTENSION_NAME;
    vk->has_drm_modifiers = true;
  }
  if (exts && has_device_ext(exts, ext_count, VK_KHR_EXTERNAL_SEMAPHORE_FD_EXTENSION_NAME)) {
    enabled_exts[enabled_ext_count++] = VK_KHR_EXTERNAL_SEMAPHORE_FD_EXTENSION_NAME;
    vk->has_external_semaphore_fd = true;
  }
  if (exts && has_device_ext(exts, ext_count, VK_EXT_PHYSICAL_DEVICE_DRM_EXTENSION_NAME)) {
    vk->has_physical_device_drm = true;
  }
  free(exts);

  VkPhysicalDeviceVulkan13Features vk13_features = {
      .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES,
      .synchronization2 = VK_TRUE,
      .dynamicRendering = VK_TRUE,
  };
  VkPhysicalDeviceVulkan12Features vk12_features = {
      .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES,
      .pNext = &vk13_features,
      .timelineSemaphore = VK_TRUE,
  };

  float queue_prio = 1.0f;
  VkDeviceQueueCreateInfo queue_info = {
      .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
      .queueFamilyIndex = vk->queue_family,
      .queueCount = 1,
      .pQueuePriorities = &queue_prio,
  };
  VkDeviceCreateInfo dev_info = {
      .sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,
      .pNext = &vk12_features,
      .queueCreateInfoCount = 1,
      .pQueueCreateInfos = &queue_info,
      .enabledExtensionCount = enabled_ext_count,
      .ppEnabledExtensionNames = enabled_exts,
  };
  res = vkCreateDevice(vk->phdev, &dev_info, NULL, &vk->dev);
  if (res != VK_SUCCESS) {
    wlr_log(WLR_ERROR, "vkCreateDevice failed: %d", res);
    fx_vk_device_destroy(vk);
    return NULL;
  }

  vkGetDeviceQueue(vk->dev, vk->queue_family, 0, &vk->queue);

  vk->procs.get_memory_fd_properties =
      (PFN_vkGetMemoryFdPropertiesKHR)vkGetDeviceProcAddr(vk->dev, "vkGetMemoryFdPropertiesKHR");
  vk->procs.import_semaphore_fd =
      (PFN_vkImportSemaphoreFdKHR)vkGetDeviceProcAddr(vk->dev, "vkImportSemaphoreFdKHR");
  vk->procs.get_semaphore_fd =
      (PFN_vkGetSemaphoreFdKHR)vkGetDeviceProcAddr(vk->dev, "vkGetSemaphoreFdKHR");
  vk->procs.get_image_drm_format_modifier_properties =
      (PFN_vkGetImageDrmFormatModifierPropertiesEXT)vkGetDeviceProcAddr(
          vk->dev, "vkGetImageDrmFormatModifierPropertiesEXT"
      );

  VkCommandPoolCreateInfo pool_info = {
      .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
      .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT,
      .queueFamilyIndex = vk->queue_family,
  };
  if (vkCreateCommandPool(vk->dev, &pool_info, NULL, &vk->cmd_pool) != VK_SUCCESS) {
    fx_vk_device_destroy(vk);
    return NULL;
  }

  VkDescriptorPoolSize pool_sizes[] = {
      {.type = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, .descriptorCount = 1024},
      {.type = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .descriptorCount = 4096},
  };
  VkDescriptorPoolCreateInfo dpool_info = {
      .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
      .flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT,
      .maxSets = 512,
      .poolSizeCount = 2,
      .pPoolSizes = pool_sizes,
  };
  if (vkCreateDescriptorPool(vk->dev, &dpool_info, NULL, &vk->desc_pool) != VK_SUCCESS) {
    fx_vk_device_destroy(vk);
    return NULL;
  }

  VkDescriptorSetLayoutBinding bindings[2 + FX_VK_MAX_SAMPLERS] = {
      {
          .binding = 0,
          .descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC,
          .descriptorCount = 1,
          .stageFlags = VK_SHADER_STAGE_VERTEX_BIT,
      },
      {
          .binding = 1,
          .descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC,
          .descriptorCount = 1,
          .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT,
      },
  };
  for (uint32_t i = 0; i < FX_VK_MAX_SAMPLERS; i++) {
    bindings[2 + i] = (VkDescriptorSetLayoutBinding){
        .binding = 2 + i,
        .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
        .descriptorCount = 1,
        .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT,
    };
  }
  VkDescriptorSetLayoutCreateInfo dsl_info = {
      .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
      .bindingCount = 2 + FX_VK_MAX_SAMPLERS,
      .pBindings = bindings,
  };
  if (vkCreateDescriptorSetLayout(vk->dev, &dsl_info, NULL, &vk->desc_layout) != VK_SUCCESS) {
    fx_vk_device_destroy(vk);
    return NULL;
  }

  VkPipelineLayoutCreateInfo pl_info = {
      .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
      .setLayoutCount = 1,
      .pSetLayouts = &vk->desc_layout,
  };
  if (vkCreatePipelineLayout(vk->dev, &pl_info, NULL, &vk->pipe_layout) != VK_SUCCESS) {
    fx_vk_device_destroy(vk);
    return NULL;
  }

  VkSamplerCreateInfo sampler_info = {
      .sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
      .magFilter = VK_FILTER_LINEAR,
      .minFilter = VK_FILTER_LINEAR,
      .mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST,
      .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
      .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
      .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
  };
  if (vkCreateSampler(vk->dev, &sampler_info, NULL, &vk->sampler_linear) != VK_SUCCESS) {
    fx_vk_device_destroy(vk);
    return NULL;
  }
  sampler_info.magFilter = VK_FILTER_NEAREST;
  sampler_info.minFilter = VK_FILTER_NEAREST;
  if (vkCreateSampler(vk->dev, &sampler_info, NULL, &vk->sampler_nearest) != VK_SUCCESS) {
    fx_vk_device_destroy(vk);
    return NULL;
  }

  query_supported_formats(vk);

  wlr_log(WLR_INFO, "Initialized Vulkan 1.3 device: %s (software=%d, drm_mods=%d)",
          props.deviceName, vk->is_software, vk->has_drm_modifiers);
  return vk;
}

void fx_vk_device_destroy(struct fx_vk_device* vk) {
  if (!vk) {
    return;
  }
  if (vk->dev != VK_NULL_HANDLE) {
    vkDeviceWaitIdle(vk->dev);
    if (vk->sampler_linear) vkDestroySampler(vk->dev, vk->sampler_linear, NULL);
    if (vk->sampler_nearest) vkDestroySampler(vk->dev, vk->sampler_nearest, NULL);
    if (vk->pipe_layout) vkDestroyPipelineLayout(vk->dev, vk->pipe_layout, NULL);
    if (vk->desc_layout) vkDestroyDescriptorSetLayout(vk->dev, vk->desc_layout, NULL);
    if (vk->desc_pool) vkDestroyDescriptorPool(vk->dev, vk->desc_pool, NULL);
    if (vk->cmd_pool) vkDestroyCommandPool(vk->dev, vk->cmd_pool, NULL);
    vkDestroyDevice(vk->dev, NULL);
  }
  if (vk->instance != VK_NULL_HANDLE) {
    vkDestroyInstance(vk->instance, NULL);
  }
  if (vk->drm_fd >= 0) {
    close(vk->drm_fd);
  }
  wlr_drm_format_set_finish(&vk->shm_formats);
  wlr_drm_format_set_finish(&vk->dmabuf_texture_formats);
  wlr_drm_format_set_finish(&vk->dmabuf_render_formats);
  free(vk);
}

bool fx_vk_create_buffer(
    struct fx_vk_device* vk, VkDeviceSize size, VkBufferUsageFlags usage,
    VkMemoryPropertyFlags properties, VkBuffer* out_buf, VkDeviceMemory* out_mem, void** out_mapped
) {
  VkBufferCreateInfo buf_info = {
      .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
      .size = size,
      .usage = usage,
      .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
  };
  if (vkCreateBuffer(vk->dev, &buf_info, NULL, out_buf) != VK_SUCCESS) {
    return false;
  }
  VkMemoryRequirements req;
  vkGetBufferMemoryRequirements(vk->dev, *out_buf, &req);
  uint32_t mem_type = fx_vk_find_memory_type(vk, req.memoryTypeBits, properties);
  if (mem_type == UINT32_MAX) {
    vkDestroyBuffer(vk->dev, *out_buf, NULL);
    *out_buf = VK_NULL_HANDLE;
    return false;
  }
  VkMemoryAllocateInfo alloc_info = {
      .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
      .allocationSize = req.size,
      .memoryTypeIndex = mem_type,
  };
  if (vkAllocateMemory(vk->dev, &alloc_info, NULL, out_mem) != VK_SUCCESS) {
    vkDestroyBuffer(vk->dev, *out_buf, NULL);
    *out_buf = VK_NULL_HANDLE;
    return false;
  }
  if (vkBindBufferMemory(vk->dev, *out_buf, *out_mem, 0) != VK_SUCCESS) {
    vkFreeMemory(vk->dev, *out_mem, NULL);
    vkDestroyBuffer(vk->dev, *out_buf, NULL);
    *out_mem = VK_NULL_HANDLE;
    *out_buf = VK_NULL_HANDLE;
    return false;
  }
  if (out_mapped) {
    if (vkMapMemory(vk->dev, *out_mem, 0, size, 0, out_mapped) != VK_SUCCESS) {
      vkFreeMemory(vk->dev, *out_mem, NULL);
      vkDestroyBuffer(vk->dev, *out_buf, NULL);
      *out_mem = VK_NULL_HANDLE;
      *out_buf = VK_NULL_HANDLE;
      return false;
    }
  }
  return true;
}

VkCommandBuffer fx_vk_begin_oneshot(struct fx_vk_device* vk) {
  VkCommandBufferAllocateInfo alloc_info = {
      .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
      .commandPool = vk->cmd_pool,
      .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
      .commandBufferCount = 1,
  };
  VkCommandBuffer cmd = VK_NULL_HANDLE;
  if (vkAllocateCommandBuffers(vk->dev, &alloc_info, &cmd) != VK_SUCCESS) {
    return VK_NULL_HANDLE;
  }
  VkCommandBufferBeginInfo begin_info = {
      .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
      .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
  };
  if (vkBeginCommandBuffer(cmd, &begin_info) != VK_SUCCESS) {
    vkFreeCommandBuffers(vk->dev, vk->cmd_pool, 1, &cmd);
    return VK_NULL_HANDLE;
  }
  return cmd;
}

bool fx_vk_end_oneshot(struct fx_vk_device* vk, VkCommandBuffer cmd) {
  if (vkEndCommandBuffer(cmd) != VK_SUCCESS) {
    vkFreeCommandBuffers(vk->dev, vk->cmd_pool, 1, &cmd);
    return false;
  }
  VkCommandBufferSubmitInfo cmd_info = {
      .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO,
      .commandBuffer = cmd,
  };
  VkSubmitInfo2 submit = {
      .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2,
      .commandBufferInfoCount = 1,
      .pCommandBufferInfos = &cmd_info,
  };
  VkFenceCreateInfo fence_info = {.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
  VkFence fence = VK_NULL_HANDLE;
  bool ok = false;
  if (vkCreateFence(vk->dev, &fence_info, NULL, &fence) == VK_SUCCESS) {
    if (vkQueueSubmit2(vk->queue, 1, &submit, fence) == VK_SUCCESS) {
      ok = (vkWaitForFences(vk->dev, 1, &fence, VK_TRUE, UINT64_MAX) == VK_SUCCESS);
    }
    vkDestroyFence(vk->dev, fence, NULL);
  }
  vkFreeCommandBuffers(vk->dev, vk->cmd_pool, 1, &cmd);
  return ok;
}

void fx_vk_cmd_transition_image(
    VkCommandBuffer cmd, VkImage image, VkImageLayout old_layout, VkImageLayout new_layout,
    VkPipelineStageFlags2 src_stage, VkAccessFlags2 src_access,
    VkPipelineStageFlags2 dst_stage, VkAccessFlags2 dst_access,
    VkImageAspectFlags aspect
) {
  if (old_layout == new_layout) {
    return;
  }
  VkImageMemoryBarrier2 barrier = {
      .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
      .srcStageMask = src_stage,
      .srcAccessMask = src_access,
      .dstStageMask = dst_stage,
      .dstAccessMask = dst_access,
      .oldLayout = old_layout,
      .newLayout = new_layout,
      .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
      .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
      .image = image,
      .subresourceRange = {
          .aspectMask = aspect,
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
