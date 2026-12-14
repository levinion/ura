#include "render/bridge/internal.hpp"
#include "core/log.hpp"
#include <array>
#include <cstring>
#include <algorithm>
#include <new>

namespace ura::render::hierro_backend {

namespace {

  bool update_from_buffer(
    wlr_texture* wlr_texture,
    wlr_buffer* buffer,
    const pixman_region32_t* damage
  ) {
    Texture* texture = Texture::from(wlr_texture);
    if (!texture->mutable_texture || !texture->is_shm)
      return false;
    if (
      buffer->width != static_cast<int>(texture->base.width)
      || buffer->height != static_cast<int>(texture->base.height)
    ) {
      return false;
    }

    wlr_dmabuf_attributes attributes {};
    if (
      texture->owner->dmabuf_supported
      && wlr_buffer_get_dmabuf(buffer, &attributes)
    )
      return false;

    void* data = nullptr;
    uint32_t format = DRM_FORMAT_INVALID;
    size_t stride = 0;
    if (!wlr_buffer_begin_data_ptr_access(
          buffer,
          WLR_BUFFER_DATA_PTR_ACCESS_READ,
          &data,
          &format,
          &stride
        )) {
      return false;
    }

    bool ok = false;
    if (format == texture->drm_format) {
      const auto* pixels = static_cast<const uint8_t*>(data);
      if (!damage) {
        const std::array<pixman_box32_t, 1> full {
          { { 0, 0, static_cast<int32_t>(texture->base.width),
              static_cast<int32_t>(texture->base.height) } }
        };
        ok = texture->upload_shm_pixels(pixels, stride, full);
      } else if (pixman_region32_empty(damage)) {
        ok = true;
      } else {
        int count = 0;
        const auto* rects = pixman_region32_rectangles(damage, &count);
        // Uploading each rectangle separately is only a win while the
        // rectangles stay sparse. Collapse to the bounding box when there
        // are too many of them to copy individually, or when the box is
        // nearly full anyway (a multi-rect TUI refresh is neither: it is a
        // handful of thin rows spread over the whole surface).
        const auto rect_area = [](const pixman_box32_t& box) {
          return static_cast<int64_t>(box.x2 - box.x1)
            * static_cast<int64_t>(box.y2 - box.y1);
        };
        bool collapse = count > 64;
        if (!collapse) {
          int64_t dirty_area = 0;
          for (int i = 0; i < count; i++) dirty_area += rect_area(rects[i]);
          const int64_t extents_area =
            rect_area(*pixman_region32_extents(damage));
          collapse = extents_area <= dirty_area * 3 / 2;
        }
        if (collapse) {
          const pixman_box32_t extents = *pixman_region32_extents(damage);
          const std::array<pixman_box32_t, 1> box { { extents } };
          ok = texture->upload_shm_pixels(pixels, stride, box);
        } else {
          ok = texture->upload_shm_pixels(
            pixels,
            stride,
            std::span<const pixman_box32_t>(rects, static_cast<size_t>(count))
          );
        }
      }
    }
    wlr_buffer_end_data_ptr_access(buffer);
    return ok;
  }

