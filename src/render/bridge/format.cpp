#include "render/bridge/internal.hpp"
#include <algorithm>
#include <cstring>

namespace ura::render::hierro_backend {

// DRM fourcc names are big-endian channel order while the memory order on
// little-endian machines is reversed. Each entry maps straight to the Vulkan
// format whose byte layout matches that memory order.
static const DrmFormat formats[] = {
  { DRM_FORMAT_ARGB8888,
    vk::Format::eB8G8R8A8Unorm,
    hierro::Format::eB8G8R8A8Unorm,
    true },
  { DRM_FORMAT_XRGB8888,
    vk::Format::eB8G8R8A8Unorm,
    hierro::Format::eB8G8R8A8Unorm,
    false },
  { DRM_FORMAT_ABGR8888,
    vk::Format::eR8G8B8A8Unorm,
    hierro::Format::eR8G8B8A8Unorm,
    true },
  { DRM_FORMAT_XBGR8888,
    vk::Format::eR8G8B8A8Unorm,
    hierro::Format::eR8G8B8A8Unorm,
    false },
  { DRM_FORMAT_ARGB2101010,
    vk::Format::eA2R10G10B10UnormPack32,
    hierro::Format::eA2R10G10B10UnormPack32,
    true },
  { DRM_FORMAT_XRGB2101010,
    vk::Format::eA2R10G10B10UnormPack32,
    hierro::Format::eA2R10G10B10UnormPack32,
    false },
  { DRM_FORMAT_ABGR2101010,
    vk::Format::eA2B10G10R10UnormPack32,
    hierro::Format::eA2B10G10R10UnormPack32,
    true },
  { DRM_FORMAT_XBGR2101010,
    vk::Format::eA2B10G10R10UnormPack32,
    hierro::Format::eA2B10G10R10UnormPack32,
    false },
};

const DrmFormat* DrmFormat::from_drm(uint32_t format) {
  for (const auto& entry : formats) {
    if (entry.drm_format == format)
      return &entry;
  }
  return nullptr;
}

const DrmFormat* DrmFormat::from_vk(vk::Format format) {
  for (const auto& entry : formats) {
    if (entry.vk_format == format)
      return &entry;
  }
  return nullptr;
}

std::span<const DrmFormat> DrmFormat::all() {
  return formats;
}

static inline uint8_t expand_10_to_8(uint32_t value) {
  return static_cast<uint8_t>(std::min<uint32_t>(value >> 2u, 255u));
}

template <typename ConvertPixel>
static void convert_rows(
  const uint8_t* source,
  size_t source_stride,
  uint8_t* destination,
  size_t destination_stride,
  int width,
  int height,
  ConvertPixel&& convert
) {
  for (int y = 0; y < height; y++) {
    const auto* row = source + static_cast<size_t>(y) * source_stride;
    auto* out = destination + static_cast<size_t>(y) * destination_stride;
    for (int x = 0; x < width; x++) {
      convert(row + static_cast<size_t>(x) * 4, out + static_cast<size_t>(x) * 4);
    }
  }
}

bool drm_convert_to_rgba(
  const uint8_t* source,
  size_t stride,
  int width,
  int height,
  uint32_t format,
  std::vector<uint8_t>& rgba
) {
  if (!source || width <= 0 || height <= 0)
    return false;
  if (!DrmFormat::from_drm(format))
    return false;
  const size_t dst_stride = static_cast<size_t>(width) * 4;
  rgba.resize(dst_stride * static_cast<size_t>(height));

  switch (format) {
    case DRM_FORMAT_ARGB8888:
      convert_rows(
        source, stride, rgba.data(), dst_stride, width, height,
        [](const uint8_t* p, uint8_t* d) {
          d[0] = p[2]; d[1] = p[1]; d[2] = p[0]; d[3] = p[3];
        }
      );
      return true;
    case DRM_FORMAT_XRGB8888:
      convert_rows(
        source, stride, rgba.data(), dst_stride, width, height,
        [](const uint8_t* p, uint8_t* d) {
          d[0] = p[2]; d[1] = p[1]; d[2] = p[0]; d[3] = 255;
        }
      );
      return true;
    case DRM_FORMAT_ABGR8888:
      for (int y = 0; y < height; y++) {
        memcpy(
          rgba.data() + static_cast<size_t>(y) * dst_stride,
          source + static_cast<size_t>(y) * stride,
          dst_stride
        );
      }
      return true;
    case DRM_FORMAT_XBGR8888:
      convert_rows(
        source, stride, rgba.data(), dst_stride, width, height,
        [](const uint8_t* p, uint8_t* d) {
          d[0] = p[0]; d[1] = p[1]; d[2] = p[2]; d[3] = 255;
        }
      );
      return true;
    case DRM_FORMAT_ARGB2101010:
      convert_rows(
        source, stride, rgba.data(), dst_stride, width, height,
        [](const uint8_t* p, uint8_t* d) {
          uint32_t v = 0;
          memcpy(&v, p, sizeof(v));
          d[0] = expand_10_to_8((v >> 20u) & 0x3ffu);
          d[1] = expand_10_to_8((v >> 10u) & 0x3ffu);
          d[2] = expand_10_to_8(v & 0x3ffu);
          d[3] = static_cast<uint8_t>(((v >> 30u) & 0x3u) * 85u);
        }
      );
      return true;
    case DRM_FORMAT_XRGB2101010:
      convert_rows(
        source, stride, rgba.data(), dst_stride, width, height,
        [](const uint8_t* p, uint8_t* d) {
          uint32_t v = 0;
          memcpy(&v, p, sizeof(v));
          d[0] = expand_10_to_8((v >> 20u) & 0x3ffu);
          d[1] = expand_10_to_8((v >> 10u) & 0x3ffu);
          d[2] = expand_10_to_8(v & 0x3ffu);
          d[3] = 255;
        }
      );
      return true;
    case DRM_FORMAT_ABGR2101010:
      convert_rows(
        source, stride, rgba.data(), dst_stride, width, height,
        [](const uint8_t* p, uint8_t* d) {
          uint32_t v = 0;
          memcpy(&v, p, sizeof(v));
          d[0] = expand_10_to_8(v & 0x3ffu);
          d[1] = expand_10_to_8((v >> 10u) & 0x3ffu);
          d[2] = expand_10_to_8((v >> 20u) & 0x3ffu);
          d[3] = static_cast<uint8_t>(((v >> 30u) & 0x3u) * 85u);
        }
      );
      return true;
    case DRM_FORMAT_XBGR2101010:
      convert_rows(
        source, stride, rgba.data(), dst_stride, width, height,
        [](const uint8_t* p, uint8_t* d) {
          uint32_t v = 0;
          memcpy(&v, p, sizeof(v));
          d[0] = expand_10_to_8(v & 0x3ffu);
          d[1] = expand_10_to_8((v >> 10u) & 0x3ffu);
          d[2] = expand_10_to_8((v >> 20u) & 0x3ffu);
          d[3] = 255;
        }
      );
      return true;
    default:
      return false;
  }
}

bool rgba_convert_to_drm(
  const uint8_t* rgba,
  size_t rgba_stride,
  uint8_t* destination,
  size_t destination_stride,
  int width,
  int height,
  uint32_t format
) {
  if (!rgba || !destination || width <= 0 || height <= 0)
    return false;
  if (!DrmFormat::from_drm(format))
    return false;

  switch (format) {
    case DRM_FORMAT_ARGB8888:
      convert_rows(
        rgba, rgba_stride, destination, destination_stride, width, height,
        [](const uint8_t* p, uint8_t* d) {
          d[0] = p[2]; d[1] = p[1]; d[2] = p[0]; d[3] = p[3];
        }
      );
      return true;
    case DRM_FORMAT_XRGB8888:
      convert_rows(
        rgba, rgba_stride, destination, destination_stride, width, height,
        [](const uint8_t* p, uint8_t* d) {
          d[0] = p[2]; d[1] = p[1]; d[2] = p[0]; d[3] = 255;
        }
      );
      return true;
    case DRM_FORMAT_ABGR8888: {
      const size_t row_bytes = static_cast<size_t>(width) * 4;
      for (int y = 0; y < height; y++) {
        memcpy(
          destination + static_cast<size_t>(y) * destination_stride,
          rgba + static_cast<size_t>(y) * rgba_stride,
          row_bytes
        );
      }
      return true;
    }
    case DRM_FORMAT_XBGR8888:
      convert_rows(
        rgba, rgba_stride, destination, destination_stride, width, height,
        [](const uint8_t* p, uint8_t* d) {
          d[0] = p[0]; d[1] = p[1]; d[2] = p[2]; d[3] = 255;
        }
      );
      return true;
    case DRM_FORMAT_ARGB2101010:
      convert_rows(
        rgba, rgba_stride, destination, destination_stride, width, height,
        [](const uint8_t* p, uint8_t* d) {
          uint32_t v = (static_cast<uint32_t>(p[2]) >> 2u)
            | ((static_cast<uint32_t>(p[1]) >> 2u) << 10u)
            | ((static_cast<uint32_t>(p[0]) >> 2u) << 20u)
            | ((static_cast<uint32_t>(p[3]) >> 6u) << 30u);
          memcpy(d, &v, sizeof(v));
        }
      );
      return true;
    case DRM_FORMAT_XRGB2101010:
      convert_rows(
        rgba, rgba_stride, destination, destination_stride, width, height,
        [](const uint8_t* p, uint8_t* d) {
          uint32_t v = (static_cast<uint32_t>(p[2]) >> 2u)
            | ((static_cast<uint32_t>(p[1]) >> 2u) << 10u)
            | ((static_cast<uint32_t>(p[0]) >> 2u) << 20u)
            | (0x3u << 30u);
          memcpy(d, &v, sizeof(v));
        }
      );
      return true;
    case DRM_FORMAT_ABGR2101010:
      convert_rows(
        rgba, rgba_stride, destination, destination_stride, width, height,
        [](const uint8_t* p, uint8_t* d) {
          uint32_t v = (static_cast<uint32_t>(p[0]) >> 2u)
            | ((static_cast<uint32_t>(p[1]) >> 2u) << 10u)
            | ((static_cast<uint32_t>(p[2]) >> 2u) << 20u)
            | ((static_cast<uint32_t>(p[3]) >> 6u) << 30u);
          memcpy(d, &v, sizeof(v));
        }
      );
      return true;
    case DRM_FORMAT_XBGR2101010:
      convert_rows(
        rgba, rgba_stride, destination, destination_stride, width, height,
        [](const uint8_t* p, uint8_t* d) {
          uint32_t v = (static_cast<uint32_t>(p[0]) >> 2u)
            | ((static_cast<uint32_t>(p[1]) >> 2u) << 10u)
            | ((static_cast<uint32_t>(p[2]) >> 2u) << 20u)
            | (0x3u << 30u);
          memcpy(d, &v, sizeof(v));
        }
      );
      return true;
    default:
      return false;
  }
}

} // namespace ura::render::hierro_backend
