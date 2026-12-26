#include "render/vk/vk_image.h"

#include <drm_fourcc.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <wlr/util/log.h>

static VkComponentMapping swizzle_for_format(const struct fx_vk_format* fmt) {
  return (VkComponentMapping){
      .r = VK_COMPONENT_SWIZZLE_IDENTITY,
      .g = VK_COMPONENT_SWIZZLE_IDENTITY,
      .b = VK_COMPONENT_SWIZZLE_IDENTITY,
      .a = fmt->force_opaque ? VK_COMPONENT_SWIZZLE_ONE : VK_COMPONENT_SWIZZLE_IDENTITY,
  };
}

bool fx_vk_image_create_2d(
    struct fx_vk_device* vk, int width, int height, uint32_t drm_format,
    VkImageUsageFlags usage, struct fx_vk_image* out
) {
  memset(out, 0, sizeof(*out));
  const struct fx_vk_format* fmt = fx_vk_format_from_drm(drm_format);
  if (!fmt || width <= 0 || height <= 0) {
    return false;
  }

  VkImageCreateInfo img_info = {
      .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
      .imageType = VK_IMAGE_TYPE_2D,
      .format = fmt->vk_format,
      .extent = {(uint32_t)width, (uint32_t)height, 1},
      .mipLevels = 1,
      .arrayLayers = 1,
      .samples = VK_SAMPLE_COUNT_1_BIT,
      .tiling = VK_IMAGE_TILING_OPTIMAL,
      .usage = usage,
      .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
      .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
  };
  out->vk = vk;
  if (vkCreateImage(vk->dev, &img_info, NULL, &out->image) != VK_SUCCESS) {
    return false;
  }

  VkMemoryRequirements req;
  vkGetImageMemoryRequirements(vk->dev, out->image, &req);
  uint32_t mem_type = fx_vk_find_memory_type(vk, req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
  if (mem_type == UINT32_MAX) {
    mem_type = fx_vk_find_memory_type(vk, req.memoryTypeBits, 0);
  }
  if (mem_type == UINT32_MAX) {
    fx_vk_image_destroy(out);
    return false;
  }

  VkMemoryAllocateInfo alloc_info = {
      .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
      .allocationSize = req.size,
      .memoryTypeIndex = mem_type,
  };
  if (vkAllocateMemory(vk->dev, &alloc_info, NULL, &out->mem) != VK_SUCCESS ||
      vkBindImageMemory(vk->dev, out->image, out->mem, 0) != VK_SUCCESS) {
    fx_vk_image_destroy(out);
    return false;
  }

  VkImageViewCreateInfo view_info = {
      .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
      .image = out->image,
      .viewType = VK_IMAGE_VIEW_TYPE_2D,
      .format = fmt->vk_format,
      .components = swizzle_for_format(fmt),
      .subresourceRange = {
          .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
          .baseMipLevel = 0,
          .levelCount = 1,
          .baseArrayLayer = 0,
          .layerCount = 1,
      },
  };
  if (vkCreateImageView(vk->dev, &view_info, NULL, &out->view) != VK_SUCCESS) {
    fx_vk_image_destroy(out);
    return false;
  }

  out->format = fmt->vk_format;
  out->drm_format = drm_format;
  out->width = width;
  out->height = height;
  out->depth = 1;
  out->layout = VK_IMAGE_LAYOUT_UNDEFINED;
  out->owned = true;
  out->has_alpha = fmt->has_alpha;
  return true;
}

bool fx_vk_image_import_dmabuf(
    struct fx_vk_device* vk, const struct wlr_dmabuf_attributes* attribs,
    VkImageUsageFlags usage, struct fx_vk_image* out
) {
  memset(out, 0, sizeof(*out));
  const struct fx_vk_format* fmt = fx_vk_format_from_drm(attribs->format);
  if (!fmt || attribs->n_planes < 1 || attribs->n_planes > 4 ||
      attribs->width <= 0 || attribs->height <= 0) {
    return false;
  }
  if (!vk->has_external_memory_dma_buf || !vk->procs.get_memory_fd_properties) {
    return false;
  }

  bool use_modifier = vk->has_drm_modifiers && attribs->modifier != DRM_FORMAT_MOD_INVALID;
  if (use_modifier) {
    VkDrmFormatModifierPropertiesListEXT mod_list = {
        .sType = VK_STRUCTURE_TYPE_DRM_FORMAT_MODIFIER_PROPERTIES_LIST_EXT,
    };
    VkFormatProperties2 fmt_props2 = {
        .sType = VK_STRUCTURE_TYPE_FORMAT_PROPERTIES_2,
        .pNext = &mod_list,
    };
    vkGetPhysicalDeviceFormatProperties2(vk->phdev, fmt->vk_format, &fmt_props2);
    if (mod_list.drmFormatModifierCount == 0) {
      return false;
    }
    VkDrmFormatModifierPropertiesEXT* mods = calloc(mod_list.drmFormatModifierCount, sizeof(*mods));
    if (!mods) {
      return false;
    }
    mod_list.pDrmFormatModifierProperties = mods;
    vkGetPhysicalDeviceFormatProperties2(vk->phdev, fmt->vk_format, &fmt_props2);

    bool mod_matched = false;
    for (uint32_t m = 0; m < mod_list.drmFormatModifierCount; m++) {
      if (mods[m].drmFormatModifier == attribs->modifier) {
        mod_matched = (mods[m].drmFormatModifierPlaneCount == (uint32_t)attribs->n_planes);
        break;
      }
    }
    free(mods);
    if (!mod_matched) {
      return false;
    }
  } else if (attribs->n_planes != 1) {
    return false;
  }

  bool disjoint = false;
  if (attribs->n_planes > 1) {
    struct stat st0;
    if (fstat(attribs->fd[0], &st0) != 0) {
      return false;
    }
    for (int i = 1; i < attribs->n_planes; i++) {
      struct stat sti;
      if (fstat(attribs->fd[i], &sti) != 0) {
        return false;
      }
      if (sti.st_dev != st0.st_dev || sti.st_ino != st0.st_ino) {
        disjoint = true;
        break;
      }
    }
  }

  VkSubresourceLayout plane_layouts[4] = {0};
  for (int i = 0; i < attribs->n_planes; i++) {
    plane_layouts[i].offset = attribs->offset[i];
    plane_layouts[i].rowPitch = attribs->stride[i];
  }

  VkImageDrmFormatModifierExplicitCreateInfoEXT mod_info = {
      .sType = VK_STRUCTURE_TYPE_IMAGE_DRM_FORMAT_MODIFIER_EXPLICIT_CREATE_INFO_EXT,
      .drmFormatModifier = attribs->modifier,
      .drmFormatModifierPlaneCount = (uint32_t)attribs->n_planes,
      .pPlaneLayouts = plane_layouts,
  };
  VkExternalMemoryImageCreateInfo ext_img_info = {
      .sType = VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO,
      .pNext = use_modifier ? &mod_info : NULL,
      .handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT,
  };
  VkImageCreateInfo img_info = {
      .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
      .pNext = &ext_img_info,
      .flags = disjoint ? VK_IMAGE_CREATE_DISJOINT_BIT : 0,
      .imageType = VK_IMAGE_TYPE_2D,
      .format = fmt->vk_format,
      .extent = {(uint32_t)attribs->width, (uint32_t)attribs->height, 1},
      .mipLevels = 1,
      .arrayLayers = 1,
      .samples = VK_SAMPLE_COUNT_1_BIT,
      .tiling = use_modifier ? VK_IMAGE_TILING_DRM_FORMAT_MODIFIER_EXT : VK_IMAGE_TILING_LINEAR,
      .usage = usage,
      .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
      .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
  };

  out->vk = vk;
  if (vkCreateImage(vk->dev, &img_info, NULL, &out->image) != VK_SUCCESS) {
    return false;
  }

  if (!use_modifier) {
    VkImageSubresource subres = {
        .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
        .mipLevel = 0,
        .arrayLayer = 0,
    };
    VkSubresourceLayout layout = {0};
    vkGetImageSubresourceLayout(vk->dev, out->image, &subres, &layout);
    if (layout.rowPitch != attribs->stride[0] || layout.offset != attribs->offset[0]) {
      wlr_log(WLR_DEBUG,
              "Linear DMA-BUF layout mismatch: dmabuf(offset=%u, stride=%u) != vk(offset=%llu, rowPitch=%llu)",
              attribs->offset[0], attribs->stride[0],
              (unsigned long long)layout.offset, (unsigned long long)layout.rowPitch);
      fx_vk_image_destroy(out);
      return false;
    }
  }

  if (disjoint) {
    static const VkImageAspectFlagBits plane_aspects[4] = {
        VK_IMAGE_ASPECT_MEMORY_PLANE_0_BIT_EXT,
        VK_IMAGE_ASPECT_MEMORY_PLANE_1_BIT_EXT,
        VK_IMAGE_ASPECT_MEMORY_PLANE_2_BIT_EXT,
        VK_IMAGE_ASPECT_MEMORY_PLANE_3_BIT_EXT,
    };
    VkBindImagePlaneMemoryInfo plane_binds[4] = {0};
    VkBindImageMemoryInfo bind_infos[4] = {0};

    for (int i = 0; i < attribs->n_planes; i++) {
      int dup_fd = fcntl(attribs->fd[i], F_DUPFD_CLOEXEC, 0);
      if (dup_fd < 0) {
        fx_vk_image_destroy(out);
        return false;
      }

      VkMemoryFdPropertiesKHR fd_props = {
          .sType = VK_STRUCTURE_TYPE_MEMORY_FD_PROPERTIES_KHR,
      };
      if (vk->procs.get_memory_fd_properties(
              vk->dev, VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT, dup_fd, &fd_props) != VK_SUCCESS) {
        close(dup_fd);
        fx_vk_image_destroy(out);
        return false;
      }

      VkImagePlaneMemoryRequirementsInfo plane_req = {
          .sType = VK_STRUCTURE_TYPE_IMAGE_PLANE_MEMORY_REQUIREMENTS_INFO,
          .planeAspect = plane_aspects[i],
      };
      VkImageMemoryRequirementsInfo2 req_info = {
          .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_REQUIREMENTS_INFO_2,
          .pNext = &plane_req,
          .image = out->image,
      };
      VkMemoryRequirements2 req2 = {
          .sType = VK_STRUCTURE_TYPE_MEMORY_REQUIREMENTS_2,
      };
      vkGetImageMemoryRequirements2(vk->dev, &req_info, &req2);

      uint32_t mem_type =
          fx_vk_find_memory_type(vk, req2.memoryRequirements.memoryTypeBits & fd_props.memoryTypeBits, 0);
      if (mem_type == UINT32_MAX) {
        close(dup_fd);
        fx_vk_image_destroy(out);
        return false;
      }

      VkImportMemoryFdInfoKHR import_info = {
          .sType = VK_STRUCTURE_TYPE_IMPORT_MEMORY_FD_INFO_KHR,
          .handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT,
          .fd = dup_fd,
      };
      VkMemoryAllocateInfo alloc_info = {
          .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
          .pNext = &import_info,
          .allocationSize = req2.memoryRequirements.size,
          .memoryTypeIndex = mem_type,
      };
      if (vkAllocateMemory(vk->dev, &alloc_info, NULL, &out->plane_mems[i]) != VK_SUCCESS) {
        close(dup_fd);
        fx_vk_image_destroy(out);
        return false;
      }

      plane_binds[i] = (VkBindImagePlaneMemoryInfo){
          .sType = VK_STRUCTURE_TYPE_BIND_IMAGE_PLANE_MEMORY_INFO,
          .planeAspect = plane_aspects[i],
      };
      bind_infos[i] = (VkBindImageMemoryInfo){
          .sType = VK_STRUCTURE_TYPE_BIND_IMAGE_MEMORY_INFO,
          .pNext = &plane_binds[i],
          .image = out->image,
          .memory = out->plane_mems[i],
          .memoryOffset = 0,
      };
    }

    if (vkBindImageMemory2(vk->dev, (uint32_t)attribs->n_planes, bind_infos) != VK_SUCCESS) {
      fx_vk_image_destroy(out);
      return false;
    }
  } else {
    int dup_fd = fcntl(attribs->fd[0], F_DUPFD_CLOEXEC, 0);
    if (dup_fd < 0) {
      fx_vk_image_destroy(out);
      return false;
    }

    VkMemoryFdPropertiesKHR fd_props = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_FD_PROPERTIES_KHR,
    };
    if (vk->procs.get_memory_fd_properties(
            vk->dev, VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT, dup_fd, &fd_props) != VK_SUCCESS) {
      close(dup_fd);
      fx_vk_image_destroy(out);
      return false;
    }

    VkMemoryRequirements req;
    vkGetImageMemoryRequirements(vk->dev, out->image, &req);
    uint32_t mem_type = fx_vk_find_memory_type(vk, req.memoryTypeBits & fd_props.memoryTypeBits, 0);
    if (mem_type == UINT32_MAX) {
      close(dup_fd);
      fx_vk_image_destroy(out);
      return false;
    }

    VkMemoryDedicatedAllocateInfo ded_info = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO,
        .image = out->image,
    };
    VkImportMemoryFdInfoKHR import_info = {
        .sType = VK_STRUCTURE_TYPE_IMPORT_MEMORY_FD_INFO_KHR,
        .pNext = &ded_info,
        .handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT,
        .fd = dup_fd,
    };
    VkMemoryAllocateInfo alloc_info = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
        .pNext = &import_info,
        .allocationSize = req.size,
        .memoryTypeIndex = mem_type,
    };
    if (vkAllocateMemory(vk->dev, &alloc_info, NULL, &out->mem) != VK_SUCCESS) {
      close(dup_fd);
      fx_vk_image_destroy(out);
      return false;
    }
    // Ownership of dup_fd transferred to Vulkan on vkAllocateMemory success.

    if (vkBindImageMemory(vk->dev, out->image, out->mem, 0) != VK_SUCCESS) {
      fx_vk_image_destroy(out);
      return false;
    }
  }

  VkImageViewCreateInfo view_info = {
      .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
      .image = out->image,
      .viewType = VK_IMAGE_VIEW_TYPE_2D,
      .format = fmt->vk_format,
      .components = swizzle_for_format(fmt),
      .subresourceRange = {
          .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
          .baseMipLevel = 0,
          .levelCount = 1,
          .baseArrayLayer = 0,
          .layerCount = 1,
      },
  };
  if (vkCreateImageView(vk->dev, &view_info, NULL, &out->view) != VK_SUCCESS) {
    fx_vk_image_destroy(out);
    return false;
  }

  out->format = fmt->vk_format;
  out->drm_format = attribs->format;
  out->width = attribs->width;
  out->height = attribs->height;
  out->depth = 1;
  out->layout = VK_IMAGE_LAYOUT_GENERAL;
  out->owned = false;
  out->has_alpha = fmt->has_alpha;
  return true;
}