  bool read_pixels(
    wlr_texture* wlr_texture,
    const wlr_texture_read_pixels_options* options
  ) {
    Texture* texture = Texture::from(wlr_texture);
    if (!texture->owner || !options || !options->data)
      return false;
    if (!DrmFormat::from_drm(options->format))
      return false;

    wlr_box source {};
    wlr_texture_read_pixels_options_get_src_box(options, wlr_texture, &source);
    if (source.width <= 0 || source.height <= 0)
      return false;
    if (options->stride < static_cast<uint32_t>(source.width) * 4)
      return false;

    auto* destination = static_cast<uint8_t*>(options->data)
      + static_cast<size_t>(options->dst_y) * options->stride
      + static_cast<size_t>(options->dst_x) * 4;

    if (texture->is_shm) {
      if (!texture->image)
        return false;
      Renderer* renderer = texture->owner;
      // An asynchronous upload may still own the image, including its
      // pending layout transitions. Serialise the (rare, inherently
      // blocking) CPU readback against it before touching the image.
      if (texture->pending_upload_serial > 0) {
        (void)renderer->wait_retire_serial(texture->pending_upload_serial);
        texture->pending_upload_serial = 0;
      }

      vk::Buffer readback = nullptr;
      vk::DeviceMemory memory = nullptr;
      void* mapped = nullptr;
      const auto size = static_cast<vk::DeviceSize>(source.width)
        * static_cast<vk::DeviceSize>(source.height) * 4;
      if (!renderer->create_host_buffer(size, readback, memory, &mapped))
        return false;

      bool ok = renderer->copy_image_to_host(
        texture->image,
        texture->layout,
        vk::ImageLayout::eShaderReadOnlyOptimal,
        readback,
        source.x,
        source.y,
        static_cast<uint32_t>(source.width),
        static_cast<uint32_t>(source.height)
      );
      if (ok)
        texture->layout = vk::ImageLayout::eShaderReadOnlyOptimal;
      if (ok) {
        const size_t src_stride = static_cast<size_t>(source.width) * 4;
        if (options->format == texture->drm_format) {
          const auto* source_pixels = static_cast<const uint8_t*>(mapped);
          for (int y = 0; y < source.height; y++) {
            memcpy(
              destination + static_cast<size_t>(y) * options->stride,
              source_pixels + static_cast<size_t>(y) * src_stride,
              src_stride
            );
          }
        } else {
          std::vector<uint8_t> rgba;
          ok = drm_convert_to_rgba(
            static_cast<const uint8_t*>(mapped),
            src_stride,
            source.width,
            source.height,
            texture->drm_format,
            rgba
          );
          if (ok) {
            ok = rgba_convert_to_drm(
              rgba.data(),
              src_stride,
              destination,
              options->stride,
              source.width,
              source.height,
              options->format
            );
          }
        }
      }

      auto device = renderer->device();
      device.unmapMemory(memory);
      device.destroyBuffer(readback);
      device.freeMemory(memory);
      return ok;
    }

    Buffer* buffer = texture->buffer;
    if (!buffer || !buffer->image)
      return false;
    if (!(buffer->usage & vk::ImageUsageFlagBits::eTransferSrc))
      return false;
    Renderer* renderer = texture->owner;
    if (!buffer->ensure_sampled_layout())
      return false;

    vk::Buffer readback = nullptr;
    vk::DeviceMemory memory = nullptr;
    void* mapped = nullptr;
    const auto size = static_cast<vk::DeviceSize>(buffer->width)
      * static_cast<vk::DeviceSize>(buffer->height) * 4;
    if (!renderer->create_host_buffer(size, readback, memory, &mapped))
      return false;

    bool ok = renderer->copy_image_to_host(
      buffer->image,
      buffer->layout,
      vk::ImageLayout::eShaderReadOnlyOptimal,
      readback,
      0,
      0,
      static_cast<uint32_t>(buffer->width),
      static_cast<uint32_t>(buffer->height)
    );
    if (ok)
      buffer->layout = vk::ImageLayout::eShaderReadOnlyOptimal;
    if (ok) {
      std::vector<uint8_t> rgba;
      ok = drm_convert_to_rgba(
        static_cast<const uint8_t*>(mapped),
        static_cast<size_t>(buffer->width) * 4,
        buffer->width,
        buffer->height,
        buffer->drm_format,
        rgba
      );
      if (ok) {
        const size_t rgba_stride = static_cast<size_t>(buffer->width) * 4;
        const auto* source_pixels = rgba.data()
          + static_cast<size_t>(source.y) * rgba_stride
          + static_cast<size_t>(source.x) * 4;
        ok = rgba_convert_to_drm(
          source_pixels,
          rgba_stride,
          destination,
          options->stride,
          source.width,
          source.height,
          options->format
        );
      }
    }

    auto device = renderer->device();
    device.unmapMemory(memory);
    device.destroyBuffer(readback);
    device.freeMemory(memory);
    return ok;
  }

