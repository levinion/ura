#include "render/bridge/internal.hpp"
#include "core/log.hpp"
#include <cstring>
#include <new>

namespace ura::render::hierro_backend {

namespace {

  bool update_from_buffer(
    wlr_texture* wlr_texture,
    wlr_buffer* buffer,
    const pixman_region32_t* damage
  ) {
    // hierro's public texture update replaces the whole mip, so the CPU
    // conversion refreshes all rows. Damage is kept for API correctness and
    // future partial-upload optimizations; rendering never depends on it.
    (void)damage;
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
      ok = texture->ensure_shm_image(format, stride, data, true);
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
      const size_t rgba_stride = static_cast<size_t>(texture->base.width) * 4;
      const auto* source_pixels = texture->shm_rgba.data()
        + static_cast<size_t>(source.y) * rgba_stride
        + static_cast<size_t>(source.x) * 4;
      return rgba_convert_to_drm(
        source_pixels,
        rgba_stride,
        destination,
        options->stride,
        source.width,
        source.height,
        options->format
      );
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
  if (this->owner && this->owner->engine && this->is_shm) {
    auto device = this->owner->device();
    (void)device.waitIdle();
    (void)hierro::native::vulkan::unregister_external_image(
      this->owner->engine->resources(),
      this->shm_handle
    );
    if (this->view) {
      device.destroyImageView(this->view);
      this->view = nullptr;
    }
    if (this->image) {
      device.destroyImage(this->image);
      this->image = nullptr;
    }
    if (this->memory) {
      device.freeMemory(this->memory);
      this->memory = nullptr;
    }
    this->is_shm = false;
  }
  if (this->locked && this->buffer && this->buffer->buffer) {
    wlr_buffer_unlock(this->buffer->buffer);
    this->locked = false;
  }
}

bool Texture::upload_shm_pixels() {
  if (!this->owner || !this->owner->engine || !this->image)
    return false;
  if (this->base.width == 0 || this->base.height == 0)
    return false;

  const auto size = static_cast<vk::DeviceSize>(this->base.width)
    * static_cast<vk::DeviceSize>(this->base.height) * 4;
  if (this->shm_rgba.size() < static_cast<size_t>(size))
    return false;

  vk::Buffer staging = nullptr;
  vk::DeviceMemory staging_memory = nullptr;
  void* mapped = nullptr;
  if (!this->owner->create_host_buffer(
        size,
        staging,
        staging_memory,
        &mapped,
        vk::BufferUsageFlagBits::eTransferSrc
      )) {
    return false;
  }
  memcpy(mapped, this->shm_rgba.data(), static_cast<size_t>(size));

  auto old_layout = this->layout;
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
      .setImage(this->image)
      .setSubresourceRange({ vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1 });
    command.pipelineBarrier2(
      vk::DependencyInfo {}.setImageMemoryBarriers(to_transfer)
    );

    vk::BufferImageCopy region;
    region.setBufferOffset(0)
      .setBufferRowLength(0)
      .setBufferImageHeight(0)
      .setImageSubresource({ vk::ImageAspectFlagBits::eColor, 0, 0, 1 })
      .setImageOffset({ 0, 0, 0 })
      .setImageExtent({ this->base.width, this->base.height, 1 });
    command.copyBufferToImage(
      staging,
      this->image,
      vk::ImageLayout::eTransferDstOptimal,
      region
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
      .setImage(this->image)
      .setSubresourceRange({ vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1 });
    command.pipelineBarrier2(
      vk::DependencyInfo {}.setImageMemoryBarriers(to_sampled)
    );
  });

  auto device = this->owner->device();
  device.unmapMemory(staging_memory);
  device.destroyBuffer(staging);
  device.freeMemory(staging_memory);
  if (ok)
    this->layout = vk::ImageLayout::eShaderReadOnlyOptimal;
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
  if (!DrmFormat::from_drm(format))
    return false;
  if (!drm_convert_to_rgba(
        static_cast<const uint8_t*>(data),
        stride,
        static_cast<int>(this->base.width),
        static_cast<int>(this->base.height),
        format,
        this->shm_rgba
      )) {
    return false;
  }

  auto& engine = *this->owner->engine;
  if (!this->is_shm) {
    if (!this->owner->create_local_image(
          vk::Format::eR8G8B8A8Unorm,
          this->base.width,
          this->base.height,
          vk::ImageUsageFlagBits::eSampled
            | vk::ImageUsageFlagBits::eTransferDst,
          this->image,
          this->memory,
          this->view
        )) {
      return false;
    }
    this->is_shm = true;
    this->drm_format = format;
    this->layout = vk::ImageLayout::eUndefined;
    if (!this->upload_shm_pixels()) {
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
    desc.format = vk::Format::eR8G8B8A8Unorm;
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
  return this->upload_shm_pixels();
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