bool fx_vk_image_upload_shm(
    struct fx_vk_image* img, const void* data, uint32_t stride,
    int dst_x, int dst_y, int width, int height
) {
  const struct fx_vk_format* fmt = fx_vk_format_from_drm(img->drm_format);
  if (!fmt || width <= 0 || height <= 0) {
    return false;
  }
  uint32_t row_bytes = (uint32_t)width * fmt->bytes_per_pixel;
  VkDeviceSize buf_size = (VkDeviceSize)row_bytes * (VkDeviceSize)height;

  VkBuffer staging = VK_NULL_HANDLE;
  VkDeviceMemory staging_mem = VK_NULL_HANDLE;
  void* mapped = NULL;
  if (!fx_vk_create_buffer(
          img->vk, buf_size, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
          VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
          &staging, &staging_mem, &mapped)) {
    return false;
  }

  const uint8_t* src_bytes = data;
  uint8_t* dst_bytes = mapped;
  for (int y = 0; y < height; y++) {
    memcpy(dst_bytes + (size_t)y * row_bytes, src_bytes + (size_t)y * stride, row_bytes);
  }
  vkUnmapMemory(img->vk->dev, staging_mem);

  VkCommandBuffer cmd = fx_vk_begin_oneshot(img->vk);
  if (cmd == VK_NULL_HANDLE) {
    vkFreeMemory(img->vk->dev, staging_mem, NULL);
    vkDestroyBuffer(img->vk->dev, staging, NULL);
    return false;
  }

  fx_vk_image_transition(
      img, cmd, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
      VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, 0,
      VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT
  );

  VkBufferImageCopy region = {
      .bufferOffset = 0,
      .bufferRowLength = 0,
      .bufferImageHeight = 0,
      .imageSubresource = {
          .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
          .mipLevel = 0,
          .baseArrayLayer = 0,
          .layerCount = 1,
      },
      .imageOffset = {dst_x, dst_y, 0},
      .imageExtent = {(uint32_t)width, (uint32_t)height, 1},
  };
  vkCmdCopyBufferToImage(cmd, staging, img->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);

  fx_vk_image_transition(
      img, cmd, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
      VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
      VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT
  );

  bool ok = fx_vk_end_oneshot(img->vk, cmd);
  vkFreeMemory(img->vk->dev, staging_mem, NULL);
  vkDestroyBuffer(img->vk->dev, staging, NULL);
  return ok;
}

