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
    if (!texture->is_shm)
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

  bool read_image_pixels(
    Renderer* renderer,
    vk::Image image,
    vk::ImageLayout& layout,
    uint32_t src_format,
    const wlr_box& source,
    uint8_t* destination,
    const wlr_texture_read_pixels_options* options,
    bool foreign_owned
  ) {
    vk::Buffer readback = nullptr;
    vk::DeviceMemory memory = nullptr;
    void* mapped = nullptr;
    const auto size = static_cast<vk::DeviceSize>(source.width)
      * static_cast<vk::DeviceSize>(source.height) * 4;
    if (!renderer->create_host_buffer(size, readback, memory, &mapped))
      return false;

    const auto final_layout = foreign_owned
      ? vk::ImageLayout::eGeneral
      : vk::ImageLayout::eShaderReadOnlyOptimal;
    // Imported DMA-BUFs hold external contents that are valid in eGeneral;
    // matching wlroots, never transition a fresh external image from
    // eUndefined (which may discard its contents or compression metadata).
    const auto source_layout = layout == vk::ImageLayout::eUndefined
      ? vk::ImageLayout::eGeneral
      : layout;
    bool ok = renderer->copy_image_to_host(
      image,
      source_layout,
      final_layout,
      readback,
      source.x,
      source.y,
      static_cast<uint32_t>(source.width),
      static_cast<uint32_t>(source.height),
      foreign_owned
    );
    if (ok) {
      layout = final_layout;
      const size_t src_stride = static_cast<size_t>(source.width) * 4;
      if (options->format == src_format) {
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
          src_format,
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
      Renderer* renderer = texture->owner;
      if (!renderer->engine || !texture->shm_handle.valid())
        return false;
      const hierro::Rect2D region {
        source.x,
        source.y,
        static_cast<uint32_t>(source.width),
        static_cast<uint32_t>(source.height),
      };
      if (options->format == texture->drm_format) {
        const size_t row_bytes = static_cast<size_t>(source.width) * 4;
        const size_t required = static_cast<size_t>(source.height - 1)
          * options->stride + row_bytes;
        auto status = renderer->engine->readback_texture(
          texture->shm_handle,
          region,
          std::span<uint8_t>(destination, required),
          options->stride
        );
        if (!status) {
          ura::log::error(
            "Failed to read SHM texture pixels: {}",
            status.error().message
          );
          return false;
        }
        return true;
      }
      const size_t tight_stride = static_cast<size_t>(source.width) * 4;
      std::vector<uint8_t> tight(
        tight_stride * static_cast<size_t>(source.height)
      );
      auto status = renderer->engine->readback_texture(
        texture->shm_handle,
        region,
        std::span<uint8_t>(tight.data(), tight.size()),
        0
      );
      if (!status) {
        ura::log::error(
          "Failed to read SHM texture pixels: {}",
          status.error().message
        );
        return false;
      }
      std::vector<uint8_t> rgba;
      if (!drm_convert_to_rgba(
            tight.data(),
            tight_stride,
            source.width,
            source.height,
            texture->drm_format,
            rgba
          ))
        return false;
      return rgba_convert_to_drm(
        rgba.data(),
        tight_stride,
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
    const bool foreign_owned =
      renderer->foreign_queue_supported && buffer->imported_dmabuf;
    const bool ok = read_image_pixels(
      renderer,
      buffer->image,
      buffer->layout,
      buffer->drm_format,
      source,
      destination,
      options,
      foreign_owned
    );
    if (ok && renderer->engine && buffer->sampled_handle.valid()) {
      auto status = hierro::native::vulkan::set_external_image_layout(
        renderer->engine->resources(),
        buffer->sampled_handle,
        buffer->layout
      );
      if (!status) {
        ura::log::error(
          "Failed to sync DMA-BUF readback layout: {}",
          status.error().message
        );
      }
    }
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

  if (!this->owner) {
    if (this->locked && this->buffer && this->buffer->buffer) {
      wlr_buffer_unlock(this->buffer->buffer);
      this->locked = false;
    }
    return;
  }

  // Defer only against the GPU work that actually touched this texture: an
  // unsampled DMA-BUF texture has last_used_serial == 0 and can release its
  // wlr_buffer lock immediately instead of waiting on unrelated frames.
  const uint64_t serial = this->last_used_serial;
  if (this->is_shm && this->owner->engine && this->shm_handle.valid()) {
    auto* engine = this->owner->engine.get();
    const auto handle = this->shm_handle;
    this->shm_handle = {};
    this->shm_bindless = {};
    this->is_shm = false;
    this->owner->defer_release(serial, [engine, handle]() {
      (void)engine->resources().destroy(handle);
    });
  } else if (this->is_shm) {
    this->shm_handle = {};
    this->shm_bindless = {};
    this->is_shm = false;
  }

  if (this->locked && this->buffer && this->buffer->buffer) {
    wlr_buffer* locked_buffer = this->buffer->buffer;
    this->locked = false;
    // Defer the wlr_buffer unlock until in-flight GPU sampling of this
    // DMA-BUF texture has completed.
    this->owner->defer_release(
      serial,
      [locked_buffer]() { wlr_buffer_unlock(locked_buffer); }
    );
  }
}

bool Texture::upload_shm_pixels(
  const uint8_t* data,
  size_t stride,
  std::span<const pixman_box32_t> rects
) {
  if (
    !this->owner || !this->owner->engine || !this->is_shm
    || !this->shm_handle.valid() || !data
  )
    return false;
  if (this->base.width == 0 || this->base.height == 0)
    return false;
  if (stride < static_cast<size_t>(this->base.width) * 4)
    return false;
  if (stride > static_cast<size_t>(UINT32_MAX))
    return false;

  const auto width = static_cast<int32_t>(this->base.width);
  const auto height = static_cast<int32_t>(this->base.height);
  auto& regions = this->owner->upload_regions;
  regions.clear();
  regions.reserve(rects.size());
  for (const auto& rect : rects) {
    const int32_t x1 = std::clamp(rect.x1, 0, width);
    const int32_t y1 = std::clamp(rect.y1, 0, height);
    const int32_t x2 = std::clamp(rect.x2, 0, width);
    const int32_t y2 = std::clamp(rect.y2, 0, height);
    if (x2 <= x1 || y2 <= y1)
      continue;
    const auto region_w = static_cast<uint32_t>(x2 - x1);
    const auto region_h = static_cast<uint32_t>(y2 - y1);
    const size_t row_bytes = static_cast<size_t>(region_w) * 4;
    const size_t span_bytes =
      static_cast<size_t>(region_h - 1) * stride + row_bytes;
    regions.push_back(
      hierro::TextureRegionUpload {
        .x = static_cast<uint32_t>(x1),
        .y = static_cast<uint32_t>(y1),
        .width = region_w,
        .height = region_h,
        .row_stride = static_cast<uint32_t>(stride),
        .pixels = std::span<const uint8_t>(
          data + static_cast<size_t>(y1) * stride
            + static_cast<size_t>(x1) * 4,
          span_bytes
        ),
      }
    );
  }
  if (regions.empty())
    return true;

  auto status = this->owner->engine->resources().update_texture_regions(
    this->shm_handle,
    regions
  );
  if (!status) {
    ura::log::error(
      "Failed to upload SHM texture regions: {}",
      status.error().message
    );
    return false;
  }
  return true;
}

bool Texture::ensure_shm_image(
  uint32_t format,
  size_t stride,
  const void* data
) {
  if (!this->owner || !this->owner->engine || !data)
    return false;
  if (this->is_shm)
    return true;
  const auto* info = DrmFormat::from_drm(format);
  if (!info || info->hierro_format == hierro::Format::eUndefined)
    return false;
  if (this->base.width == 0 || this->base.height == 0)
    return false;

  const uint32_t width = this->base.width;
  const uint32_t height = this->base.height;
  const size_t row_bytes = static_cast<size_t>(width) * 4;
  if (stride < row_bytes)
    return false;

  std::vector<uint8_t> packed;
  const void* pixels = data;
  if (stride != row_bytes) {
    packed.resize(row_bytes * static_cast<size_t>(height));
    const auto* source = static_cast<const uint8_t*>(data);
    for (uint32_t y = 0; y < height; y++) {
      memcpy(
        packed.data() + static_cast<size_t>(y) * row_bytes,
        source + static_cast<size_t>(y) * stride,
        row_bytes
      );
    }
    pixels = packed.data();
  }

  const auto name = std::string("ura-hierro-shm-")
    + std::to_string(this->owner->next_texture_name++);
  hierro::TextureDesc desc {
    width,
    height,
    info->hierro_format,
    pixels,
    hierro::TextureFilter::eLinear,
  };
  auto& engine = *this->owner->engine;
  auto handle = engine.resources().create_texture(name, desc, false);
  if (!handle) {
    ura::log::error(
      "Failed to create SHM texture: {}",
      handle.error().message
    );
    return false;
  }
  this->shm_handle = *handle;
  this->is_shm = true;
  this->drm_format = format;

  auto* texture = engine.resources().get(this->shm_handle);
  if (!texture) {
    (void)engine.resources().destroy(this->shm_handle);
    this->shm_handle = {};
    this->is_shm = false;
    return false;
  }
  auto handles = texture->handles();
  if (!handles) {
    ura::log::error(
      "Failed to allocate SHM texture bindless handles: {}",
      handles.error().message
    );
    (void)engine.resources().destroy(this->shm_handle);
    this->shm_handle = {};
    this->is_shm = false;
    return false;
  }
  this->shm_bindless = *handles;
  return true;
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
    imported = renderer.get_or_create_buffer(buffer, &attributes);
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
  } else if (!texture->ensure_shm_image(format, stride, data)) {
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
