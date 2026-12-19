#define X(name) Global PFN_##name name = 0;
VK_CORE_FUNCTIONS
VK_EXTENSION_FUNCTIONS
#undef X

Global GFX_State                     *gfx_state                 = 0;
Global PFN_vkCmdPushDescriptorSetKHR  vkCmdPushDescriptorSetKHR = 0;

VKAPI_ATTR VkBool32 VKAPI_CALL debug_report_callback(VkDebugReportFlagsEXT      flags,
                                                     VkDebugReportObjectTypeEXT object_type,
                                                     uint64_t                   object,
                                                     size_t                     location,
                                                     int32_t                    message_code,
                                                     const char                *layer_prefix,
                                                     const char                *message,
                                                     void                      *user_data)
{
  printf("%s - %s\n", layer_prefix, message);
  return VK_FALSE;
}

Internal VkDeviceMemory gfx_vk_allocate_memory(VkMemoryRequirements  memory_requirements, VkMemoryPropertyFlags required_properties)
{
  VkDeviceMemory                   memory         =  VK_NULL_HANDLE;
  VkPhysicalDeviceMemoryProperties mem_properties =  {0};

  vkGetPhysicalDeviceMemoryProperties(gfx_state->physical_device, &mem_properties);

  for (I1 i = 0; i < mem_properties.memoryTypeCount; i++)
  {
    if ((memory_requirements.memoryTypeBits & (1u << i))
        &&
        (mem_properties.memoryTypes[i].propertyFlags & required_properties) == required_properties)
    {
      VkMemoryAllocateInfo alloc_info = {
        .sType            =  VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
        .allocationSize   =  memory_requirements.size,
        .memoryTypeIndex  =  i,
      };
      VkDeviceMemory allocated_memory = VK_NULL_HANDLE;

      if (vkAllocateMemory(gfx_state->device, &alloc_info, 0, &allocated_memory) == VK_SUCCESS)
      {
        memory = allocated_memory;
      }

      break;
    }
  }

  return memory;
}

Internal void gfx_vk_destroy_buffer(GFX_VK_Buffer buffer);

Internal GFX_VK_Buffer gfx_vk_create_buffer(VkDeviceSize          size,
                                            VkBufferUsageFlags    usage,
                                            VkMemoryPropertyFlags memory_properties)
{
  GFX_VK_Buffer         buffer               =  {.size = size};
  VkMemoryRequirements  memory_requirements  =  {0};
  VkBufferCreateInfo    buffer_ci            =  {
    .sType        =  VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
    .size         =  size,
    .usage        =  usage,
    .sharingMode  =  VK_SHARING_MODE_EXCLUSIVE,
  };

  vkCreateBuffer(gfx_state->device, &buffer_ci, 0, &buffer.buffer);
  vkGetBufferMemoryRequirements(gfx_state->device, buffer.buffer, &memory_requirements);

  buffer.memory = gfx_vk_allocate_memory(memory_requirements, memory_properties);

  if (buffer.buffer != VK_NULL_HANDLE && buffer.memory != VK_NULL_HANDLE)
  {
    vkBindBufferMemory(gfx_state->device, buffer.buffer, buffer.memory, 0);
  }

  return buffer;
}

Internal GFX_VK_Buffer gfx_vk_create_mapped_buffer(VkDeviceSize size, VkBufferUsageFlags usage)
{
  GFX_VK_Buffer buffer = gfx_vk_create_buffer(size, usage, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);

  if (buffer.memory != VK_NULL_HANDLE)
  {
    vkMapMemory(gfx_state->device, buffer.memory, 0, size, 0, &buffer.ptr);
  }

  return buffer;
}

Internal void gfx_vk_destroy_buffer(GFX_VK_Buffer buffer)
{
  if (buffer.ptr != 0 && buffer.memory != VK_NULL_HANDLE)
  {
    vkUnmapMemory(gfx_state->device, buffer.memory);
  }

  if (buffer.buffer != VK_NULL_HANDLE)
  {
    vkDestroyBuffer(gfx_state->device, buffer.buffer, 0);
  }

  if (buffer.memory != VK_NULL_HANDLE)
  {
    vkFreeMemory(gfx_state->device, buffer.memory, 0);
  }
}

Internal VkCommandBuffer gfx_vk_immediate_begin(void)
{
  VkCommandBuffer             cmd             =  VK_NULL_HANDLE;
  VkCommandBufferAllocateInfo cmd_alloc_info  =  {
    .sType               =  VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
    .commandPool         =  gfx_state->upload_command_pool,
    .level               =  VK_COMMAND_BUFFER_LEVEL_PRIMARY,
    .commandBufferCount  =  1,
  };

  vkAllocateCommandBuffers(gfx_state->device, &cmd_alloc_info, &cmd);

  if (cmd != VK_NULL_HANDLE)
  {
    VkCommandBufferBeginInfo begin_info = {
      .sType  =  VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
      .flags  =  VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
    };

    vkBeginCommandBuffer(cmd, &begin_info);
  }

  return cmd;
}

Internal void gfx_vk_immediate_end(VkCommandBuffer cmd)
{
  if (cmd != VK_NULL_HANDLE)
  {
    VkResult result = vkEndCommandBuffer(cmd);

    if (result == VK_SUCCESS)
    {
      VkSubmitInfo submit = {
        .sType               =  VK_STRUCTURE_TYPE_SUBMIT_INFO,
        .commandBufferCount  =  1,
        .pCommandBuffers     =  &cmd,
      };

      vkQueueSubmit(gfx_state->queue, 1, &submit, VK_NULL_HANDLE);
      vkQueueWaitIdle(gfx_state->queue);
    }

    if (result != VK_ERROR_DEVICE_LOST)
    {
      vkResetCommandPool(gfx_state->device, gfx_state->upload_command_pool, 0);
    }
  }
}

Internal void gfx_vk_create_shader_stages(Arena                          *arena,
                                          String8                         paths[2],
                                          VkShaderModule                  modules[2],
                                          VkPipelineShaderStageCreateInfo stages[2])
{
  VkShaderStageFlagBits stage_flags[] = {
    VK_SHADER_STAGE_VERTEX_BIT,
    VK_SHADER_STAGE_FRAGMENT_BIT,
  };

  for (L1 i = 0; i < ArrayCount(stage_flags); i += 1)
  {
    String8 code = os_data_from_file_path(arena, paths[i]);

    modules[i] = VK_NULL_HANDLE;

    VkShaderModuleCreateInfo shader_ci = {
      .sType     =  VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
      .codeSize  =  code.len,
      .pCode     =  (const uint32_t *)code.str,
    };

    VkResult result = vkCreateShaderModule(gfx_state->device, &shader_ci, 0, &modules[i]);

    stages[i] = (VkPipelineShaderStageCreateInfo){
      .sType   =  VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
      .stage   =  stage_flags[i],
      .module  =  modules[i],
      .pName   =  "main",
    };
  }
}

Internal void gfx_vk_destroy_shader_modules(VkShaderModule modules[2])
{
  for (L1 i = 0; i < 2; i += 1)
  {
    if (modules[i] != VK_NULL_HANDLE)
    {
      vkDestroyShaderModule(gfx_state->device, modules[i], 0);
    }
  }
}

Internal VkImageView gfx_vk_create_image_view(VkImage image, VkFormat format, VkImageAspectFlags aspect_mask)
{
  VkImageView           image_view  =  VK_NULL_HANDLE;
  VkImageViewCreateInfo view_ci     =  {
    .sType             =  VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
    .image             =  image,
    .viewType          =  VK_IMAGE_VIEW_TYPE_2D,
    .format            =  format,
    .subresourceRange  =  {
      .aspectMask      =  aspect_mask,
      .baseMipLevel    =  0,
      .levelCount      =  1,
      .baseArrayLayer  =  0,
      .layerCount      =  1,
    },
  };

  vkCreateImageView(gfx_state->device, &view_ci, 0, &image_view);

  return image_view;
}

Internal GFX_VK_Image gfx_vk_create_image(VkImageCreateInfo    *image_ci,
                                          VkImageAspectFlags    aspect_mask,
                                          VkMemoryPropertyFlags memory_properties)
{
  GFX_VK_Image         image                =  {0};
  VkMemoryRequirements memory_requirements  =  {0};

  vkCreateImage(gfx_state->device, image_ci, 0, &image.image);

  if (image.image != VK_NULL_HANDLE)
  {
    vkGetImageMemoryRequirements(gfx_state->device, image.image, &memory_requirements);

    image.memory = gfx_vk_allocate_memory(memory_requirements, memory_properties);
  }

  if (image.memory != VK_NULL_HANDLE)
  {
    VkResult result = vkBindImageMemory(gfx_state->device, image.image, image.memory, 0);

    if (result == VK_SUCCESS)
    {
      image.view = gfx_vk_create_image_view(image.image, image_ci->format, aspect_mask);
    }
  }

  return image;
}

Internal void gfx_vk_destroy_image(GFX_VK_Image image)
{
  if (image.view != VK_NULL_HANDLE)
  {
    vkDestroyImageView(gfx_state->device, image.view, 0);
  }

  if (image.image != VK_NULL_HANDLE)
  {
    vkDestroyImage(gfx_state->device, image.image, 0);
  }

  if (image.memory != VK_NULL_HANDLE)
  {
    vkFreeMemory(gfx_state->device, image.memory, 0);
  }
}

Internal void gfx_collect_resources(I1 wait)
{
  I1 submitted = 0;

  do
  {
    submitted = 0;

    //- kti: Check GPU completion, optionally wait.
    VkResult result = VK_TIMEOUT;

    if (gfx_state->first_retired_buffer != 0 || gfx_state->first_retired_texture != 0)
    {
      result = vkWaitForFences(gfx_state->device, 1, &gfx_state->resource_free_fence, VK_TRUE, wait ? L1_MAX : 0);
    }

    //- kti: If wait succeeded, free retired resources.
    if (result == VK_SUCCESS)
    {
      //- kti: Buffers.
      while (gfx_state->first_retired_buffer != 0)
      {
        GFX_Buffer *buffer = gfx_state->first_retired_buffer;

        SLLStackPop(gfx_state->first_retired_buffer);
        gfx_vk_destroy_buffer(buffer->main);
        gfx_vk_destroy_buffer(buffer->staging);
        MemoryZeroStruct(buffer);
        SLLStackPush(gfx_state->first_free_buffer, buffer);
      }

      //- kti: Textures.
      while (gfx_state->first_retired_texture != 0)
      {
        GFX_Texture *texture = gfx_state->first_retired_texture;

        SLLStackPop(gfx_state->first_retired_texture);
        gfx_vk_destroy_image(texture->image);
        gfx_vk_destroy_buffer(texture->staging);
        MemoryZeroStruct(texture);
        SLLStackPush(gfx_state->first_free_texture, texture);
      }

      //- kti: Reset fence.
      vkResetFences(gfx_state->device, 1, &gfx_state->resource_free_fence);
    }

    //- kti: Submit a fence covering pending resources last use.
    if (gfx_state->first_retired_buffer == 0
        && gfx_state->first_retired_texture == 0
        && gfx_state->recording_frame_count == 0
        && (gfx_state->first_buffer_pending_free != 0
            || gfx_state->first_texture_pending_free != 0))
    {
      vkQueueSubmit(gfx_state->queue, 0, 0, gfx_state->resource_free_fence);

      gfx_state->first_retired_buffer        =  gfx_state->first_buffer_pending_free;
      gfx_state->first_retired_texture       =  gfx_state->first_texture_pending_free;
      gfx_state->first_buffer_pending_free   =  0;
      gfx_state->first_texture_pending_free  =  0;
      submitted                              =  1;
    }
  } while (submitted);
}