bool fx_vk_image_readback(
    struct fx_vk_image* img, void* dst, uint32_t dst_stride,
    int src_x, int src_y, int width, int height
) {
  const struct fx_vk_format* fmt = fx_vk_format_from_drm(img->drm_format);
  if (!fmt || width <= 0 || height <= 0) {
    return false;
  }
  uint32_t row_bytes = (uint32_t)width * fmt->bytes_per_pixel;
  VkDeviceSize buf_size = (VkDeviceSize)row_bytes * (VkDeviceSize)height;

  VkBuffer staging = VK_NULL_HANDLE;
  VkDeviceMemory staging_mem = VK_NULL_HANDLE;
  void* mapped = NULL;
  if (!fx_vk_create_buffer(
          img->vk, buf_size, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
          VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
          &staging, &staging_mem, &mapped)) {
    return false;
  }

  VkCommandBuffer cmd = fx_vk_begin_oneshot(img->vk);
  if (cmd == VK_NULL_HANDLE) {
    vkFreeMemory(img->vk->dev, staging_mem, NULL);
    vkDestroyBuffer(img->vk->dev, staging, NULL);
    return false;
  }

  VkImageLayout prev_layout = img->layout;
  fx_vk_image_transition(
      img, cmd, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
      VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_WRITE_BIT,
      VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_READ_BIT
  );

  VkBufferImageCopy region = {
      .imageSubresource = {
          .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
          .mipLevel = 0,
          .baseArrayLayer = 0,
          .layerCount = 1,
      },
      .imageOffset = {src_x, src_y, 0},
      .imageExtent = {(uint32_t)width, (uint32_t)height, 1},
  };
  vkCmdCopyImageToBuffer(cmd, img->image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, staging, 1, &region);

  if (prev_layout != VK_IMAGE_LAYOUT_UNDEFINED) {
    fx_vk_image_transition(
        img, cmd, prev_layout,
        VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_READ_BIT,
        VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT
    );
  }

  bool ok = fx_vk_end_oneshot(img->vk, cmd);
  if (ok) {
    const uint8_t* src_bytes = mapped;
    uint8_t* dst_bytes = dst;
    for (int y = 0; y < height; y++) {
      memcpy(dst_bytes + (size_t)y * dst_stride, src_bytes + (size_t)y * row_bytes, row_bytes);
    }
  }
  vkUnmapMemory(img->vk->dev, staging_mem);
  vkFreeMemory(img->vk->dev, staging_mem, NULL);
  vkDestroyBuffer(img->vk->dev, staging, NULL);
  return ok;
}