  uint32_t preferred_read_format(wlr_texture* wlr_texture) {
    (void)wlr_texture;
    return DRM_FORMAT_ARGB8888;
  }

  void destroy_texture(wlr_texture* wlr_texture) {
    Texture* texture = Texture::from(wlr_texture);
    delete texture;
  }

  const wlr_texture_impl texture_impl = {
    .update_from_buffer = update_from_buffer,
    .read_pixels = read_pixels,
    .preferred_read_format = preferred_read_format,
    .destroy = destroy_texture,
  };

} // namespace

Texture::Texture() {
  wl_list_init(&this->link);
}

Texture::~Texture() {
  if (this->owner && this->linked) {
    wl_list_remove(&this->link);
    this->linked = false;
  }

  RetiredEntry entry;
  // Retire only against the GPU work that actually touched this texture:
  // an unsampled DMA-BUF texture has last_used_serial == 0 and can release
  // its wlr_buffer lock immediately instead of waiting on unrelated frames.
  uint64_t retire_at = this->last_used_serial;
  if (this->is_shm)
    retire_at = std::max(retire_at, this->pending_upload_serial);
  entry.serial = retire_at;

  if (this->owner && this->owner->engine && this->is_shm) {
    (void)hierro::native::vulkan::unregister_external_image(
      this->owner->engine->resources(),
      this->shm_handle
    );
    entry.view = this->view;
    this->view = nullptr;
    entry.image = this->image;
    this->image = nullptr;
    entry.memory = this->memory;
    this->memory = nullptr;
    this->is_shm = false;
  }
  if (this->locked && this->buffer && this->buffer->buffer) {
    if (
      this->owner && this->owner->engine && this->owner->retire_timeline
      && this->last_used_serial > 0
    ) {
      // Defer the wlr_buffer unlock until in-flight GPU sampling of
      // this DMABUF texture has completed.
      entry.wlr_buf = this->buffer->buffer;
    } else {
      wlr_buffer_unlock(this->buffer->buffer);
    }
    this->locked = false;
  }

  if (
    this->owner
    && (entry.view || entry.image || entry.memory || entry.buffer
        || entry.buffer_memory || entry.wlr_buf
        || !entry.semaphores.empty())
  ) {
    this->owner->retire(std::move(entry));
  }
}

bool Texture::upload_shm_pixels(
  const uint8_t* data,
  size_t stride,
  std::span<const pixman_box32_t> rects
) {
  if (!this->owner || !this->owner->engine || !this->image || !data)
    return false;
  if (this->base.width == 0 || this->base.height == 0)
    return false;
  if (stride < static_cast<size_t>(this->base.width) * 4)
    return false;

  const auto width = static_cast<int32_t>(this->base.width);
  const auto height = static_cast<int32_t>(this->base.height);
  std::vector<pixman_box32_t> clamped;
  clamped.reserve(rects.size());
  vk::DeviceSize total_bytes = 0;
  for (const auto& rect : rects) {
    const int32_t x1 = std::clamp(rect.x1, 0, width);
    const int32_t y1 = std::clamp(rect.y1, 0, height);
    const int32_t x2 = std::clamp(rect.x2, 0, width);
    const int32_t y2 = std::clamp(rect.y2, 0, height);
    if (x2 <= x1 || y2 <= y1)
      continue;
    clamped.push_back({ x1, y1, x2, y2 });
    total_bytes += static_cast<vk::DeviceSize>(x2 - x1) * (y2 - y1) * 4;
  }
  if (clamped.empty())
    return true;

  // Copies the clamped damage rects into a host-visible staging buffer and
  // appends the matching buffer-image copy regions.
  const auto stage_rects =
    [&](uint8_t* staging, std::vector<vk::BufferImageCopy>& regions) {
      vk::DeviceSize offset = 0;
      for (const auto& rect : clamped) {
        const auto rect_w = static_cast<uint32_t>(rect.x2 - rect.x1);
        const auto rect_h = static_cast<uint32_t>(rect.y2 - rect.y1);
        const size_t row_bytes = static_cast<size_t>(rect_w) * 4;
        for (int32_t y = rect.y1; y < rect.y2; y++) {
          memcpy(
            staging + offset + static_cast<size_t>(y - rect.y1) * row_bytes,
            data + static_cast<size_t>(y) * stride
              + static_cast<size_t>(rect.x1) * 4,
            row_bytes
          );
        }
        vk::BufferImageCopy region;
        region.setBufferOffset(offset)
          .setBufferRowLength(0)
          .setBufferImageHeight(0)
          .setImageSubresource({ vk::ImageAspectFlagBits::eColor, 0, 0, 1 })
          .setImageOffset({ rect.x1, rect.y1, 0 })
          .setImageExtent({ rect_w, rect_h, 1 });
        regions.push_back(region);
        offset += static_cast<vk::DeviceSize>(rect_w) * rect_h * 4;
      }
    };

  const auto barrier_for = [](
                             vk::Image image,
                             vk::ImageLayout old_layout,
                             vk::ImageLayout new_layout,
                             vk::PipelineStageFlags2 src_stage,
                             vk::AccessFlags2 src_access,
                             vk::PipelineStageFlags2 dst_stage,
                             vk::AccessFlags2 dst_access
                           ) {
    vk::ImageMemoryBarrier2 barrier;
    barrier.setSrcStageMask(src_stage)
      .setSrcAccessMask(src_access)
      .setDstStageMask(dst_stage)
      .setDstAccessMask(dst_access)
      .setOldLayout(old_layout)
      .setNewLayout(new_layout)
      .setImage(image)
      .setSubresourceRange({ vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1 });
    return barrier;
  };

  if (this->owner->retire_timeline) {
    auto* slot = this->owner->acquire_upload_slot(total_bytes);
    if (!slot || !slot->mapped || !slot->cmd || !slot->staging)
      return false;
    // The memcpy is synchronous on purpose: the caller releases the
    // wlr_buffer data pointer as soon as this returns.
    std::vector<vk::BufferImageCopy> regions;
    regions.reserve(clamped.size());
    stage_rects(static_cast<uint8_t*>(slot->mapped), regions);

    const auto image = this->image;
    const auto start_layout = this->layout;
    if (
      slot->cmd.begin(
        vk::CommandBufferBeginInfo {}.setFlags(
          vk::CommandBufferUsageFlagBits::eOneTimeSubmit
        )
      )
      != vk::Result::eSuccess
    )
      return false;
    auto to_transfer = barrier_for(
      image,
      start_layout,
      vk::ImageLayout::eTransferDstOptimal,
      // Re-uploading into a sampled image is a write-after-read: it only
      // needs an execution dependency on the sampling stages, not a global
      // eAllCommands cache flush.
      start_layout == vk::ImageLayout::eShaderReadOnlyOptimal
        ? vk::PipelineStageFlagBits2::eVertexShader
          | vk::PipelineStageFlagBits2::eFragmentShader
        : (start_layout == vk::ImageLayout::eUndefined
             ? vk::PipelineStageFlagBits2::eTopOfPipe
             : vk::PipelineStageFlagBits2::eAllCommands),
      start_layout == vk::ImageLayout::eUndefined
          || start_layout == vk::ImageLayout::eShaderReadOnlyOptimal
        ? vk::AccessFlags2 {}
        : vk::AccessFlagBits2::eMemoryWrite,
      vk::PipelineStageFlagBits2::eTransfer,
      vk::AccessFlagBits2::eTransferWrite
    );
    slot->cmd.pipelineBarrier2(
      vk::DependencyInfo {}.setImageMemoryBarriers(to_transfer)
    );
    slot->cmd.copyBufferToImage(
      slot->staging,
      image,
      vk::ImageLayout::eTransferDstOptimal,
      regions
    );
    auto to_sampled = barrier_for(
      image,
      vk::ImageLayout::eTransferDstOptimal,
      vk::ImageLayout::eShaderReadOnlyOptimal,
      vk::PipelineStageFlagBits2::eTransfer,
      vk::AccessFlagBits2::eTransferWrite,
      vk::PipelineStageFlagBits2::eVertexShader
        | vk::PipelineStageFlagBits2::eFragmentShader,
      vk::AccessFlagBits2::eShaderRead
    );
    slot->cmd.pipelineBarrier2(
      vk::DependencyInfo {}.setImageMemoryBarriers(to_sampled)
    );
    if (slot->cmd.end() != vk::Result::eSuccess)
      return false;

    vk::CommandBufferSubmitInfo command_info;
    command_info.setCommandBuffer(slot->cmd);
    vk::SubmitInfo2 submit;
    submit.setCommandBufferInfoCount(1).setPCommandBufferInfos(&command_info);
    // No fence and no vkWaitForFences: completion is tracked by the retire
    // timeline, so the compositor main loop never blocks on an upload.
    if (this->owner->queue().submit2(submit, nullptr) != vk::Result::eSuccess)
      return false;

    // Signal on a separate submit (same queue) after the copy; mixing the
    // timeline signal into the upload submit crashes lavapipe. The serial is
    // allocated here, immediately before signalling, so it cannot collide
    // with a frame that is being recorded at the same time.
    const uint64_t serial = this->owner->next_retire_serial();
    if (this->owner->signal_retire_timeline(serial)) {
      slot->pending_serial = this->owner->retire_serial;
    } else {
      // Nothing will retire this slot through the timeline, so quarantine
      // it: the copy is in flight and its staging buffer must never be
      // handed out again. Blocking here would stall the main loop on a
      // broken device.
      ura::log::error("Failed to signal retire timeline for SHM upload");
      slot->poisoned = true;
      slot->pending_serial = 0;
    }
    // Recorded so CPU-side readbacks can wait for this upload before
    // reading the image (see read_pixels).
    this->pending_upload_serial = slot->pending_serial;
    this->layout = vk::ImageLayout::eShaderReadOnlyOptimal;
    return true;
  }

  // Fallback for renderers without a retire timeline (timeline semaphore
  // creation failed): use a throwaway staging buffer and block on the
  // immediate submit. Correctness over latency, since this is rare.
  vk::Buffer temp_staging = nullptr;
  vk::DeviceMemory temp_memory = nullptr;
  void* temp_mapped = nullptr;
  if (!this->owner->create_host_buffer(
        total_bytes,
        temp_staging,
        temp_memory,
        &temp_mapped,
        vk::BufferUsageFlagBits::eTransferSrc
      ))
    return false;

  std::vector<vk::BufferImageCopy> regions;
  regions.reserve(clamped.size());
  stage_rects(static_cast<uint8_t*>(temp_mapped), regions);
  if (regions.empty()) {
    auto device = this->owner->device();
    if (temp_mapped)
      device.unmapMemory(temp_memory);
    device.destroyBuffer(temp_staging);
    device.freeMemory(temp_memory);
    return false;
  }

  const auto staging_buffer = temp_staging;
  const auto old_layout = this->layout;
  const auto image = this->image;
  bool ok = this->owner->immediate([&](vk::CommandBuffer command) {
    vk::ImageMemoryBarrier2 to_transfer;
    to_transfer
      .setSrcStageMask(
        old_layout == vk::ImageLayout::eUndefined
          ? vk::PipelineStageFlagBits2::eTopOfPipe
          : vk::PipelineStageFlagBits2::eAllCommands
      )
      .setSrcAccessMask(
        old_layout == vk::ImageLayout::eUndefined
          ? vk::AccessFlags2 {}
          : vk::AccessFlagBits2::eMemoryWrite
      )
      .setDstStageMask(vk::PipelineStageFlagBits2::eTransfer)
      .setDstAccessMask(vk::AccessFlagBits2::eTransferWrite)
      .setOldLayout(old_layout)
      .setNewLayout(vk::ImageLayout::eTransferDstOptimal)
      .setImage(image)
      .setSubresourceRange({ vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1 });
    command.pipelineBarrier2(
      vk::DependencyInfo {}.setImageMemoryBarriers(to_transfer)
    );

    command.copyBufferToImage(
      staging_buffer,
      image,
      vk::ImageLayout::eTransferDstOptimal,
      regions
    );

    vk::ImageMemoryBarrier2 to_sampled;
    to_sampled.setSrcStageMask(vk::PipelineStageFlagBits2::eTransfer)
      .setSrcAccessMask(vk::AccessFlagBits2::eTransferWrite)
      .setDstStageMask(
        vk::PipelineStageFlagBits2::eVertexShader
        | vk::PipelineStageFlagBits2::eFragmentShader
      )
      .setDstAccessMask(vk::AccessFlagBits2::eShaderRead)
      .setOldLayout(vk::ImageLayout::eTransferDstOptimal)
      .setNewLayout(vk::ImageLayout::eShaderReadOnlyOptimal)
      .setImage(image)
      .setSubresourceRange({ vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1 });
    command.pipelineBarrier2(
      vk::DependencyInfo {}.setImageMemoryBarriers(to_sampled)
    );
  });

  if (ok)
    this->layout = vk::ImageLayout::eShaderReadOnlyOptimal;

  auto device = this->owner->device();
  if (temp_mapped)
    device.unmapMemory(temp_memory);
  device.destroyBuffer(temp_staging);
  device.freeMemory(temp_memory);
  return ok;
}

bool Texture::ensure_sampled_layout() {
  if (!this->owner || !this->owner->engine || !this->image)
    return false;
  if (this->layout == vk::ImageLayout::eShaderReadOnlyOptimal)
    return true;
  if (!this->owner->transition_image(
        this->image,
        this->layout,
        vk::ImageLayout::eShaderReadOnlyOptimal,
        vk::PipelineStageFlagBits2::eAllCommands,
        vk::AccessFlagBits2::eMemoryWrite,
        vk::PipelineStageFlagBits2::eVertexShader
          | vk::PipelineStageFlagBits2::eFragmentShader,
        vk::AccessFlagBits2::eShaderRead
      )) {
    return false;
  }
  this->layout = vk::ImageLayout::eShaderReadOnlyOptimal;
  return true;
}

bool Texture::ensure_shm_image(
  uint32_t format,
  size_t stride,
  const void* data,
  bool update
) {
  if (!this->owner || !this->owner->engine || !data)
    return false;
  const auto* info = DrmFormat::from_drm(format);
  if (!info)
    return false;

  const pixman_box32_t full {
    0,
    0,
    static_cast<int32_t>(this->base.width),
    static_cast<int32_t>(this->base.height),
  };
  const std::array<pixman_box32_t, 1> full_rect { { full } };
  const auto* pixels = static_cast<const uint8_t*>(data);

  auto& engine = *this->owner->engine;
  if (!this->is_shm) {
    if (!this->owner->create_local_image(
          info->vk_format,
          this->base.width,
          this->base.height,
          vk::ImageUsageFlagBits::eSampled
            | vk::ImageUsageFlagBits::eTransferDst
            | vk::ImageUsageFlagBits::eTransferSrc,
          this->image,
          this->memory,
          this->view
        )) {
      return false;
    }
    this->is_shm = true;
    this->drm_format = format;
    this->layout = vk::ImageLayout::eUndefined;
    if (!this->upload_shm_pixels(pixels, stride, full_rect)) {
      auto device = this->owner->device();
      device.destroyImageView(this->view);
      device.freeMemory(this->memory);
      device.destroyImage(this->image);
      this->view = nullptr;
      this->memory = nullptr;
      this->image = nullptr;
      this->is_shm = false;
      return false;
    }

    auto name =
      "ura-hierro-shm-" + std::to_string(this->owner->next_texture_name++);
    hierro::native::vulkan::ExternalImageViewDesc desc;
    desc.image = this->image;
    desc.image_view = this->view;
    desc.format = info->vk_format;
    desc.extent = {
      this->base.width,
      this->base.height,
    };
    desc.sampler = hierro::Sampler::eLinearClamp;
    auto handle = hierro::native::vulkan::import_external_image(
      engine,
      engine.resources(),
      name,
      desc
    );
    if (!handle) {
      ura::log::error(
        "Failed to register SHM texture: {}",
        handle.error().message
      );
      return false;
    }
    auto* texture = engine.resources().get(*handle);
    if (!texture) {
      (void)engine.resources().destroy(*handle);
      return false;
    }
    auto bindless = texture->handles();
    if (!bindless) {
      ura::log::error(
        "Failed to allocate SHM bindless handles: {}",
        bindless.error().message
      );
      (void)engine.resources().destroy(*handle);
      return false;
    }
    this->shm_handle = *handle;
    this->shm_bindless = *bindless;
    return true;
  }

  if (!update)
    return true;
  return this->upload_shm_pixels(pixels, stride, full_rect);
}

Texture* Texture::from_buffer(Renderer& renderer, wlr_buffer* buffer) {
  if (!buffer)
    return nullptr;

  wlr_dmabuf_attributes attributes {};
  const bool dmabuf =
    renderer.dmabuf_supported && wlr_buffer_get_dmabuf(buffer, &attributes);
  Buffer* imported = nullptr;
  uint32_t format = DRM_FORMAT_INVALID;
  size_t stride = 0;
  void* data = nullptr;
  bool data_access = false;

  if (dmabuf) {
    imported = renderer.get_or_create_buffer(buffer);
    if (!imported || !imported->ensure_sampled())
      return nullptr;
    format = imported->drm_format;
  } else {
    if (!wlr_buffer_begin_data_ptr_access(
          buffer,
          WLR_BUFFER_DATA_PTR_ACCESS_READ,
          &data,
          &format,
          &stride
        )) {
      ura::log::error("Failed to access SHM buffer pixels");
      return nullptr;
    }
    data_access = true;
  }

  const auto* info = DrmFormat::from_drm(format);
  if (!info) {
    if (data_access)
      wlr_buffer_end_data_ptr_access(buffer);
    return nullptr;
  }

  auto* texture = new (std::nothrow) Texture();
  if (!texture) {
    if (data_access)
      wlr_buffer_end_data_ptr_access(buffer);
    return nullptr;
  }

  texture->owner = &renderer;
  texture->buffer = imported;
  texture->drm_format = format;
  texture->has_alpha = info->has_alpha();
  texture->mutable_texture = !dmabuf;
  wlr_texture_init(
    &texture->base,
    &renderer.base,
    &texture_impl,
    static_cast<uint32_t>(buffer->width),
    static_cast<uint32_t>(buffer->height)
  );

  if (dmabuf) {
    wlr_buffer_lock(buffer);
    texture->locked = true;
  } else if (!texture->ensure_shm_image(format, stride, data, false)) {
    delete texture;
    wlr_buffer_end_data_ptr_access(buffer);
    return nullptr;
  }

  wl_list_insert(&renderer.textures, &texture->link);
  texture->linked = true;
  if (data_access)
    wlr_buffer_end_data_ptr_access(buffer);
  return texture;
}

} // namespace ura::render::hierro_backend
