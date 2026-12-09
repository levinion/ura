#include "render/internal/renderer.hpp"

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
    true,
    4 },
  { DRM_FORMAT_XRGB8888,
    vk::Format::eB8G8R8A8Unorm,
    hierro::Format::eB8G8R8A8Unorm,
    false,
    4 },
  { DRM_FORMAT_ABGR8888,
    vk::Format::eR8G8B8A8Unorm,
    hierro::Format::eR8G8B8A8Unorm,
    true,
    4 },
  { DRM_FORMAT_XBGR8888,
    vk::Format::eR8G8B8A8Unorm,
    hierro::Format::eR8G8B8A8Unorm,
    false,
    4 },
  { DRM_FORMAT_ARGB2101010,
    vk::Format::eA2R10G10B10UnormPack32,
    hierro::Format::eA2R10G10B10UnormPack32,
    true,
    4 },
  { DRM_FORMAT_XRGB2101010,
    vk::Format::eA2R10G10B10UnormPack32,
    hierro::Format::eA2R10G10B10UnormPack32,
    false,
    4 },
  { DRM_FORMAT_ABGR2101010,
    vk::Format::eA2B10G10R10UnormPack32,
    hierro::Format::eA2B10G10R10UnormPack32,
    true,
    4 },
  { DRM_FORMAT_XBGR2101010,
    vk::Format::eA2B10G10R10UnormPack32,
    hierro::Format::eA2B10G10R10UnormPack32,
    false,
    4 },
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
  const DrmFormat* info = DrmFormat::from_drm(format);
  if (!info)
    return false;
  rgba.resize(static_cast<size_t>(width) * static_cast<size_t>(height) * 4);

  for (int y = 0; y < height; y++) {
    const auto* row = source + static_cast<size_t>(y) * stride;
    auto* out = rgba.data() + static_cast<size_t>(y) * width * 4;
    for (int x = 0; x < width; x++) {
      const auto* pixel = row + static_cast<size_t>(x) * 4;
      auto* dst = out + static_cast<size_t>(x) * 4;
      switch (format) {
        case DRM_FORMAT_ARGB8888:
        case DRM_FORMAT_XRGB8888:
          dst[0] = pixel[2];
          dst[1] = pixel[1];
          dst[2] = pixel[0];
          dst[3] = format == DRM_FORMAT_ARGB8888 ? pixel[3] : 255;
          break;
        case DRM_FORMAT_ABGR8888:
        case DRM_FORMAT_XBGR8888:
          dst[0] = pixel[0];
          dst[1] = pixel[1];
          dst[2] = pixel[2];
          dst[3] = format == DRM_FORMAT_ABGR8888 ? pixel[3] : 255;
          break;
        case DRM_FORMAT_ARGB2101010:
        case DRM_FORMAT_XRGB2101010: {
          uint32_t value = 0;
          memcpy(&value, pixel, sizeof(value));
          dst[0] = expand_10_to_8((value >> 20u) & 0x3ffu);
          dst[1] = expand_10_to_8((value >> 10u) & 0x3ffu);
          dst[2] = expand_10_to_8(value & 0x3ffu);
          dst[3] = format == DRM_FORMAT_ARGB2101010
            ? static_cast<uint8_t>(((value >> 30u) & 0x3u) * 85u)
            : 255;
          break;
        }
        case DRM_FORMAT_ABGR2101010:
        case DRM_FORMAT_XBGR2101010: {
          uint32_t value = 0;
          memcpy(&value, pixel, sizeof(value));
          dst[0] = expand_10_to_8(value & 0x3ffu);
          dst[1] = expand_10_to_8((value >> 10u) & 0x3ffu);
          dst[2] = expand_10_to_8((value >> 20u) & 0x3ffu);
          dst[3] = format == DRM_FORMAT_ABGR2101010
            ? static_cast<uint8_t>(((value >> 30u) & 0x3u) * 85u)
            : 255;
          break;
        }
        default:
          return false;
      }
    }
  }
  return true;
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

  for (int y = 0; y < height; y++) {
    const auto* row = rgba + static_cast<size_t>(y) * rgba_stride;
    auto* out = destination + static_cast<size_t>(y) * destination_stride;
    for (int x = 0; x < width; x++) {
      const auto* pixel = row + static_cast<size_t>(x) * 4;
      auto* dst = out + static_cast<size_t>(x) * 4;
      switch (format) {
        case DRM_FORMAT_ARGB8888:
        case DRM_FORMAT_XRGB8888:
          dst[0] = pixel[2];
          dst[1] = pixel[1];
          dst[2] = pixel[0];
          dst[3] = format == DRM_FORMAT_ARGB8888 ? pixel[3] : 255;
          break;
        case DRM_FORMAT_ABGR8888:
        case DRM_FORMAT_XBGR8888:
          dst[0] = pixel[0];
          dst[1] = pixel[1];
          dst[2] = pixel[2];
          dst[3] = format == DRM_FORMAT_ABGR8888 ? pixel[3] : 255;
          break;
        case DRM_FORMAT_ARGB2101010:
        case DRM_FORMAT_XRGB2101010: {
          uint32_t value = (static_cast<uint32_t>(pixel[2]) >> 2u)
            | ((static_cast<uint32_t>(pixel[1]) >> 2u) << 10u)
            | ((static_cast<uint32_t>(pixel[0]) >> 2u) << 20u);
          if (format == DRM_FORMAT_ARGB2101010) {
            value |= (static_cast<uint32_t>(pixel[3]) >> 6u) << 30u;
          } else {
            value |= 0x3u << 30u;
          }
          memcpy(dst, &value, sizeof(value));
          break;
        }
        case DRM_FORMAT_ABGR2101010:
        case DRM_FORMAT_XBGR2101010: {
          uint32_t value = (static_cast<uint32_t>(pixel[0]) >> 2u)
            | ((static_cast<uint32_t>(pixel[1]) >> 2u) << 10u)
            | ((static_cast<uint32_t>(pixel[2]) >> 2u) << 20u);
          if (format == DRM_FORMAT_ABGR2101010) {
            value |= (static_cast<uint32_t>(pixel[3]) >> 6u) << 30u;
          } else {
            value |= 0x3u << 30u;
          }
          memcpy(dst, &value, sizeof(value));
          break;
        }
        default:
          return false;
      }
    }
  }
  return true;
}

} // namespace ura::render::hierro_backend