static uint16_t float_to_fp16(float value) {
  uint32_t bits = 0;
  memcpy(&bits, &value, sizeof(bits));
  uint32_t sign = (bits >> 16) & 0x8000u;
  int32_t exp = (int32_t)((bits >> 23) & 0xffu) - 127 + 15;
  uint32_t mant = bits & 0x7fffffu;

  if (exp <= 0) {
    if (exp < -10) {
      return (uint16_t)sign;
    }
    mant = (mant | 0x800000u) >> (1 - exp);
    return (uint16_t)(sign | ((mant + 0x1000u) >> 13));
  }
  if (exp >= 31) {
    if (exp == 143 && mant != 0) {
      return (uint16_t)(sign | 0x7e00u | (mant >> 13));
    }
    return (uint16_t)(sign | 0x7c00u);
  }
  return (uint16_t)(sign | ((uint32_t)exp << 10) | ((mant + 0x1000u) >> 13));
}

static VkFormat choose_lut_format(struct fx_vk_device* vk) {
  VkFormatProperties fp = {0};
  vkGetPhysicalDeviceFormatProperties(vk->phdev, VK_FORMAT_R32G32B32A32_SFLOAT, &fp);
  if ((fp.optimalTilingFeatures & VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT) != 0) {
    return VK_FORMAT_R32G32B32A32_SFLOAT;
  }
  vkGetPhysicalDeviceFormatProperties(vk->phdev, VK_FORMAT_R16G16B16A16_SFLOAT, &fp);
  if ((fp.optimalTilingFeatures & VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT) != 0) {
    return VK_FORMAT_R16G16B16A16_SFLOAT;
  }
  return VK_FORMAT_UNDEFINED;
}