Internal void gfx_buffer_fill(GFX_Buffer *buffer, L1 offset, L1 size, void *data)
{
  if (buffer                  !=  0 
      && buffer->main.buffer  !=  VK_NULL_HANDLE
      && buffer->main.memory  !=  VK_NULL_HANDLE
      && data                 !=  0
      && size                 >   0
      && offset               <=  buffer->main.size
      && offset + size        >   offset
      && offset + size        <=  buffer->main.size)
  {
    GFX_VK_Buffer  staging           =  buffer->staging;
    I1             use_temp_staging  =  (staging.buffer == VK_NULL_HANDLE);

    if (use_temp_staging)
    {
      staging = gfx_vk_create_mapped_buffer(buffer->main.size, VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
    }

    if (staging.ptr != 0)
    {
      memmove((B1 *)staging.ptr + offset, data, size);

      VkCommandBuffer  cmd          =  gfx_vk_immediate_begin();
      VkBufferCopy     copy_region  =  {
        .srcOffset  =  offset,
        .dstOffset  =  offset,
        .size       =  size,
      };

      vkCmdCopyBuffer(cmd, staging.buffer, buffer->main.buffer, 1, &copy_region);

      VkBufferMemoryBarrier2 buffer_barrier = {
        .sType          =  VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2,
        .srcStageMask   =  VK_PIPELINE_STAGE_2_TRANSFER_BIT,
        .srcAccessMask  =  VK_ACCESS_2_TRANSFER_WRITE_BIT,
        .dstStageMask   =  VK_PIPELINE_STAGE_2_VERTEX_INPUT_BIT,
        .dstAccessMask  =  buffer->kind == GFX_BUFFER_KIND__INDEX ? VK_ACCESS_2_INDEX_READ_BIT : VK_ACCESS_2_VERTEX_ATTRIBUTE_READ_BIT,
        .buffer         =  buffer->main.buffer,
        .offset         =  offset,
        .size           =  size,
      };
      VkDependencyInfo dependency_info = {
        .sType                     =  VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
        .bufferMemoryBarrierCount  =  1,
        .pBufferMemoryBarriers     =  &buffer_barrier,
      };

      vkCmdPipelineBarrier2(cmd, &dependency_info);
      gfx_vk_immediate_end(cmd);
    }

    if (use_temp_staging)
    {
      gfx_vk_destroy_buffer(staging);
    }
  }
}

Internal GFX_Buffer *gfx_buffer_alloc(GFX_Buffer_Usage usage, GFX_Buffer_Kind kind, L1 size, void *initial_data)
{
  GFX_Buffer *buffer = 0;

  if (size > 0)
  {
    buffer = gfx_state->first_free_buffer;

    if (buffer == 0)
    {
      buffer = push_array(gfx_state->arena, GFX_Buffer, 1);
    }
    else
    {
      SLLStackPop(gfx_state->first_free_buffer);
      MemoryZeroStruct(buffer);
    }

    VkBufferUsageFlags vk_usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;

    if (kind == GFX_BUFFER_KIND__VERTEX)
    {
      vk_usage |= VK_BUFFER_USAGE_VERTEX_BUFFER_BIT;
    }
    else
    {
      vk_usage |= VK_BUFFER_USAGE_INDEX_BUFFER_BIT;
    }

    buffer->main  =  gfx_vk_create_buffer(size, vk_usage, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    buffer->kind  =  kind;

    if (usage == GFX_BUFFER_USAGE__DYNAMIC)
    {
      buffer->staging = gfx_vk_create_mapped_buffer(size, VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
    }

    if (initial_data != 0)
    {
      gfx_buffer_fill(buffer, 0, size, initial_data);
    }
  }

  return buffer;
}

Internal void gfx_buffer_free(GFX_Buffer *buffer)
{
  if (buffer != 0)
  {
    SLLStackPush(gfx_state->first_buffer_pending_free, buffer);
  }
}

////////////////////////////////
//~ kti: Texture

Internal void gfx_vk_transition_image_layout(VkCommandBuffer       cmd,
                                             VkImage               image,
                                             VkImageLayout         old_layout,
                                             VkImageLayout         new_layout,
                                             VkAccessFlags2        src_access_mask,
                                             VkAccessFlags2        dst_access_mask,
                                             VkPipelineStageFlags2 src_stage,
                                             VkPipelineStageFlags2 dst_stage)
{
  VkImageMemoryBarrier2 image_barrier = {
    .sType          =  VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
    .srcStageMask   =  src_stage,
    .srcAccessMask  =  src_access_mask,
    .dstStageMask   =  dst_stage,
    .dstAccessMask  =  dst_access_mask,

    .oldLayout  =  old_layout,
    .newLayout  =  new_layout,

    .srcQueueFamilyIndex  =  VK_QUEUE_FAMILY_IGNORED,
    .dstQueueFamilyIndex  =  VK_QUEUE_FAMILY_IGNORED,

    .image = image,

    .subresourceRange = {
        .aspectMask      =  VK_IMAGE_ASPECT_COLOR_BIT,
        .baseMipLevel    =  0,
        .levelCount      =  1,
        .baseArrayLayer  =  0,
        .layerCount      =  1,
      },
  };

  VkDependencyInfo dependency_info = {
    .sType                    =  VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
    .dependencyFlags          =  0,
    .imageMemoryBarrierCount  =  1,
    .pImageMemoryBarriers     =  &image_barrier,
  };

  vkCmdPipelineBarrier2(cmd, &dependency_info);
}

Internal void gfx_vk_recycle_semaphore(VkSemaphore semaphore)
{
  if (semaphore != VK_NULL_HANDLE)
  {
    if (gfx_state->recycle_semaphores_count < ArrayCount(gfx_state->recycle_semaphores))
    {
      gfx_state->recycle_semaphores[gfx_state->recycle_semaphores_count]  =   semaphore;
      gfx_state->recycle_semaphores_count                                 +=  1;
    }
    else
    {
      vkDestroySemaphore(gfx_state->device, semaphore, 0);
    }
  }
}

Internal VkSemaphore gfx_vk_take_semaphore(void)
{
  VkSemaphore semaphore = VK_NULL_HANDLE;

  if (gfx_state->recycle_semaphores_count > 0)
  {
    gfx_state->recycle_semaphores_count  -=  1;
    semaphore                            =   gfx_state->recycle_semaphores[gfx_state->recycle_semaphores_count];
  }
  else
  {
    VkSemaphoreCreateInfo semaphore_ci = {
      .sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO,
    };
    vkCreateSemaphore(gfx_state->device, &semaphore_ci, 0, &semaphore);
  }

  return semaphore;
}

Internal GFX_Texture *gfx_tex2d_alloc(GFX_Texture_Usage usage, I1 width, I1 height, void *pixels)
{
  ProfBeginFunc();

  GFX_Texture  *texture    =  gfx_state->first_free_texture;
  L1           image_size  =  (L1)width * height * 4;

  if (texture == 0)
  {
    texture = push_array(gfx_state->arena, GFX_Texture, 1);
  }
  else
  {
    SLLStackPop(gfx_state->first_free_texture);
  }

  MemoryZeroStruct(texture);

  texture->filter = GFX_TEXTURE_FILTER__LINEAR;

  //- kti: Create Image

  VkImageCreateInfo image_ci = {
    .sType          =  VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
    .imageType      =  VK_IMAGE_TYPE_2D,
    .format         =  VK_FORMAT_R8G8B8A8_SRGB,
    .extent         =  {width, height, 1},
    .mipLevels      =  1,
    .arrayLayers    =  1,
    .samples        =  VK_SAMPLE_COUNT_1_BIT,
    .tiling         =  VK_IMAGE_TILING_OPTIMAL,
    .usage          =  VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
    .sharingMode    =  VK_SHARING_MODE_EXCLUSIVE,
    .initialLayout  =  VK_IMAGE_LAYOUT_UNDEFINED,
  };

  texture->image = gfx_vk_create_image(&image_ci, VK_IMAGE_ASPECT_COLOR_BIT, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);

  //- kti: Store dimensions
  if (texture->image.view != VK_NULL_HANDLE)
  {
    texture->width   =  width;
    texture->height  =  height;
  }

  ////////////////////////////////
  //~ kti: Upload

  if (texture->image.view != VK_NULL_HANDLE
      && (usage == GFX_TEXTURE_USAGE__DYNAMIC || pixels != 0))
  {
    //- kti: Create staging buffer.
    GFX_VK_Buffer    staging  =  gfx_vk_create_mapped_buffer(image_size, VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
    VkCommandBuffer  cmd      =  gfx_vk_immediate_begin();

    if (pixels != 0 || usage == GFX_TEXTURE_USAGE__DYNAMIC)
    {
      //- kti: Upload to staging buffer. Empty dynamic textures must start
      // transparent because atlas filtering samples their unused texels.
      // Transparent white rather than black, so filtering at the edges of
      // straight-alpha content doesn't darken the color.
      if (pixels != 0)
      {
        memmove(staging.ptr, pixels, image_size);
      }
      else
      {
        I1 *texels = (I1 *)staging.ptr;
        for (L1 i = 0; i < image_size / 4; i += 1)
        {
          texels[i] = 0x00FFFFFF;
        }
      }

      //- kti: Upload via command buffer.
      gfx_vk_transition_image_layout(cmd,
                                     texture->image.image,
                                     VK_IMAGE_LAYOUT_UNDEFINED,
                                     VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                     0,
                                     VK_ACCESS_2_TRANSFER_WRITE_BIT,
                                     VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT,
                                     VK_PIPELINE_STAGE_2_TRANSFER_BIT);

      VkBufferImageCopy region = {
        .bufferOffset       =  0,
        .bufferRowLength    =  0,
        .bufferImageHeight  =  0,
        .imageSubresource   =  {
            .aspectMask      =  VK_IMAGE_ASPECT_COLOR_BIT,
            .mipLevel        =  0,
            .baseArrayLayer  =  0,
            .layerCount      =  1,
          },
        .imageOffset  =  {0, 0, 0},
        .imageExtent  =  {width, height, 1},
      };

      vkCmdCopyBufferToImage(cmd,
                             staging.buffer,
                             texture->image.image,
                             VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                             1,
                             &region);
      gfx_vk_transition_image_layout(cmd,
                                     texture->image.image,
                                     VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                     VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                                     VK_ACCESS_2_TRANSFER_WRITE_BIT,
                                     VK_ACCESS_2_SHADER_READ_BIT,
                                     VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                                     VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT);
    }
    else
    {
      //- kti: Transition image.
      gfx_vk_transition_image_layout(cmd,
                                     texture->image.image,
                                     VK_IMAGE_LAYOUT_UNDEFINED,
                                     VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                                     0,
                                     VK_ACCESS_2_SHADER_READ_BIT,
                                     VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT,
                                     VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT);
    }

    gfx_vk_immediate_end(cmd);

    //- kti: For dynamic textures we keep the staging buffer.
    if (cmd != VK_NULL_HANDLE && usage == GFX_TEXTURE_USAGE__DYNAMIC)
    {
      texture->staging = staging;
    }
    else
    {
      gfx_vk_destroy_buffer(staging);
    }
  }

  ProfEnd();
  return texture;
}

Internal GFX_Texture *gfx_tex2d_from_image(Image_RGBA8 image, GFX_Texture_Usage usage)
{
  GFX_Texture *texture = gfx_tex2d_alloc(usage, image.width, image.height, image.pixels);
  return texture;
}

Internal void gfx_fill_tex2d_region(GFX_Texture *tex, I4 region, void *pixels)
{
  if (tex         !=  0
      && region.x  <   tex->width
      && region.y  <   tex->height
      && region.z  <=  tex->width - region.x
      && region.w  <=  tex->height - region.y
      && region.z  >   0
      && region.w  >   0)
  {
    ProfBeginFunc();

    //- kti: Use persistent staging buffer if available, otherwise create temporary.
    L1             region_size       =  (L1)region.z * region.w * 4;
    GFX_VK_Buffer  staging           =  tex->staging;
    I1             use_temp_staging  =  tex->staging.buffer == VK_NULL_HANDLE;

    if (use_temp_staging)
    {
      staging = gfx_vk_create_mapped_buffer(region_size, VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
    }

    if (staging.ptr != 0)
    {
      //- kti: Copy pixels to staging buffer.
      memmove(staging.ptr, pixels, region_size);

      //- kti: Upload to image.
      VkCommandBuffer cmd = gfx_vk_immediate_begin();

      gfx_vk_transition_image_layout(cmd,
                                     tex->image.image,
                                     VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                                     VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                     VK_ACCESS_2_SHADER_READ_BIT,
                                     VK_ACCESS_2_TRANSFER_WRITE_BIT,
                                     VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                                     VK_PIPELINE_STAGE_2_TRANSFER_BIT);

      VkBufferImageCopy copy_region = {
        .bufferOffset       =  0,
        .bufferRowLength    =  0,
        .bufferImageHeight  =  0,
        .imageSubresource   =  {
          .aspectMask      =  VK_IMAGE_ASPECT_COLOR_BIT,
          .mipLevel        =  0,
          .baseArrayLayer  =  0,
          .layerCount      =  1,
        },
        .imageOffset  =  {region.x, region.y, 0},
        .imageExtent  =  {region.z, region.w, 1},
      };

      vkCmdCopyBufferToImage(cmd,
                             staging.buffer,
                             tex->image.image,
                             VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                             1,
                             &copy_region);
      gfx_vk_transition_image_layout(cmd,
                                     tex->image.image,
                                     VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                     VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                                     VK_ACCESS_2_TRANSFER_WRITE_BIT,
                                     VK_ACCESS_2_SHADER_READ_BIT,
                                     VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                                     VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT);
      gfx_vk_immediate_end(cmd);
    }

    //- kti: Cleanup temporary staging buffer.
    if (use_temp_staging)
    {
      gfx_vk_destroy_buffer(staging);
    }

    ProfEnd();
  }
}

Internal void gfx_tex2d_free(GFX_Texture *tex)
{
  if (tex != 0)
  {
    SLLStackPush(gfx_state->first_texture_pending_free, tex);
  }
}

Global VkFormat gfx_vk_present_formats[GFX_PRESENT_FORMAT__COUNT] = {
  [GFX_PRESENT_FORMAT__BGRA8]  =  VK_FORMAT_B8G8R8A8_UNORM,
  [GFX_PRESENT_FORMAT__RGBA8]  =  VK_FORMAT_R8G8B8A8_UNORM,
};

Internal void gfx_init()
{
  Arena *arena = arena_alloc(MiB(64));

  gfx_state         =  push_array(arena, GFX_State, 1);
  gfx_state->arena  =  arena;

  ////////////////////////////////
  //~ kti: Load Core Procedures

  void *lib = 0;
#if defined(__APPLE__)
  CString vulkan_sdk = getenv("VULKAN_SDK");

  if (vulkan_sdk != 0)
  {
    String8 loader_path = str8f(arena, "%s/lib/libvulkan.1.dylib", vulkan_sdk);

    lib = os_library_open(loader_path);

    if (lib == 0)
    {
      String8 moltenvk_path = str8f(arena, "%s/lib/libMoltenVK.dylib", vulkan_sdk);

      lib = os_library_open(moltenvk_path);
    }
  }

  String8 vulkan_library_names[] = {
    str8("libvulkan.1.dylib"),
    str8("libvulkan.dylib"),
    str8("libMoltenVK.dylib"),
  };
#else
  String8 vulkan_library_names[] = {str8("libvulkan.so.1")};
#endif
  for (L1 i = 0; i < ArrayCount(vulkan_library_names) && lib == 0; i += 1)
  {
    lib = os_library_open(vulkan_library_names[i]);
  }

  Assert(lib != 0);

#define X(name) *(void **)&name = os_library_load_proc(lib, str8(#name));
  VK_CORE_FUNCTIONS
#undef X

  ////////////////////////////////
  //~ kti: Create Instance

  VkApplicationInfo app_info = {
    .sType             =  VK_STRUCTURE_TYPE_APPLICATION_INFO,
    .pApplicationName  =  "m",
    .engineVersion     =  1,
    .apiVersion        =  VK_API_VERSION_1_3,
  };

  I1 layer_count = 0;

  vkEnumerateInstanceLayerProperties(&layer_count, 0);

  VkLayerProperties *layers = push_array(arena, VkLayerProperties, layer_count);

  vkEnumerateInstanceLayerProperties(&layer_count, layers);

  L1 found_validation = 0;

  for (L1 i = 0; i < layer_count; i += 1)
  {
    if (cstr_compare(layers[i].layerName, "VK_LAYER_KHRONOS_validation"))
    {
      found_validation = 1;
    }
  }

  I1 extension_count = 0;

  vkEnumerateInstanceExtensionProperties(0, &extension_count, 0);

  VkExtensionProperties *extensions = push_array(arena, VkExtensionProperties, extension_count);

  vkEnumerateInstanceExtensionProperties(0, &extension_count, extensions);

#if defined(__APPLE__)
  const char *required_extensions[] = {
    "VK_KHR_surface",
    "VK_EXT_metal_surface",
    "VK_KHR_portability_enumeration",
  };
#else
  const char *required_extensions[] = {"VK_KHR_surface", "VK_KHR_wayland_surface"};
#endif

  I1  found_extension_count  =  0;
  I1  found_debug_report     =  0;

  for (L1 i = 0; i < extension_count; i += 1)
  {
    if (cstr_compare("VK_EXT_debug_report", extensions[i].extensionName))
    {
      found_debug_report = 1;
    }

    for (L1 j = 0; j < ArrayCount(required_extensions); j += 1)
    {
      if (cstr_compare(required_extensions[j], extensions[i].extensionName))
      {
        found_extension_count += 1;
      }
    }
  }

  Assert(found_extension_count == ArrayCount(required_extensions));

  const char *enabled_extensions[ArrayCount(required_extensions) + 1];
  I1          enabled_extension_count = 0;

  for (L1 i = 0; i < ArrayCount(required_extensions); i += 1)
  {
    enabled_extensions[enabled_extension_count++] = required_extensions[i];
  }

  if (found_debug_report)
  {
    enabled_extensions[enabled_extension_count++] = "VK_EXT_debug_report";
  }

  VkInstanceCreateInfo inst_info = {
    .sType                    =  VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,
    .pApplicationInfo         =  &app_info,
    .enabledExtensionCount    =  enabled_extension_count,
    .ppEnabledExtensionNames  =  enabled_extensions,
  };
#if defined(__APPLE__)
  inst_info.flags |= VK_INSTANCE_CREATE_ENUMERATE_PORTABILITY_BIT_KHR;
#endif

  const char *layer_names[] = {"VK_LAYER_KHRONOS_validation"};

  if (found_validation)
  {
    inst_info.enabledLayerCount    =  ArrayCount(layer_names);
    inst_info.ppEnabledLayerNames  =  layer_names;
  }

  VkResult result = vkCreateInstance(&inst_info, 0, &gfx_state->instance);

  Assert(result == VK_SUCCESS);

  ////////////////////////////////
  //~ kti: Load Extension Procedures

#define X(name) *(void **)&name = vkGetInstanceProcAddr(gfx_state->instance, #name);
  VK_EXTENSION_FUNCTIONS
#undef X

  ////////////////////////////////
  //~ kti: Register Debug Report Callback

  VkDebugReportCallbackCreateInfoEXT callback_ci = {
    .sType        =  VK_STRUCTURE_TYPE_DEBUG_REPORT_CREATE_INFO_EXT,
    .flags        =  VK_DEBUG_REPORT_ERROR_BIT_EXT | VK_DEBUG_REPORT_WARNING_BIT_EXT | VK_DEBUG_REPORT_PERFORMANCE_WARNING_BIT_EXT,
    .pfnCallback  =  &debug_report_callback,
    .pUserData    =  0,
  };

  if (vkCreateDebugReportCallbackEXT != 0)
  {
    result = vkCreateDebugReportCallbackEXT(gfx_state->instance, &callback_ci, 0, &gfx_state->vk_debug_callback);

    Assert(result == VK_SUCCESS);
  }

  ////////////////////////////////
  //~ kti: Physical Device

  I1 device_count = 0;

  vkEnumeratePhysicalDevices(gfx_state->instance, &device_count, 0);
  Assert(device_count > 0);

  VkPhysicalDevice *physical_devices = push_array(arena, VkPhysicalDevice, device_count);

  vkEnumeratePhysicalDevices(gfx_state->instance, &device_count, physical_devices);

  // NOTE(kti): Prefer RADV. AMDVLK's Wayland WSI busy-loops wl_display.sync while
  // waiting for frame callbacks, which pins a core whenever the compositor withholds them.
  for (L1 i = 0; i < device_count; i += 1)
  {
    VkPhysicalDeviceDriverProperties driver_props = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES};
    VkPhysicalDeviceProperties2      props2       = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, &driver_props};

    vkGetPhysicalDeviceProperties2(physical_devices[i], &props2);

    if (gfx_state->physical_device && driver_props.driverID != VK_DRIVER_ID_MESA_RADV)
    {
      continue;
    }

    VkPhysicalDeviceProperties props = props2.properties;

    I1 queue_family_count = 0;

    vkGetPhysicalDeviceQueueFamilyProperties(physical_devices[i], &queue_family_count, 0);

    VkQueueFamilyProperties *queue_family_properties = push_array(arena, VkQueueFamilyProperties, queue_family_count);

    vkGetPhysicalDeviceQueueFamilyProperties(physical_devices[i], &queue_family_count, queue_family_properties);

    for (L1 j = 0; j < queue_family_count; j += 1)
    {
      // VkBool32 supports_present = 0;
      // vkGetPhysicalDeviceSurfaceSupportKHR(physical_devices[i], j, )

      if (queue_family_properties[j].queueFlags & VK_QUEUE_GRAPHICS_BIT)
      {
        gfx_state->physical_device             =  physical_devices[i];
        gfx_state->physical_device_properties  =  props;
        gfx_state->present_queue_index         =  j;
        break;
      }
    }
  }

  Assert(gfx_state->physical_device);

  VkPhysicalDeviceFeatures2         query_device_features2  =  {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
  VkPhysicalDeviceVulkan13Features  query_vulkan13_features =  {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};

  VkPhysicalDeviceExtendedDynamicStateFeaturesEXT query_extended_dynamic_state_features = {
    VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTENDED_DYNAMIC_STATE_FEATURES_EXT
  };

  query_device_features2.pNext   =  &query_vulkan13_features;
  query_vulkan13_features.pNext  =  &query_extended_dynamic_state_features;

  vkGetPhysicalDeviceFeatures2(gfx_state->physical_device, &query_device_features2);

  //- kti: Check if physical device supports Vulkan 1.3 features
  Assert(query_vulkan13_features.dynamicRendering);
  Assert(query_vulkan13_features.synchronization2);
  Assert(query_extended_dynamic_state_features.extendedDynamicState);

  ////////////////////////////////
  //~ kti: Logical device

  VkPhysicalDeviceExtendedDynamicStateFeaturesEXT enable_extended_dynamic_state_features = {
    .sType                 =  VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTENDED_DYNAMIC_STATE_FEATURES_EXT,
    .extendedDynamicState  =  VK_TRUE
  };

  VkPhysicalDeviceVulkan13Features enable_vulkan13_features = {
    .sType             =  VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES,
    .pNext             =  &enable_extended_dynamic_state_features,
    .synchronization2  =  VK_TRUE,
    .dynamicRendering  =  VK_TRUE,
  };

  VkPhysicalDeviceFeatures2 enable_device_features2 = {
    .sType     =  VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2,
    .pNext     =  &enable_vulkan13_features,
    .features  =  {
      .shaderClipDistance = VK_TRUE, // TODO: Do we even need this?
    },
  };

  float                    queue_priorities[]  =  {1.0f};
  VkDeviceQueueCreateInfo  queue_ci            =  {
    .sType             =  VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
    .queueFamilyIndex  =  gfx_state->present_queue_index,
    .queueCount        =  1,
    .pQueuePriorities  =  queue_priorities,
  };

#if defined(__APPLE__)
  const char *device_extensions[] = {"VK_KHR_swapchain", "VK_KHR_push_descriptor", "VK_KHR_portability_subset"};
#else
  const char *device_extensions[] = {"VK_KHR_swapchain", "VK_KHR_push_descriptor"};
#endif
  VkDeviceCreateInfo device_info = {
    .sType                 =  VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,
    .pNext                 =  &enable_device_features2,
    .queueCreateInfoCount  =  1,
    .pQueueCreateInfos     =  &queue_ci,

    // Device layers are legacy and must remain disabled. Validation is
    // enabled only through VkInstanceCreateInfo above.
    .enabledLayerCount    =  0,
    .ppEnabledLayerNames  =  0,

    .enabledExtensionCount    =  ArrayCount(device_extensions),
    .ppEnabledExtensionNames  =  device_extensions,
  };

  result = vkCreateDevice(gfx_state->physical_device, &device_info, 0, &gfx_state->device);

  Assert(result == VK_SUCCESS);

  vkGetDeviceQueue(gfx_state->device, gfx_state->present_queue_index, 0, &gfx_state->queue);

  //- kti: Reuse one fence for all deferred resource cleanup batches.
  VkFenceCreateInfo resource_free_fence_ci = {
    .sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO,
  };

  result = vkCreateFence(gfx_state->device, &resource_free_fence_ci, 0, &gfx_state->resource_free_fence);

  Assert(result == VK_SUCCESS);

  ////////////////////////////////
  //~ kti: Load Push Descriptor Function

  vkCmdPushDescriptorSetKHR = (PFN_vkCmdPushDescriptorSetKHR)vkGetDeviceProcAddr(gfx_state->device, "vkCmdPushDescriptorSetKHR");

  Assert(vkCmdPushDescriptorSetKHR != 0);

  ////////////////////////////////
  //~ kti: Pipeline

  VkPushConstantRange push_constants_range = {
    .stageFlags  =  VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
    .offset      =  0,
    .size        =  sizeof(F1) * 4,
  };

  VkDescriptorSetLayoutBinding bindings[] = {{
    .binding          =  0,
    .descriptorType   =  VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
    .descriptorCount  =  1,
    .stageFlags       =  VK_SHADER_STAGE_FRAGMENT_BIT,
  }};

  VkDescriptorSetLayoutCreateInfo descriptor_layout_ci = {
    .sType         =  VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
    .flags         =  VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR,
    .bindingCount  =  1,
    .pBindings     =  bindings,
  };
  result = vkCreateDescriptorSetLayout(gfx_state->device, &descriptor_layout_ci, 0, &gfx_state->descriptor_set_layout);

  Assert(result == VK_SUCCESS);

  VkPipelineLayoutCreateInfo layout_ci = {
    .sType                   =  VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
    .setLayoutCount          =  1,
    .pSetLayouts             =  &gfx_state->descriptor_set_layout,
    .pushConstantRangeCount  =  1,
    .pPushConstantRanges     =  &push_constants_range,
  };

  result = vkCreatePipelineLayout(gfx_state->device, &layout_ci, 0, &gfx_state->pipeline_layout);

  Assert(result == VK_SUCCESS);

  VkVertexInputBindingDescription binding_description = {
    .binding    =  0,
    .stride     =  sizeof(GFX_Rect_Instance),
    .inputRate  =  VK_VERTEX_INPUT_RATE_INSTANCE,
  };

  VkVertexInputAttributeDescription attribute_descriptions[] = {
    {.location = 0,
     .binding  =  0,
     .format   =  VK_FORMAT_R32G32B32A32_SFLOAT,
     .offset   =  offsetof(GFX_Rect_Instance, dst_rect)},
    {.location = 1,
     .binding  =  0,
     .format   =  VK_FORMAT_R32G32B32A32_SFLOAT,
     .offset   =  offsetof(GFX_Rect_Instance, src_rect)},
    {.location = 2,
     .binding  =  0,
     .format   =  VK_FORMAT_R32G32B32A32_SFLOAT,
     .offset   =  offsetof(GFX_Rect_Instance, colors[0])},
    {.location = 3,
     .binding  =  0,
     .format   =  VK_FORMAT_R32G32B32A32_SFLOAT,
     .offset   =  offsetof(GFX_Rect_Instance, colors[1])},
    {.location = 4,
     .binding  =  0,
     .format   =  VK_FORMAT_R32G32B32A32_SFLOAT,
     .offset   =  offsetof(GFX_Rect_Instance, colors[2])},
    {.location = 5,
     .binding  =  0,
     .format   =  VK_FORMAT_R32G32B32A32_SFLOAT,
     .offset   =  offsetof(GFX_Rect_Instance, colors[3])},
    {.location = 6,
     .binding  =  0,
     .format   =  VK_FORMAT_R32G32B32A32_SFLOAT,
     .offset   =  offsetof(GFX_Rect_Instance, corner_radii)},
    {.location = 7,
     .binding  =  0,
     .format   =  VK_FORMAT_R32G32B32A32_SFLOAT,
     .offset   =  offsetof(GFX_Rect_Instance, border_color)},
    {.location  =  8, .binding = 0, .format = VK_FORMAT_R32_SFLOAT, .offset = offsetof(GFX_Rect_Instance, border_width)},
    {.location  =  9, .binding = 0, .format = VK_FORMAT_R32_SFLOAT, .offset = offsetof(GFX_Rect_Instance, softness)},
    {.location  =  10, .binding = 0, .format = VK_FORMAT_R32_SFLOAT, .offset = offsetof(GFX_Rect_Instance, omit_texture)},
  };

  VkPipelineVertexInputStateCreateInfo vertex_input = {
    .sType                            =  VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
    .vertexBindingDescriptionCount    =  1,
    .pVertexBindingDescriptions       =  &binding_description,
    .vertexAttributeDescriptionCount  =  ArrayCount(attribute_descriptions),
    .pVertexAttributeDescriptions     =  attribute_descriptions,
  };

  VkPipelineInputAssemblyStateCreateInfo input_assembly = {
    .sType                   =  VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
    .topology                =  VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,
    .primitiveRestartEnable  =  VK_FALSE,
  };

  VkPipelineRasterizationStateCreateInfo raster = {
    .sType                    =  VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
    .depthClampEnable         =  VK_FALSE,
    .rasterizerDiscardEnable  =  VK_FALSE,
    .polygonMode              =  VK_POLYGON_MODE_FILL,
    .depthBiasEnable          =  VK_FALSE,
    .lineWidth                =  1.0f,
  };

  VkDynamicState dynamic_states[] = {
    VK_DYNAMIC_STATE_VIEWPORT,
    VK_DYNAMIC_STATE_SCISSOR,
    VK_DYNAMIC_STATE_CULL_MODE,
    VK_DYNAMIC_STATE_FRONT_FACE,
  };

  VkPipelineColorBlendAttachmentState blend_attachment = {
    .blendEnable          =  VK_TRUE,
    .srcColorBlendFactor  =  VK_BLEND_FACTOR_SRC_ALPHA,
    .dstColorBlendFactor  =  VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA,
    .colorBlendOp         =  VK_BLEND_OP_ADD,
    .srcAlphaBlendFactor  =  VK_BLEND_FACTOR_ONE,
    .dstAlphaBlendFactor  =  VK_BLEND_FACTOR_ZERO,
    .alphaBlendOp         =  VK_BLEND_OP_ADD,
    .colorWriteMask       =  VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT,
  };

  VkPipelineColorBlendStateCreateInfo blend = {
    .sType            =  VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
    .attachmentCount  =  1,
    .pAttachments     =  &blend_attachment,
  };

  VkPipelineViewportStateCreateInfo viewport = {
    .sType          =  VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
    .viewportCount  =  1,
    .scissorCount   =  1,
  };

  VkPipelineDepthStencilStateCreateInfo depth_stencil = {
    .sType           =  VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO,
    .depthCompareOp  =  VK_COMPARE_OP_ALWAYS,
  };

  VkPipelineDepthStencilStateCreateInfo mesh_depth_stencil = {
    .sType             =  VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO,
    .depthTestEnable   =  VK_TRUE,
    .depthWriteEnable  =  VK_TRUE,
    .depthCompareOp    =  VK_COMPARE_OP_LESS,
  };

  VkPipelineMultisampleStateCreateInfo multisample = {
    .sType                 =  VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
    .rasterizationSamples  =  VK_SAMPLE_COUNT_1_BIT,
  };

  VkPipelineDynamicStateCreateInfo dynamic_state_ci = {
    .sType              =  VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO,
    .dynamicStateCount  =  ArrayCount(dynamic_states),
    .pDynamicStates     =  dynamic_states,
  };

  String8 shader_paths[] = {
    str8("./shaders/shader.vert.spv"),
    str8("./shaders/shader.frag.spv"),
  };
  VkShaderModule                  shader_modules[2];
  VkPipelineShaderStageCreateInfo shader_stages[2];
  gfx_vk_create_shader_stages(arena, shader_paths, shader_modules, shader_stages);

  VkFormat  color_format                                        =  GFX_SCENE_COLOR_FORMAT;
  VkPipelineRenderingCreateInfo pipeline_rendering  =  {
    .sType                    =  VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO,
    .colorAttachmentCount     =  1,
    .pColorAttachmentFormats  =  &color_format,
    .depthAttachmentFormat    =  VK_FORMAT_D32_SFLOAT_S8_UINT,
    .stencilAttachmentFormat  =  VK_FORMAT_D32_SFLOAT_S8_UINT,
  };

  VkGraphicsPipelineCreateInfo pipeline_ci = {
    .sType                =  VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
    .pNext                =  &pipeline_rendering,
    .stageCount           =  ArrayCount(shader_stages),
    .pStages              =  shader_stages,
    .pVertexInputState    =  &vertex_input,
    .pInputAssemblyState  =  &input_assembly,
    .pViewportState       =  &viewport,
    .pRasterizationState  =  &raster,
    .pMultisampleState    =  &multisample,
    .pDepthStencilState   =  &depth_stencil,
    .pColorBlendState     =  &blend,
    .pDynamicState        =  &dynamic_state_ci,
    .layout               =  gfx_state->pipeline_layout,
    .renderPass           =  VK_NULL_HANDLE,
    .subpass              =  0,
  };

  result = vkCreateGraphicsPipelines(gfx_state->device, VK_NULL_HANDLE, 1, &pipeline_ci, 0, &gfx_state->pipeline);

  Assert(result == VK_SUCCESS && gfx_state->pipeline != VK_NULL_HANDLE);

  gfx_vk_destroy_shader_modules(shader_modules);

  ////////////////////////////////
  //~ kti: Mesh Pipeline

  VkPushConstantRange mesh_push_constants_range = {
    .stageFlags  =  VK_SHADER_STAGE_VERTEX_BIT,
    .offset      =  0,
    .size        =  sizeof(GFX_Mesh_Push_Constants),
  };

  VkPipelineLayoutCreateInfo mesh_layout_ci = {
    .sType                   =  VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
    .pushConstantRangeCount  =  1,
    .pPushConstantRanges     =  &mesh_push_constants_range,
  };
  result = vkCreatePipelineLayout(gfx_state->device, &mesh_layout_ci, 0, &gfx_state->mesh_pipeline_layout);

  Assert(result == VK_SUCCESS);

  VkVertexInputBindingDescription mesh_binding_descriptions[] = {
    {
      .binding    =  0,
      .stride     =  sizeof(GFX_Mesh_Vertex),
      .inputRate  =  VK_VERTEX_INPUT_RATE_VERTEX,
    },
    {
      .binding    =  1,
      .stride     =  sizeof(GFX_Mesh_Instance),
      .inputRate  =  VK_VERTEX_INPUT_RATE_INSTANCE,
    },
  };

  VkVertexInputAttributeDescription mesh_attribute_descriptions[] = {
    {.location  =  0, .binding = 0, .format = VK_FORMAT_R32G32B32A32_SFLOAT, .offset = offsetof(GFX_Mesh_Vertex, pos)},
    {.location  =  1, .binding = 0, .format = VK_FORMAT_R32G32B32A32_SFLOAT, .offset = offsetof(GFX_Mesh_Vertex, normal)},
    {.location  =  4,
     .binding  =  1,
     .format   =  VK_FORMAT_R32G32B32A32_SFLOAT,
     .offset   =  offsetof(GFX_Mesh_Instance, transform.r[0])},
    {.location = 5,
     .binding  =  1,
     .format   =  VK_FORMAT_R32G32B32A32_SFLOAT,
     .offset   =  offsetof(GFX_Mesh_Instance, transform.r[1])},
    {.location = 6,
     .binding  =  1,
     .format   =  VK_FORMAT_R32G32B32A32_SFLOAT,
     .offset   =  offsetof(GFX_Mesh_Instance, transform.r[2])},
    {.location = 7,
     .binding  =  1,
     .format   =  VK_FORMAT_R32G32B32A32_SFLOAT,
     .offset   =  offsetof(GFX_Mesh_Instance, transform.r[3])},
    {.location = 8,
     .binding  =  1,
     .format   =  VK_FORMAT_R32G32B32A32_SFLOAT,
     .offset   =  offsetof(GFX_Mesh_Instance, color)},
    {.location = 9, .binding = 1, .format = VK_FORMAT_R32_UINT, .offset = offsetof(GFX_Mesh_Instance, feature_flags)},
  };

  VkPipelineVertexInputStateCreateInfo mesh_vertex_input = {
    .sType                            =  VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
    .vertexBindingDescriptionCount    =  ArrayCount(mesh_binding_descriptions),
    .pVertexBindingDescriptions       =  mesh_binding_descriptions,
    .vertexAttributeDescriptionCount  =  ArrayCount(mesh_attribute_descriptions),
    .pVertexAttributeDescriptions     =  mesh_attribute_descriptions,
  };

  String8 mesh_shader_paths[] = {
    str8("./shaders/mesh.vert.spv"),
    str8("./shaders/mesh.frag.spv"),
  };
  VkShaderModule                  mesh_shader_modules[2];
  VkPipelineShaderStageCreateInfo mesh_shader_stages[2];

  gfx_vk_create_shader_stages(arena, mesh_shader_paths, mesh_shader_modules, mesh_shader_stages);

  VkGraphicsPipelineCreateInfo mesh_pipeline_ci = {
    .sType                =  VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
    .pNext                =  &pipeline_rendering,
    .stageCount           =  ArrayCount(mesh_shader_stages),
    .pStages              =  mesh_shader_stages,
    .pVertexInputState    =  &mesh_vertex_input,
    .pInputAssemblyState  =  &input_assembly,
    .pViewportState       =  &viewport,
    .pRasterizationState  =  &raster,
    .pMultisampleState    =  &multisample,
    .pDepthStencilState   =  &mesh_depth_stencil,
    .pColorBlendState     =  &blend,
    .pDynamicState        =  &dynamic_state_ci,
    .layout               =  gfx_state->mesh_pipeline_layout,
    .renderPass           =  VK_NULL_HANDLE,
    .subpass              =  0,
  };

  result = vkCreateGraphicsPipelines(gfx_state->device, VK_NULL_HANDLE, 1, &mesh_pipeline_ci, 0, &gfx_state->mesh_pipeline);

  Assert(result == VK_SUCCESS && gfx_state->mesh_pipeline != VK_NULL_HANDLE);
  Assert(result == VK_SUCCESS);

  gfx_vk_destroy_shader_modules(mesh_shader_modules);

  ////////////////////////////////
  //~ kti: Mesh Outline Pipeline

  VkPipelineDepthStencilStateCreateInfo mesh_outline_depth_stencil = mesh_depth_stencil;

  mesh_outline_depth_stencil.depthTestEnable    =  VK_FALSE;
  mesh_outline_depth_stencil.depthWriteEnable   =  VK_FALSE;
  mesh_outline_depth_stencil.stencilTestEnable  =  VK_TRUE;
  mesh_outline_depth_stencil.front              =  (VkStencilOpState){
    .failOp       =  VK_STENCIL_OP_KEEP,
    .passOp       =  VK_STENCIL_OP_KEEP,
    .depthFailOp  =  VK_STENCIL_OP_KEEP,
    .compareOp    =  VK_COMPARE_OP_NOT_EQUAL,
    .compareMask  =  0xff,
    .writeMask    =  0,
    .reference    =  1,
  };
  mesh_outline_depth_stencil.back = mesh_outline_depth_stencil.front;

  VkPipelineDepthStencilStateCreateInfo mesh_outline_mask_depth_stencil = mesh_outline_depth_stencil;

  mesh_outline_mask_depth_stencil.front = (VkStencilOpState){
    .failOp       =  VK_STENCIL_OP_REPLACE,
    .passOp       =  VK_STENCIL_OP_REPLACE,
    .depthFailOp  =  VK_STENCIL_OP_REPLACE,
    .compareOp    =  VK_COMPARE_OP_ALWAYS,
    .compareMask  =  0xff,
    .writeMask    =  0xff,
    .reference    =  1,
  };

  VkPipelineColorBlendAttachmentState mesh_outline_mask_blend_attachment  =  blend_attachment;
  VkPipelineColorBlendStateCreateInfo mesh_outline_mask_blend             =  blend;

  mesh_outline_mask_depth_stencil.back               =  mesh_outline_mask_depth_stencil.front;
  mesh_outline_mask_blend_attachment.colorWriteMask  =  0;
  mesh_outline_mask_blend.pAttachments               =  &mesh_outline_mask_blend_attachment;

  VkVertexInputAttributeDescription mesh_outline_attribute_descriptions[] = {
    {.location  =  0, .binding = 0, .format = VK_FORMAT_R32G32B32A32_SFLOAT, .offset = offsetof(GFX_Mesh_Vertex, pos)},
    {.location  =  4,
     .binding  =  1,
     .format   =  VK_FORMAT_R32G32B32A32_SFLOAT,
     .offset   =  offsetof(GFX_Mesh_Instance, transform.r[0])},
    {.location = 5,
     .binding  =  1,
     .format   =  VK_FORMAT_R32G32B32A32_SFLOAT,
     .offset   =  offsetof(GFX_Mesh_Instance, transform.r[1])},
    {.location = 6,
     .binding  =  1,
     .format   =  VK_FORMAT_R32G32B32A32_SFLOAT,
     .offset   =  offsetof(GFX_Mesh_Instance, transform.r[2])},
    {.location = 7,
     .binding  =  1,
     .format   =  VK_FORMAT_R32G32B32A32_SFLOAT,
     .offset   =  offsetof(GFX_Mesh_Instance, transform.r[3])},
    {.location = 8,
     .binding  =  1,
     .format   =  VK_FORMAT_R32G32B32A32_SFLOAT,
     .offset   =  offsetof(GFX_Mesh_Instance, color)},
  };

  VkPipelineVertexInputStateCreateInfo mesh_outline_vertex_input = mesh_vertex_input;

  mesh_outline_vertex_input.vertexAttributeDescriptionCount  =  ArrayCount(mesh_outline_attribute_descriptions);
  mesh_outline_vertex_input.pVertexAttributeDescriptions     =  mesh_outline_attribute_descriptions;

  String8 mesh_outline_shader_paths[] = {
    str8("./shaders/mesh_outline.vert.spv"),
    str8("./shaders/mesh_outline.frag.spv"),
  };

  VkShaderModule                  mesh_outline_shader_modules[2];
  VkPipelineShaderStageCreateInfo mesh_outline_shader_stages[2];

  gfx_vk_create_shader_stages(arena, mesh_outline_shader_paths, mesh_outline_shader_modules, mesh_outline_shader_stages);

  VkGraphicsPipelineCreateInfo mesh_outline_pipeline_ci = mesh_pipeline_ci;

  mesh_outline_pipeline_ci.stageCount          =  ArrayCount(mesh_outline_shader_stages);
  mesh_outline_pipeline_ci.pStages             =  mesh_outline_shader_stages;
  mesh_outline_pipeline_ci.pVertexInputState   =  &mesh_outline_vertex_input;
  mesh_outline_pipeline_ci.pDepthStencilState  =  &mesh_outline_depth_stencil;

  result = vkCreateGraphicsPipelines(gfx_state->device,
                                     VK_NULL_HANDLE,
                                     1,
                                     &mesh_outline_pipeline_ci,
                                     0,
                                     &gfx_state->mesh_outline_pipeline);

  Assert(result == VK_SUCCESS && gfx_state->mesh_outline_pipeline != VK_NULL_HANDLE);
  Assert(result == VK_SUCCESS);

  VkGraphicsPipelineCreateInfo mesh_outline_mask_pipeline_ci = mesh_outline_pipeline_ci;

  mesh_outline_mask_pipeline_ci.pDepthStencilState  =  &mesh_outline_mask_depth_stencil;
  mesh_outline_mask_pipeline_ci.pColorBlendState    =  &mesh_outline_mask_blend;

  result = vkCreateGraphicsPipelines(gfx_state->device,
                                     VK_NULL_HANDLE,
                                     1,
                                     &mesh_outline_mask_pipeline_ci,
                                     0,
                                     &gfx_state->mesh_outline_mask_pipeline);

  Assert(result == VK_SUCCESS && gfx_state->mesh_outline_mask_pipeline != VK_NULL_HANDLE);
  Assert(result == VK_SUCCESS);

  gfx_vk_destroy_shader_modules(mesh_outline_shader_modules);

  ////////////////////////////////
  //~ kti: Present Pipelines
  //
  // Fullscreen pass from the linear scene target to the UNORM swapchain. One
  // pipeline per swapchain format we accept; nothing else depends on it.

  VkPipelineLayoutCreateInfo present_layout_ci = {
    .sType           =  VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
    .setLayoutCount  =  1,
    .pSetLayouts     =  &gfx_state->descriptor_set_layout,
  };

  result = vkCreatePipelineLayout(gfx_state->device, &present_layout_ci, 0, &gfx_state->present_pipeline_layout);

  Assert(result == VK_SUCCESS);

  VkPipelineVertexInputStateCreateInfo present_vertex_input = {
    .sType  =  VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
  };

  VkPipelineColorBlendAttachmentState present_blend_attachment = {
    .blendEnable     =  VK_FALSE,
    .colorWriteMask  =  VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT,
  };

  VkPipelineColorBlendStateCreateInfo present_blend = {
    .sType            =  VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
    .attachmentCount  =  1,
    .pAttachments     =  &present_blend_attachment,
  };

  String8 present_shader_paths[] = {
    str8("./shaders/present.vert.spv"),
    str8("./shaders/present.frag.spv"),
  };

  VkShaderModule                  present_shader_modules[2];
  VkPipelineShaderStageCreateInfo present_shader_stages[2];

  gfx_vk_create_shader_stages(arena, present_shader_paths, present_shader_modules, present_shader_stages);

  for (I1 format_idx = 0; format_idx < GFX_PRESENT_FORMAT__COUNT; format_idx += 1)
  {
    VkFormat present_color_format = gfx_vk_present_formats[format_idx];

    VkPipelineRenderingCreateInfo present_rendering = {
      .sType                    =  VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO,
      .colorAttachmentCount     =  1,
      .pColorAttachmentFormats  =  &present_color_format,
    };

    VkGraphicsPipelineCreateInfo present_pipeline_ci = {
      .sType                =  VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
      .pNext                =  &present_rendering,
      .stageCount           =  ArrayCount(present_shader_stages),
      .pStages              =  present_shader_stages,
      .pVertexInputState    =  &present_vertex_input,
      .pInputAssemblyState  =  &input_assembly,
      .pViewportState       =  &viewport,
      .pRasterizationState  =  &raster,
      .pMultisampleState    =  &multisample,
      .pColorBlendState     =  &present_blend,
      .pDynamicState        =  &dynamic_state_ci,
      .layout               =  gfx_state->present_pipeline_layout,
      .renderPass           =  VK_NULL_HANDLE,
      .subpass              =  0,
    };

    result = vkCreateGraphicsPipelines(gfx_state->device,
                                       VK_NULL_HANDLE,
                                       1,
                                       &present_pipeline_ci,
                                       0,
                                       &gfx_state->present_pipelines[format_idx]);

    Assert(result == VK_SUCCESS && gfx_state->present_pipelines[format_idx] != VK_NULL_HANDLE);
  }

  gfx_vk_destroy_shader_modules(present_shader_modules);

  ////////////////////////////////
  //~ kti: Sampler

  VkFilter vk_filters[GFX_TEXTURE_FILTER__COUNT] = {
    [GFX_TEXTURE_FILTER__LINEAR]   =  VK_FILTER_LINEAR,
    [GFX_TEXTURE_FILTER__NEAREST]  =  VK_FILTER_NEAREST,
  };

  for (I1 filter = 0; filter < GFX_TEXTURE_FILTER__COUNT; filter += 1)
  {
    VkSamplerCreateInfo sampler_ci = {
      .sType                    =  VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
      .magFilter                =  vk_filters[filter],
      .minFilter                =  vk_filters[filter],
      .addressModeU             =  VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
      .addressModeV             =  VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
      .addressModeW             =  VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
      .anisotropyEnable         =  VK_FALSE,
      .maxAnisotropy            =  1.0f,
      .borderColor              =  VK_BORDER_COLOR_INT_OPAQUE_BLACK,
      .unnormalizedCoordinates  =  VK_FALSE,
      .compareEnable            =  VK_FALSE,
      .mipmapMode               =  VK_SAMPLER_MIPMAP_MODE_NEAREST,
    };

    vkCreateSampler(gfx_state->device, &sampler_ci, 0, &gfx_state->texture_samplers[filter]);
  }

  ////////////////////////////////
  //~ kti: Upload Command Pool

  VkCommandPoolCreateInfo upload_pool_ci = {
    .sType             =  VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
    .flags             =  VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT,
    .queueFamilyIndex  =  gfx_state->present_queue_index,
  };

  vkCreateCommandPool(gfx_state->device, &upload_pool_ci, 0, &gfx_state->upload_command_pool);

  ////////////////////////////////
  //~ kti: White Texture

  I1 white = 0xFFFFFFFF;

  gfx_state->white_texture = gfx_tex2d_alloc(GFX_TEXTURE_USAGE__STATIC, 1, 1, &white);
}

Internal void gfx_vk_recreate_swapchain(OS_Window *os_window, GFX_Window *vkw)
{
  I1 framebuffer_width  = (I1)(os_window->width * os_window->pixel_ratio);
  I1 framebuffer_height = (I1)(os_window->height * os_window->pixel_ratio);

  VkSurfaceCapabilitiesKHR surface_capabilities = {0};
  vkGetPhysicalDeviceSurfaceCapabilitiesKHR(gfx_state->physical_device, vkw->surface, &surface_capabilities);

  VkExtent2D surface_resolution = surface_capabilities.currentExtent;

  if (surface_resolution.width == I1_MAX)
  {
    VkExtent2D min = surface_capabilities.minImageExtent;
    VkExtent2D max = surface_capabilities.maxImageExtent;

    surface_resolution.width  = Clamp(min.width, framebuffer_width, max.width);
    surface_resolution.height = Clamp(min.height, framebuffer_height, max.height);
  }

  if (framebuffer_width > 0 && framebuffer_height > 0 &&
      surface_resolution.width > 0 && surface_resolution.height > 0 &&
      surface_capabilities.maxImageExtent.width > 0 && surface_capabilities.maxImageExtent.height > 0)
  {
    I1 desired_image_count = Max(2, surface_capabilities.minImageCount);

    if (surface_capabilities.maxImageCount != 0 && desired_image_count > surface_capabilities.maxImageCount)
    {
      desired_image_count = surface_capabilities.maxImageCount;
    }

    vkDeviceWaitIdle(gfx_state->device);

    //- kti: Destroy old resources (if they exist).
    for (L1 i = 0; i < vkw->image_count; i += 1)
    {
      vkDestroyImageView(gfx_state->device, vkw->swapchain_image_views[i], 0);
    }

    if (vkw->swapchain != VK_NULL_HANDLE)
    {
      vkDestroySwapchainKHR(gfx_state->device, vkw->swapchain, 0);

      vkw->swapchain = VK_NULL_HANDLE;
    }

    gfx_vk_destroy_image(vkw->depth);
    MemoryZeroStruct(&vkw->depth);

    gfx_vk_destroy_image(vkw->scene);
    MemoryZeroStruct(&vkw->scene);

    //- kti: The swapchain is UNORM: present.frag does the sRGB encoding itself
    // so it can dither in encoded space. The color space still has to be sRGB,
    // since that's how the compositor interprets the bytes.
    VkColorSpaceKHR  color_space       =  VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
    I1               found_format      =  0;

    if (vkw->surface_format_count == 1 && vkw->surface_formats[0].format == VK_FORMAT_UNDEFINED)
    {
      vkw->present_format  =  GFX_PRESENT_FORMAT__BGRA8;
      found_format         =  1;
    }
    else
    {
      for (I1 format_idx = 0; format_idx < GFX_PRESENT_FORMAT__COUNT && !found_format; format_idx += 1)
      {
        for (L1 i = 0; i < vkw->surface_format_count; i += 1)
        {
          if (   vkw->surface_formats[i].format     == gfx_vk_present_formats[format_idx]
              && vkw->surface_formats[i].colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR)
          {
            vkw->present_format  =  (GFX_Present_Format)format_idx;
            found_format         =  1;
            break;
          }
        }
      }
    }

    Assert(found_format);

    VkFormat color_format = gfx_vk_present_formats[vkw->present_format];

    VkSurfaceTransformFlagBitsKHR pre_transform = surface_capabilities.currentTransform;

    if (surface_capabilities.supportedTransforms & VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR)
    {
      pre_transform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;
    }

    // FIFO is guaranteed, synchronized to the compositor, and avoids rendering
    // frames which will only be replaced in the mailbox.
    VkPresentModeKHR present_mode = VK_PRESENT_MODE_FIFO_KHR;

    VkSwapchainCreateInfoKHR swpachain_ci = {
      .sType             =  VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR,
      .surface           =  vkw->surface,
      .minImageCount     =  desired_image_count,
      .imageFormat       =  color_format,
      .imageColorSpace   =  color_space,
      .imageExtent       =  surface_resolution,
      .imageArrayLayers  =  1,
      .imageUsage        =  VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT,
      .imageSharingMode  =  VK_SHARING_MODE_EXCLUSIVE,
      .preTransform      =  pre_transform,
      .compositeAlpha    =  VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR,
      .presentMode       =  present_mode,
      .clipped           =  VK_TRUE,
    };

    VkResult result = vkCreateSwapchainKHR(gfx_state->device, &swpachain_ci, 0, &vkw->swapchain);

    Assert(result == VK_SUCCESS);

    vkw->swapchain_extent = surface_resolution;

    ////////////////////////////////
    //~ kti: Per Frame

    I1 image_count = 0;
    result = vkGetSwapchainImagesKHR(gfx_state->device, vkw->swapchain, &image_count, 0);
    Assert(result == VK_SUCCESS && image_count <= GFX_MAX_SWAPCHAIN_IMAGES);

    for (L1 i = vkw->per_frame_count; i < image_count; i += 1)
    {
      GFX_Per_Frame *frame = &vkw->per_frame[i];

      //- kti: Fence

      VkFenceCreateInfo fence_ci = {
        .sType  =  VK_STRUCTURE_TYPE_FENCE_CREATE_INFO,
        .flags  =  VK_FENCE_CREATE_SIGNALED_BIT,
      };

      vkCreateFence(gfx_state->device, &fence_ci, 0, &frame->queue_submit_fence);

      //- kti: Command Buffer

      VkCommandPoolCreateInfo command_pool_ci = {
        .sType             =  VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
        .flags             =  VK_COMMAND_POOL_CREATE_TRANSIENT_BIT,
        .queueFamilyIndex  =  gfx_state->present_queue_index,
      };

      vkCreateCommandPool(gfx_state->device, &command_pool_ci, 0, &frame->command_pool);

      VkCommandBufferAllocateInfo command_buffer_alloc_info = {
        .sType               =  VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
        .commandPool         =  frame->command_pool,
        .level               =  VK_COMMAND_BUFFER_LEVEL_PRIMARY,
        .commandBufferCount  =  1,
      };

      vkAllocateCommandBuffers(gfx_state->device, &command_buffer_alloc_info, &frame->command_buffer);

      //- kti: Buffers
      frame->instance_buffer      = gfx_vk_create_mapped_buffer(sizeof(GFX_Rect_Instance) * MAX_RECTANGLE_COUNT, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
      frame->mesh_instance_buffer = gfx_vk_create_mapped_buffer(sizeof(GFX_Mesh_Instance) * MAX_MESH_INSTANCE_COUNT, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
    }

    // NOTE(kti): We keep spare frame resources when the swapchain shrinks.
    vkw->per_frame_count = Max(vkw->per_frame_count, image_count);
    vkw->image_count = image_count;

    result = vkGetSwapchainImagesKHR(gfx_state->device, vkw->swapchain, &vkw->image_count, vkw->swapchain_images);
    Assert(result == VK_SUCCESS);

    for (L1 i = 0; i < vkw->image_count; i += 1)
    {
      vkw->swapchain_image_views[i] = gfx_vk_create_image_view(vkw->swapchain_images[i], color_format, VK_IMAGE_ASPECT_COLOR_BIT);
    }

    ////////////////////////////////
    //~ kti: Depth Buffer

    VkImageCreateInfo depth_image_ci = {
      .sType          =  VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
      .imageType      =  VK_IMAGE_TYPE_2D,
      .format         =  VK_FORMAT_D32_SFLOAT_S8_UINT,
      .extent         =  {surface_resolution.width, surface_resolution.height, 1},
      .mipLevels      =  1,
      .arrayLayers    =  1,
      .samples        =  VK_SAMPLE_COUNT_1_BIT,
      .tiling         =  VK_IMAGE_TILING_OPTIMAL,
      .usage          =  VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT,
      .sharingMode    =  VK_SHARING_MODE_EXCLUSIVE,
      .initialLayout  =  VK_IMAGE_LAYOUT_UNDEFINED,
    };

    vkw->depth = gfx_vk_create_image(&depth_image_ci,
                                     VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT,
                                     VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);

    ////////////////////////////////
    //~ kti: Scene Color Target

    VkImageCreateInfo scene_image_ci = {
      .sType          =  VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
      .imageType      =  VK_IMAGE_TYPE_2D,
      .format         =  GFX_SCENE_COLOR_FORMAT,
      .extent         =  {surface_resolution.width, surface_resolution.height, 1},
      .mipLevels      =  1,
      .arrayLayers    =  1,
      .samples        =  VK_SAMPLE_COUNT_1_BIT,
      .tiling         =  VK_IMAGE_TILING_OPTIMAL,
      .usage          =  VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
      .sharingMode    =  VK_SHARING_MODE_EXCLUSIVE,
      .initialLayout  =  VK_IMAGE_LAYOUT_UNDEFINED,
    };

    vkw->scene = gfx_vk_create_image(&scene_image_ci, VK_IMAGE_ASPECT_COLOR_BIT, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
  }
  else
  {
    // Keep existing resources and retry recreation when the surface is drawable.
    vkw->swapchain_extent = (VkExtent2D){0};
  }
}

Internal GFX_Window *gfx_window_equip(OS_Window *window)
{
  GFX_Window *vkw = gfx_state->first_free_window;

  if (vkw == 0)
  {
    vkw = push_array(gfx_state->arena, GFX_Window, 1);
  }
  else
  {
    SLLStackPop(gfx_state->first_free_window);
    MemoryZeroStruct(vkw);
  }

  vkw->image_idx = I1_MAX;

  ////////////////////////////////
  //~ kti: Surface

  VkResult result;

#if defined(__APPLE__)
  if (vkCreateMetalSurfaceEXT == 0)
  {
    vkCreateMetalSurfaceEXT = (PFN_vkCreateMetalSurfaceEXT)vkGetInstanceProcAddr(gfx_state->instance, "vkCreateMetalSurfaceEXT");
  }

  VkMetalSurfaceCreateInfoEXT surface_ci = {
    .sType   =  VK_STRUCTURE_TYPE_METAL_SURFACE_CREATE_INFO_EXT,
    .pLayer  =  window->metal_layer,
  };
  result = vkCreateMetalSurfaceEXT(gfx_state->instance, &surface_ci, 0, &vkw->surface);
#else
  VkWaylandSurfaceCreateInfoKHR surface_ci = {
    .sType    =  VK_STRUCTURE_TYPE_WAYLAND_SURFACE_CREATE_INFO_KHR,
    .display  =  os_gfx_state->display,
    .surface  =  window->surface,
  };
  result = vkCreateWaylandSurfaceKHR(gfx_state->instance, &surface_ci, 0, &vkw->surface);
#endif
  Assert(result == VK_SUCCESS);

  VkBool32 supports = VK_FALSE;
  vkGetPhysicalDeviceSurfaceSupportKHR(gfx_state->physical_device,
                                       gfx_state->present_queue_index,
                                       vkw->surface,
                                       &supports);
  Assert(supports);

  vkGetPhysicalDeviceSurfaceFormatsKHR(gfx_state->physical_device, vkw->surface, &vkw->surface_format_count, 0);

  vkw->surface_formats = push_array(gfx_state->arena, VkSurfaceFormatKHR, vkw->surface_format_count);

  vkGetPhysicalDeviceSurfaceFormatsKHR(gfx_state->physical_device,
                                       vkw->surface,
                                       &vkw->surface_format_count,
                                       vkw->surface_formats);

  vkGetPhysicalDeviceSurfacePresentModesKHR(gfx_state->physical_device, vkw->surface, &vkw->present_mode_count, 0);

  vkw->present_modes = push_array(gfx_state->arena, VkPresentModeKHR, vkw->present_mode_count);

  vkGetPhysicalDeviceSurfacePresentModesKHR(gfx_state->physical_device,
                                            vkw->surface,
                                            &vkw->present_mode_count,
                                            vkw->present_modes);

  ////////////////////////////////
  //~ kti: Swapchain

  gfx_vk_recreate_swapchain(window, vkw);

  return vkw;
}

Internal void gfx_window_unequip(GFX_Window *vkw)
{
  ////////////////////////////////
  //~ kti: Destroy Per frame Resources

  //- kti: Wait for all GPU work to finish (including presents).
  vkQueueWaitIdle(gfx_state->queue);

  //- kti: Free per frame resources.
  for (L1 i = 0; i < vkw->per_frame_count; i += 1)
  {
    GFX_Per_Frame *frame = &vkw->per_frame[i];

    if (frame->queue_submit_fence != VK_NULL_HANDLE)
    {
      vkDestroyFence(gfx_state->device, frame->queue_submit_fence, 0);
    }

    if (frame->command_pool != VK_NULL_HANDLE)
    {
      vkDestroyCommandPool(gfx_state->device, frame->command_pool, 0);
    }

    //- kti: Free instance buffers.
    gfx_vk_destroy_buffer(frame->instance_buffer);
    gfx_vk_destroy_buffer(frame->mesh_instance_buffer);

    //- kti: Recycle semaphores.
    gfx_vk_recycle_semaphore(frame->swapchain_acquire_semaphore);
    gfx_vk_recycle_semaphore(frame->swapchain_release_semaphore);
  }

  ////////////////////////////////
  //~ kti: Destroy Per Window Resources

  for (L1 i = 0; i < vkw->image_count; i += 1)
  {
    vkDestroyImageView(gfx_state->device, vkw->swapchain_image_views[i], 0);
  }

  gfx_vk_destroy_image(vkw->scene);
  gfx_vk_destroy_image(vkw->depth);
  vkDestroySwapchainKHR(gfx_state->device, vkw->swapchain, 0);
  vkDestroySurfaceKHR(gfx_state->instance, vkw->surface, 0);

  if (vkw->image_idx < vkw->image_count)
  {
    Assert(gfx_state->recording_frame_count > 0);

    gfx_state->recording_frame_count  -=  1;
    vkw->image_idx                    =   I1_MAX;
  }

  gfx_collect_resources(gfx_state->recording_frame_count == 0);
  SLLStackPush(gfx_state->first_free_window, vkw);
}

Internal void gfx_window_begin_frame(OS_Window *os_window, GFX_Window *vkw)
{
  ProfBeginFunc();
  Assert(vkw->image_idx == I1_MAX);
  gfx_collect_resources(0);

  ////////////////////////////////
  //~ kti: Acquire image

  I1 framebuffer_width  = (I1)(os_window->width * os_window->pixel_ratio);
  I1 framebuffer_height = (I1)(os_window->height * os_window->pixel_ratio);
  I1 image_idx = I1_MAX;
  VkSemaphore acquire_semaphore = VK_NULL_HANDLE;

  if (framebuffer_width > 0 && framebuffer_height > 0)
  {
    if (vkw->swapchain == VK_NULL_HANDLE ||
        framebuffer_width != vkw->swapchain_extent.width ||
        framebuffer_height != vkw->swapchain_extent.height)
    {
      gfx_vk_recreate_swapchain(os_window, vkw);
    }

    if (vkw->swapchain_extent.width > 0 && vkw->swapchain_extent.height > 0)
    {
      acquire_semaphore = gfx_vk_take_semaphore();

      for (L1 try = 0; try < 2 && vkw->swapchain_extent.width > 0 && vkw->swapchain_extent.height > 0; try += 1)
      {
        VkResult img_acquire_result = vkAcquireNextImageKHR(gfx_state->device,
            vkw->swapchain,
            L1_MAX,
            acquire_semaphore,
            VK_NULL_HANDLE,
            &image_idx);

        // SUBOPTIMAL still acquires an image and signals the semaphore.
        if (img_acquire_result == VK_SUCCESS || img_acquire_result == VK_SUBOPTIMAL_KHR)
        {
          break;
        }

        image_idx = I1_MAX;

        if (img_acquire_result == VK_ERROR_OUT_OF_DATE_KHR)
        {
          gfx_vk_recreate_swapchain(os_window, vkw);
        }
        else
        {
          break;
        }
      }
    }
  }

  if (image_idx == I1_MAX)
  {
    gfx_vk_recycle_semaphore(acquire_semaphore);
  }
  else
  {
    //- kti: Wait for previous work submitted to this image is complete.
    ProfBegin("Wait for frame fence");
    vkWaitForFences(gfx_state->device, 1, &vkw->per_frame[image_idx].queue_submit_fence, VK_TRUE, L1_MAX);
    ProfEnd();
    vkResetFences(gfx_state->device, 1, &vkw->per_frame[image_idx].queue_submit_fence);

    //- kti: Recycle old semaphore and store new one.
    gfx_vk_recycle_semaphore(vkw->per_frame[image_idx].swapchain_acquire_semaphore);

    vkw->per_frame[image_idx].swapchain_acquire_semaphore = acquire_semaphore;

    // TODO(kti): Look into whether or not we need to release resources.
    vkResetCommandPool(gfx_state->device,
                       vkw->per_frame[image_idx].command_pool,
                       VK_COMMAND_POOL_RESET_RELEASE_RESOURCES_BIT);

    ////////////////////////////////
    //~ kti: Begin Rendering

    VkCommandBuffer          cmd         =  vkw->per_frame[image_idx].command_buffer;
    VkCommandBufferBeginInfo begin_info  =  {
      .sType  =  VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
      .flags  =  VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
    };

    vkBeginCommandBuffer(cmd, &begin_info);

    //- kti: The scene and depth targets are shared by all frames in flight, so
    // wait for the previous frame's use of them (the present pass sampling the
    // scene, and depth/stencil writes) before overwriting them.
    gfx_vk_transition_image_layout(cmd,
                                   vkw->scene.image,
                                   VK_IMAGE_LAYOUT_UNDEFINED,
                                   VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                                   VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                                   VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                                   VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                                   VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT);

    VkImageMemoryBarrier2 depth_barrier = {
      .sType                =  VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
      .srcStageMask         =  VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT,
      .srcAccessMask        =  VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
      .dstStageMask         =  VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT,
      .dstAccessMask        =  VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
      .oldLayout            =  VK_IMAGE_LAYOUT_UNDEFINED,
      .newLayout            =  VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
      .srcQueueFamilyIndex  =  VK_QUEUE_FAMILY_IGNORED,
      .dstQueueFamilyIndex  =  VK_QUEUE_FAMILY_IGNORED,
      .image                =  vkw->depth.image,
      .subresourceRange     =  {
        .aspectMask      =  VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT,
        .baseMipLevel    =  0,
        .levelCount      =  1,
        .baseArrayLayer  =  0,
        .layerCount      =  1,
      },
    };
    VkDependencyInfo depth_dependency = {
      .sType                    =  VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
      .imageMemoryBarrierCount  =  1,
      .pImageMemoryBarriers     =  &depth_barrier,
    };

    vkCmdPipelineBarrier2(cmd, &depth_dependency);

    VkClearValue clear_value = {.color = {{0.0f, 0.0f, 0.0f, 1.0f}}};

    VkClearValue              depth_clear_value  =  {.depthStencil = {1.0f, 0}};
    VkRenderingAttachmentInfo color_attachment   =  {
      .sType        =  VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
      .imageView    =  vkw->scene.view,
      .imageLayout  =  VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
      .loadOp       =  VK_ATTACHMENT_LOAD_OP_CLEAR,
      .storeOp      =  VK_ATTACHMENT_STORE_OP_STORE,
      .clearValue   =  clear_value,
    };
    VkRenderingAttachmentInfo depth_attachment  =  {
       .sType        =  VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
       .imageView    =  vkw->depth.view,
       .imageLayout  =  VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
       .loadOp       =  VK_ATTACHMENT_LOAD_OP_CLEAR,
       .storeOp      =  VK_ATTACHMENT_STORE_OP_DONT_CARE,
       .clearValue   =  depth_clear_value,
    };

    VkRenderingInfo rendering_info = {
      .sType       =  VK_STRUCTURE_TYPE_RENDERING_INFO_KHR,
      .renderArea  =  {
        .offset = {0, 0},
        .extent = {
          .width   =  vkw->swapchain_extent.width,
          .height  =  vkw->swapchain_extent.height,
        }
      },
      .layerCount            =  1,
      .colorAttachmentCount  =  1,
      .pColorAttachments     =  &color_attachment,
      .pDepthAttachment      =  &depth_attachment,
      .pStencilAttachment    =  &depth_attachment,
    };

    vkCmdBeginRendering(cmd, &rendering_info);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, gfx_state->pipeline);

    VkViewport viewport = {
      .width     =  vkw->swapchain_extent.width,
      .height    =  vkw->swapchain_extent.height,
      .minDepth  =  0.0f,
      .maxDepth  =  1.0f,
    };

    vkCmdSetViewport(cmd, 0, 1, &viewport);
    vkCmdSetCullMode(cmd, VK_CULL_MODE_NONE);
    vkCmdSetFrontFace(cmd, VK_FRONT_FACE_CLOCKWISE);

    gfx_state->recording_frame_count                +=  1;
    vkw->per_frame[image_idx].rect_instances_count  =   0;
    vkw->per_frame[image_idx].mesh_instance_count   =   0;
  }

  vkw->image_idx = image_idx;

  ProfEnd();
}

Internal void gfx_window_submit(OS_Window *os_window, GFX_Window *vkw, GFX_Pass_List passes)
{
  ProfBeginFunc();

  I1 image_idx = vkw->image_idx;

  if (image_idx < vkw->image_count)
  {
    GFX_Per_Frame      *frame                =  &vkw->per_frame[image_idx];
    VkCommandBuffer    cmd                   =  frame->command_buffer;
    GFX_Rect_Instance  *rect_instances       =  (GFX_Rect_Instance *)frame->instance_buffer.ptr;
    L1                 rect_instances_count  =  frame->rect_instances_count;
    GFX_Mesh_Instance  *mesh_instances       =  (GFX_Mesh_Instance *)frame->mesh_instance_buffer.ptr;
    L1                 mesh_instance_count   =  frame->mesh_instance_count;

    for (GFX_Pass *pass = passes.first; pass != 0; pass = pass->next)
    {
      if (pass->kind == GFX_PASS_KIND__RECT)
      {
        GFX_Rect_Pass  rect_pass  =  pass->rect;
        VkDeviceSize   offset     =  {0};
        VkViewport     viewport   =  {
          .width     =  vkw->swapchain_extent.width,
          .height    =  vkw->swapchain_extent.height,
          .minDepth  =  0.0f,
          .maxDepth  =  1.0f,
        };

        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, gfx_state->pipeline);
        vkCmdBindVertexBuffers(cmd, 0, 1, &frame->instance_buffer.buffer, &offset);
        vkCmdSetViewport(cmd, 0, 1, &viewport);
        vkCmdSetCullMode(cmd, VK_CULL_MODE_NONE);
        vkCmdSetFrontFace(cmd, VK_FRONT_FACE_CLOCKWISE);

        for (GFX_Rect_Batch *batch = rect_pass.first_batch; batch != 0; batch = batch->next)
        {
          // TODO(kti): For now we skip batches that would exceed the max count and continue, in case the next one
          // doesn't. We could also clip the batch and break. Alternatively we could allocate a buffer that could
          // contain the entire batch. This would allow for "infinite" rectangle counts.
          if (rect_instances_count + batch->instance_count > MAX_RECTANGLE_COUNT)
          {
            printf("Max number of rectangle instances reached for frame. Skipping batch.\n");
            continue;
          }

          //- kti: Clip
          VkRect2D scissor = {
            .offset = {
              .x  =  0,
              .y  =  0,
            },
            .extent = {
              .width   =  vkw->swapchain_extent.width,
              .height  =  vkw->swapchain_extent.height,
            },
          };
          if (batch->clip_rect.x     !=  0.0f
              || batch->clip_rect.y  !=  0.0f
              || batch->clip_rect.z  >   0.0f
              || batch->clip_rect.w  >   0.0f)
          {
            F4  screen_rect   =  {{0, 0, os_window->width, os_window->height}};
            F4  intersection  =  rect_overlap(screen_rect, batch->clip_rect);
            D1  scale         =  os_window->pixel_ratio;

            if (intersection.z >= 0.0f && intersection.w >= 0.0f)
            {
              scissor.offset.x       =  floor(intersection.x * scale);
              scissor.offset.y       =  floor(intersection.y * scale);
              scissor.extent.width   =  ceil((intersection.x + intersection.z) * scale) - scissor.offset.x;
              scissor.extent.height  =  ceil((intersection.y + intersection.w) * scale) - scissor.offset.y;
            }
            else
            {
              // NOTE(kti): Clip and screen rect don't overlap, we can skip the batch.
              continue;
            }
          }

          vkCmdSetScissor(cmd, 0, 1, &scissor);

          //- kti: Texture
          GFX_Texture *texture = batch->texture;

          if (texture == 0)
          {
            texture = gfx_state->white_texture;
          }

          if (texture == 0 || texture->image.view == VK_NULL_HANDLE)
          {
            continue;
          }

          VkDescriptorImageInfo image_info = {
            .sampler      =  gfx_state->texture_samplers[texture->filter],
            .imageView    =  texture->image.view,
            .imageLayout  =  VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
          };
          VkWriteDescriptorSet write = {
            .sType            =  VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
            .dstBinding       =  0,
            .descriptorCount  =  1,
            .descriptorType   =  VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            .pImageInfo       =  &image_info,
          };

          vkCmdPushDescriptorSetKHR(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, gfx_state->pipeline_layout, 0, 1, &write);

          //- kti: Push Constants
          F1 push_data[4] = {os_window->width, os_window->height, (F1)texture->width, (F1)texture->height};

          vkCmdPushConstants(cmd,
                             gfx_state->pipeline_layout,
                             VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                             0,
                             sizeof(push_data),
                             push_data);

          //- kti: Draw
          memmove(rect_instances + rect_instances_count,
                  batch->instances,
                  batch->instance_count * sizeof(GFX_Rect_Instance));
          vkCmdDraw(cmd, 6, batch->instance_count, 0, rect_instances_count);

          rect_instances_count += batch->instance_count;
        }
      }
      else if (pass->kind == GFX_PASS_KIND__CLEAR_DEPTH)
      {
        F4 clear_rect = rect_overlap((F4){{0, 0, os_window->width, os_window->height}}, pass->clear_depth.rect);

        if (clear_rect.z > 0.0f && clear_rect.w > 0.0f)
        {
          VkClearAttachment clear_attachment = {
            .aspectMask               =  VK_IMAGE_ASPECT_DEPTH_BIT,
            .clearValue.depthStencil  =  {pass->clear_depth.depth, 0},
          };
          VkClearRect vk_clear_rect = {
            .rect = {
              .offset = {
                .x  =  clear_rect.x * os_window->pixel_ratio,
                .y  =  clear_rect.y * os_window->pixel_ratio,
              },
              .extent = {
                .width   =  clear_rect.z * os_window->pixel_ratio,
                .height  =  clear_rect.w * os_window->pixel_ratio,
              },
            },
            .baseArrayLayer  =  0,
            .layerCount      =  1,
          };

          vkCmdClearAttachments(cmd, 1, &clear_attachment, 1, &vk_clear_rect);
        }
      }
      else if (pass->kind == GFX_PASS_KIND__MESH || pass->kind == GFX_PASS_KIND__MESH_OUTLINE)
      {
        GFX_Mesh_Pass  mesh_pass        =  pass->mesh;
        I1             is_outline_pass  =  pass->kind == GFX_PASS_KIND__MESH_OUTLINE;
        F4             viewport_rect    =  mesh_pass.viewport_rect;
        F4             screen_rect      =  {{0, 0, os_window->width, os_window->height}};

        if (viewport_rect.z <= 0.0f || viewport_rect.w <= 0.0f)
        {
          viewport_rect = (F4){{0, 0, os_window->width, os_window->height}};
        }

        viewport_rect = rect_overlap(screen_rect, viewport_rect);

        if (viewport_rect.z <= 0.0f || viewport_rect.w <= 0.0f)
        {
          continue;
        }

        VkViewport viewport = {
          .x         =  viewport_rect.x * os_window->pixel_ratio,
          .y         =  (viewport_rect.y + viewport_rect.w) * os_window->pixel_ratio,
          .width     =  viewport_rect.z * os_window->pixel_ratio,
          .height    =  -viewport_rect.w * os_window->pixel_ratio,
          .minDepth  =  0.0f,
          .maxDepth  =  1.0f,
        };
        VkRect2D scissor = {
          .offset = {
            .x  =  viewport_rect.x * os_window->pixel_ratio,
            .y  =  viewport_rect.y * os_window->pixel_ratio,
          },
          .extent = {
            .width   =  viewport_rect.z * os_window->pixel_ratio,
            .height  =  viewport_rect.w * os_window->pixel_ratio,
          },
        };
        GFX_Mesh_Push_Constants mesh_push = {
          .view_projection  =  mesh_pass.view_projection,
          .viewport_size    =  {{viewport_rect.z, viewport_rect.w}},
        };

        VkPipeline       mesh_pipeline  =  is_outline_pass ? gfx_state->mesh_outline_pipeline : gfx_state->mesh_pipeline;
        VkCullModeFlags  cull_mode      =  VK_CULL_MODE_NONE;

        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, mesh_pipeline);
        vkCmdSetCullMode(cmd, cull_mode);
        vkCmdSetViewport(cmd, 0, 1, &viewport);
        vkCmdSetScissor(cmd, 0, 1, &scissor);

        for (GFX_Mesh_Batch *batch = mesh_pass.first_batch; batch != 0; batch = batch->next)
        {
          if (batch->vertex_buffer == 0
              || batch->vertex_buffer->main.buffer               ==  VK_NULL_HANDLE
              || batch->vertex_buffer->kind                      !=  GFX_BUFFER_KIND__VERTEX
              || batch->index_buffer                             ==  0
              || batch->index_buffer->main.buffer                ==  VK_NULL_HANDLE
              || batch->index_buffer->kind                       !=  GFX_BUFFER_KIND__INDEX
              || batch->vertex_count                             ==  0
              || batch->index_count                              ==  0 
              || batch->instance_count                           ==  0
              || batch->vertex_offset % sizeof(GFX_Mesh_Vertex)  !=  0
              || batch->index_offset % sizeof(I1)                !=  0
              || batch->index_count                              >   I1_MAX
              || batch->vertex_offset                            >   batch->vertex_buffer->main.size
              || batch->vertex_count                             >   (batch->vertex_buffer->main.size - batch->vertex_offset) / sizeof(GFX_Mesh_Vertex)
              || batch->index_offset                             >   batch->index_buffer->main.size
              || batch->index_count                              >   (batch->index_buffer->main.size - batch->index_offset) / sizeof(I1))
          {
            continue;
          }

          if (mesh_instance_count + batch->instance_count > MAX_MESH_INSTANCE_COUNT)
          {
            printf("Max mesh instance count reached for frame. Skipping batch.\n");
            continue;
          }

          memmove(mesh_instances + mesh_instance_count,
                  batch->instances,
                  batch->instance_count * sizeof(GFX_Mesh_Instance));

          VkBuffer vertex_buffers[] = {
            batch->vertex_buffer->main.buffer,
            frame->mesh_instance_buffer.buffer,
          };
          VkDeviceSize vertex_offsets[] = {
            batch->vertex_offset,
            mesh_instance_count * sizeof(GFX_Mesh_Instance),
          };

          vkCmdBindVertexBuffers(cmd, 0, ArrayCount(vertex_buffers), vertex_buffers, vertex_offsets);
          vkCmdBindIndexBuffer(cmd, batch->index_buffer->main.buffer, batch->index_offset, VK_INDEX_TYPE_UINT32);

          if (is_outline_pass)
          {
            mesh_push.outline_offset = (F2){0};

            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, gfx_state->mesh_outline_mask_pipeline);
            vkCmdSetCullMode(cmd, VK_CULL_MODE_NONE);
            vkCmdPushConstants(cmd, gfx_state->mesh_pipeline_layout, VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(mesh_push), &mesh_push);
            vkCmdDrawIndexed(cmd, batch->index_count, batch->instance_count, 0, 0, 0);
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, gfx_state->mesh_outline_pipeline);
            vkCmdSetCullMode(cmd, VK_CULL_MODE_NONE);

            F2 outline_directions[] = {
              {{1.0000000f, 0.0000000f}},
              {{0.9238795f, 0.3826834f}},
              {{0.7071068f, 0.7071068f}},
              {{0.3826834f, 0.9238795f}},
              {{0.0000000f, 1.0000000f}},
              {{-0.3826834f, 0.9238795f}},
              {{-0.7071068f, 0.7071068f}},
              {{-0.9238795f, 0.3826834f}},
              {{-1.0000000f, 0.0000000f}},
              {{-0.9238795f, -0.3826834f}},
              {{-0.7071068f, -0.7071068f}},
              {{-0.3826834f, -0.9238795f}},
              {{0.0000000f, -1.0000000f}},
              {{0.3826834f, -0.9238795f}},
              {{0.7071068f, -0.7071068f}},
              {{0.9238795f, -0.3826834f}},
            };

            for (L1 direction_idx = 0; direction_idx < ArrayCount(outline_directions); direction_idx += 1)
            {
              mesh_push.outline_offset = scale(outline_directions[direction_idx], batch->outline_width);

              vkCmdPushConstants(cmd, gfx_state->mesh_pipeline_layout, VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(mesh_push), &mesh_push);
              vkCmdDrawIndexed(cmd, batch->index_count, batch->instance_count, 0, 0, 0);
            }
          }
          else
          {
            mesh_push.outline_offset = (F2){0};

            vkCmdPushConstants(cmd, gfx_state->mesh_pipeline_layout, VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(mesh_push), &mesh_push);
            vkCmdDrawIndexed(cmd, batch->index_count, batch->instance_count, 0, 0, 0);
          }

          mesh_instance_count += batch->instance_count;
        }
      }
    }

    frame->rect_instances_count  =  rect_instances_count;
    frame->mesh_instance_count   =  mesh_instance_count;
  }

  ProfEnd();
}

Internal void gfx_window_end_frame(OS_Window *os_window, GFX_Window *vkw)
{
  ProfBeginFunc();

  I1 image_idx = vkw->image_idx;

  if (image_idx < vkw->image_count)
  {
    VkCommandBuffer cmd = vkw->per_frame[image_idx].command_buffer;

    ////////////////////////////////
    //~ kti: End Rendering

    vkCmdEndRendering(cmd);

    ////////////////////////////////
    //~ kti: Present Pass
    //
    // Linear scene -> sRGB-encoded, dithered swapchain image.

    gfx_vk_transition_image_layout(cmd,
                                   vkw->scene.image,
                                   VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                                   VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                                   VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                                   VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
                                   VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                                   VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT);

    //- kti: Source stage matches the acquire semaphore's wait stage, so this
    // layout transition happens after the image is actually available.
    gfx_vk_transition_image_layout(cmd,
                                   vkw->swapchain_images[image_idx],
                                   VK_IMAGE_LAYOUT_UNDEFINED,
                                   VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                                   0,
                                   VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                                   VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                                   VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT);

    VkRenderingAttachmentInfo present_attachment = {
      .sType        =  VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
      .imageView    =  vkw->swapchain_image_views[image_idx],
      .imageLayout  =  VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
      .loadOp       =  VK_ATTACHMENT_LOAD_OP_DONT_CARE,
      .storeOp      =  VK_ATTACHMENT_STORE_OP_STORE,
    };

    VkRect2D present_area = {
      .offset  =  {0, 0},
      .extent  =  vkw->swapchain_extent,
    };

    VkRenderingInfo present_rendering_info = {
      .sType                 =  VK_STRUCTURE_TYPE_RENDERING_INFO_KHR,
      .renderArea            =  present_area,
      .layerCount            =  1,
      .colorAttachmentCount  =  1,
      .pColorAttachments     =  &present_attachment,
    };

    VkViewport present_viewport = {
      .width     =  vkw->swapchain_extent.width,
      .height    =  vkw->swapchain_extent.height,
      .minDepth  =  0.0f,
      .maxDepth  =  1.0f,
    };

    VkDescriptorImageInfo scene_image_info = {
      .sampler      =  gfx_state->texture_samplers[GFX_TEXTURE_FILTER__NEAREST],
      .imageView    =  vkw->scene.view,
      .imageLayout  =  VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
    };

    VkWriteDescriptorSet scene_write = {
      .sType            =  VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
      .dstBinding       =  0,
      .descriptorCount  =  1,
      .descriptorType   =  VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
      .pImageInfo       =  &scene_image_info,
    };

    vkCmdBeginRendering(cmd, &present_rendering_info);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, gfx_state->present_pipelines[vkw->present_format]);
    vkCmdSetViewport(cmd, 0, 1, &present_viewport);
    vkCmdSetScissor(cmd, 0, 1, &present_area);
    vkCmdSetCullMode(cmd, VK_CULL_MODE_NONE);
    vkCmdSetFrontFace(cmd, VK_FRONT_FACE_CLOCKWISE);
    vkCmdPushDescriptorSetKHR(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, gfx_state->present_pipeline_layout, 0, 1, &scene_write);
    vkCmdDraw(cmd, 3, 1, 0, 0);
    vkCmdEndRendering(cmd);

    gfx_vk_transition_image_layout(cmd,
                                   vkw->swapchain_images[image_idx],
                                   VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                                   VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
                                   VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                                   0,
                                   VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                                   VK_PIPELINE_STAGE_2_BOTTOM_OF_PIPE_BIT);

    vkEndCommandBuffer(cmd);

    if (vkw->per_frame[image_idx].swapchain_release_semaphore == VK_NULL_HANDLE)
    {
      vkw->per_frame[image_idx].swapchain_release_semaphore = gfx_vk_take_semaphore();
    }

    //- kti: Only the present pass touches the swapchain image, so the scene can
    // render before the presentation engine has released it.
    VkPipelineStageFlags  wait_stage   =  {VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT};
    VkSubmitInfo          submit_info  =  {
      .sType                 =  VK_STRUCTURE_TYPE_SUBMIT_INFO,
      .waitSemaphoreCount    =  1,
      .pWaitSemaphores       =  &vkw->per_frame[image_idx].swapchain_acquire_semaphore,
      .pWaitDstStageMask     =  &wait_stage,
      .commandBufferCount    =  1,
      .pCommandBuffers       =  &cmd,
      .signalSemaphoreCount  =  1,
      .pSignalSemaphores     =  &vkw->per_frame[image_idx].swapchain_release_semaphore,
    };

    vkQueueSubmit(gfx_state->queue, 1, &submit_info, vkw->per_frame[image_idx].queue_submit_fence);
    Assert(gfx_state->recording_frame_count > 0);

    gfx_state->recording_frame_count  -=  1;
    vkw->image_idx                    =   I1_MAX;

    ////////////////////////////////
    //~ kti: Present

    VkPresentInfoKHR present_info = {
      .sType               =  VK_STRUCTURE_TYPE_PRESENT_INFO_KHR,
      .waitSemaphoreCount  =  1,
      .pWaitSemaphores     =  &vkw->per_frame[image_idx].swapchain_release_semaphore,
      .swapchainCount      =  1,
      .pSwapchains         =  &vkw->swapchain,
      .pImageIndices       =  &image_idx,
    };

#if !defined(__APPLE__)
    os_wayland_window_request_frame(os_window);
#endif

    VkResult result = vkQueuePresentKHR(gfx_state->queue, &present_info);

    if (result == VK_SUBOPTIMAL_KHR || result == VK_ERROR_OUT_OF_DATE_KHR)
    {
      gfx_vk_recreate_swapchain(os_window, vkw);
    }
    else if (result != VK_SUCCESS)
    {
      printf("Failed to present swapchain image.\n");
    }
  }

  gfx_collect_resources(0);
  ProfEnd();
}