static void pack_lut_rgba(VkFormat fmt, void* mapped, const float* rgb_data, size_t texels) {
  if (fmt == VK_FORMAT_R16G16B16A16_SFLOAT) {
    uint16_t* dst = mapped;
    const uint16_t one = float_to_fp16(1.0f);
    for (size_t i = 0; i < texels; i++) {
      dst[i * 4 + 0] = float_to_fp16(rgb_data[i * 3 + 0]);
      dst[i * 4 + 1] = float_to_fp16(rgb_data[i * 3 + 1]);
      dst[i * 4 + 2] = float_to_fp16(rgb_data[i * 3 + 2]);
      dst[i * 4 + 3] = one;
    }
  } else {
    float* dst = mapped;
    for (size_t i = 0; i < texels; i++) {
      dst[i * 4 + 0] = rgb_data[i * 3 + 0];
      dst[i * 4 + 1] = rgb_data[i * 3 + 1];
      dst[i * 4 + 2] = rgb_data[i * 3 + 2];
      dst[i * 4 + 3] = 1.0f;
    }
  }
}

bool fx_vk_image_create_lut_3d(
    struct fx_vk_device* vk, uint32_t dim, const float* rgb_data, struct fx_vk_image* out
) {
  memset(out, 0, sizeof(*out));
  if (dim == 0 || !rgb_data) {
    return false;
  }
  VkFormat lut_fmt = choose_lut_format(vk);
  if (lut_fmt == VK_FORMAT_UNDEFINED) {
    return false;
  }

  VkImageCreateInfo img_info = {
      .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
      .imageType = VK_IMAGE_TYPE_3D,
      .format = lut_fmt,
      .extent = {dim, dim, dim},
      .mipLevels = 1,
      .arrayLayers = 1,
      .samples = VK_SAMPLE_COUNT_1_BIT,
      .tiling = VK_IMAGE_TILING_OPTIMAL,
      .usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
      .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
      .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
  };
  out->vk = vk;
  if (vkCreateImage(vk->dev, &img_info, NULL, &out->image) != VK_SUCCESS) {
    return false;
  }

  VkMemoryRequirements req;
  vkGetImageMemoryRequirements(vk->dev, out->image, &req);
  uint32_t mem_type = fx_vk_find_memory_type(vk, req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
  if (mem_type == UINT32_MAX) {
    mem_type = fx_vk_find_memory_type(vk, req.memoryTypeBits, 0);
  }
  if (mem_type == UINT32_MAX) {
    fx_vk_image_destroy(out);
    return false;
  }
  VkMemoryAllocateInfo alloc_info = {
      .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
      .allocationSize = req.size,
      .memoryTypeIndex = mem_type,
  };
  if (vkAllocateMemory(vk->dev, &alloc_info, NULL, &out->mem) != VK_SUCCESS ||
      vkBindImageMemory(vk->dev, out->image, out->mem, 0) != VK_SUCCESS) {
    fx_vk_image_destroy(out);
    return false;
  }

  VkImageViewCreateInfo view_info = {
      .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
      .image = out->image,
      .viewType = VK_IMAGE_VIEW_TYPE_3D,
      .format = lut_fmt,
      .subresourceRange = {
          .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
          .baseMipLevel = 0,
          .levelCount = 1,
          .baseArrayLayer = 0,
          .layerCount = 1,
      },
  };
  if (vkCreateImageView(vk->dev, &view_info, NULL, &out->view) != VK_SUCCESS) {
    fx_vk_image_destroy(out);
    return false;
  }

  size_t texels = (size_t)dim * dim * dim;
  size_t bpp = (lut_fmt == VK_FORMAT_R16G16B16A16_SFLOAT) ? (4 * sizeof(uint16_t)) : (4 * sizeof(float));
  VkDeviceSize buf_size = texels * bpp;
  VkBuffer staging = VK_NULL_HANDLE;
  VkDeviceMemory staging_mem = VK_NULL_HANDLE;
  void* mapped = NULL;
  if (!fx_vk_create_buffer(
          vk, buf_size, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
          VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
          &staging, &staging_mem, &mapped)) {
    fx_vk_image_destroy(out);
    return false;
  }

  pack_lut_rgba(lut_fmt, mapped, rgb_data, texels);
  vkUnmapMemory(vk->dev, staging_mem);

  VkCommandBuffer cmd = fx_vk_begin_oneshot(vk);
  if (cmd == VK_NULL_HANDLE) {
    vkFreeMemory(vk->dev, staging_mem, NULL);
    vkDestroyBuffer(vk->dev, staging, NULL);
    fx_vk_image_destroy(out);
    return false;
  }

  out->layout = VK_IMAGE_LAYOUT_UNDEFINED;
  fx_vk_image_transition(
      out, cmd, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
      VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, 0,
      VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT
  );
  VkBufferImageCopy region = {
      .imageSubresource = {.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT, .layerCount = 1},
      .imageExtent = {dim, dim, dim},
  };
  vkCmdCopyBufferToImage(cmd, staging, out->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
  fx_vk_image_transition(
      out, cmd, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
      VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
      VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT
  );

  bool ok = fx_vk_end_oneshot(vk, cmd);
  vkFreeMemory(vk->dev, staging_mem, NULL);
  vkDestroyBuffer(vk->dev, staging, NULL);
  if (!ok) {
    fx_vk_image_destroy(out);
    return false;
  }

  out->format = lut_fmt;
  out->width = (int)dim;
  out->height = (int)dim;
  out->depth = (int)dim;
  out->owned = true;
  return true;
}

bool fx_vk_image_create_lut_1d(
    struct fx_vk_device* vk, uint32_t len, const float* rgb_data, struct fx_vk_image* out
) {
  memset(out, 0, sizeof(*out));
  if (len == 0 || !rgb_data) {
    return false;
  }
  VkFormat lut_fmt = choose_lut_format(vk);
  if (lut_fmt == VK_FORMAT_UNDEFINED) {
    return false;
  }
  VkImageCreateInfo img_info = {
      .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
      .imageType = VK_IMAGE_TYPE_2D,
      .format = lut_fmt,
      .extent = {len, 1, 1},
      .mipLevels = 1,
      .arrayLayers = 1,
      .samples = VK_SAMPLE_COUNT_1_BIT,
      .tiling = VK_IMAGE_TILING_OPTIMAL,
      .usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
      .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
      .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
  };
  out->vk = vk;
  if (vkCreateImage(vk->dev, &img_info, NULL, &out->image) != VK_SUCCESS) {
    return false;
  }

  VkMemoryRequirements req;
  vkGetImageMemoryRequirements(vk->dev, out->image, &req);
  uint32_t mem_type = fx_vk_find_memory_type(vk, req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
  if (mem_type == UINT32_MAX) {
    mem_type = fx_vk_find_memory_type(vk, req.memoryTypeBits, 0);
  }
  if (mem_type == UINT32_MAX) {
    fx_vk_image_destroy(out);
    return false;
  }
  VkMemoryAllocateInfo alloc_info = {
      .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
      .allocationSize = req.size,
      .memoryTypeIndex = mem_type,
  };
  if (vkAllocateMemory(vk->dev, &alloc_info, NULL, &out->mem) != VK_SUCCESS ||
      vkBindImageMemory(vk->dev, out->image, out->mem, 0) != VK_SUCCESS) {
    fx_vk_image_destroy(out);
    return false;
  }

  VkImageViewCreateInfo view_info = {
      .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
      .image = out->image,
      .viewType = VK_IMAGE_VIEW_TYPE_2D,
      .format = lut_fmt,
      .subresourceRange = {.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT, .levelCount = 1, .layerCount = 1},
  };
  if (vkCreateImageView(vk->dev, &view_info, NULL, &out->view) != VK_SUCCESS) {
    fx_vk_image_destroy(out);
    return false;
  }

  size_t bpp = (lut_fmt == VK_FORMAT_R16G16B16A16_SFLOAT) ? (4 * sizeof(uint16_t)) : (4 * sizeof(float));
  VkDeviceSize buf_size = (VkDeviceSize)len * bpp;
  VkBuffer staging = VK_NULL_HANDLE;
  VkDeviceMemory staging_mem = VK_NULL_HANDLE;
  void* mapped = NULL;
  if (!fx_vk_create_buffer(
          vk, buf_size, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
          VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
          &staging, &staging_mem, &mapped)) {
    fx_vk_image_destroy(out);
    return false;
  }
  pack_lut_rgba(lut_fmt, mapped, rgb_data, len);
  vkUnmapMemory(vk->dev, staging_mem);

  VkCommandBuffer cmd = fx_vk_begin_oneshot(vk);
  if (cmd == VK_NULL_HANDLE) {
    vkFreeMemory(vk->dev, staging_mem, NULL);
    vkDestroyBuffer(vk->dev, staging, NULL);
    fx_vk_image_destroy(out);
    return false;
  }
  out->layout = VK_IMAGE_LAYOUT_UNDEFINED;
  fx_vk_image_transition(
      out, cmd, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
      VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, 0,
      VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT
  );
  VkBufferImageCopy region = {
      .imageSubresource = {.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT, .layerCount = 1},
      .imageExtent = {len, 1, 1},
  };
  vkCmdCopyBufferToImage(cmd, staging, out->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
  fx_vk_image_transition(
      out, cmd, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
      VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
      VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT
  );
  bool ok = fx_vk_end_oneshot(vk, cmd);
  vkFreeMemory(vk->dev, staging_mem, NULL);
  vkDestroyBuffer(vk->dev, staging, NULL);
  if (!ok) {
    fx_vk_image_destroy(out);
    return false;
  }
  out->format = lut_fmt;
  out->width = (int)len;
  out->height = 1;
  out->depth = 1;
  out->owned = true;
  return true;
}

void fx_vk_image_destroy(struct fx_vk_image* img) {
  if (!img || !img->vk || img->vk->dev == VK_NULL_HANDLE) {
    return;
  }
  if (img->view) vkDestroyImageView(img->vk->dev, img->view, NULL);
  if (img->image) vkDestroyImage(img->vk->dev, img->image, NULL);
  if (img->mem) vkFreeMemory(img->vk->dev, img->mem, NULL);
  for (uint32_t i = 0; i < 4; i++) {
    if (img->plane_mems[i]) {
      vkFreeMemory(img->vk->dev, img->plane_mems[i], NULL);
      img->plane_mems[i] = VK_NULL_HANDLE;
    }
  }
  img->view = VK_NULL_HANDLE;
  img->image = VK_NULL_HANDLE;
  img->mem = VK_NULL_HANDLE;
}

void fx_vk_image_transition(
    struct fx_vk_image* img, VkCommandBuffer cmd, VkImageLayout new_layout,
    VkPipelineStageFlags2 src_stage, VkAccessFlags2 src_access,
    VkPipelineStageFlags2 dst_stage, VkAccessFlags2 dst_access
) {
  fx_vk_cmd_transition_image(
      cmd, img->image, img->layout, new_layout, src_stage, src_access, dst_stage, dst_access,
      VK_IMAGE_ASPECT_COLOR_BIT
  );
  img->layout = new_layout;
}
