#include "src/render/raylib/internal/renderer.hpp"
#include "ura/core/log.hpp"

#include <cstdlib>
#include <cstring>

namespace ura::render::raylib {

bool create_shm_target(RenderPass* pass, const GlFormat* format) {
  while (glGetError() != GL_NO_ERROR) {}
  auto bpp = format->bytes_per_pixel();
  if (bpp == 0)
    return false;

  glGenTextures(1, &pass->shm_texture);
  glBindTexture(GL_TEXTURE_2D, pass->shm_texture);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  glTexImage2D(
    GL_TEXTURE_2D,
    0,
    format->internal_format ? format->internal_format : format->format,
    pass->width,
    pass->height,
    0,
    format->format,
    format->type,
    nullptr
  );

  glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
  auto bytes = static_cast<const uint8_t*>(pass->shm_data);
  bool swizzle = format->needs_swizzle();
  uint8_t* row = nullptr;
  if (swizzle) {
    row = static_cast<uint8_t*>(malloc(static_cast<size_t>(pass->width) * 4));
    if (!row) {
      glDeleteTextures(1, &pass->shm_texture);
      pass->shm_texture = 0;
      return false;
    }
  }
  for (int y = 0; y < pass->height; y++) {
    const void* src = bytes + static_cast<size_t>(y) * pass->shm_stride;
    if (swizzle) {
      format->swizzle_row(static_cast<const uint8_t*>(src), row, pass->width);
      src = row;
    }
    glTexSubImage2D(
      GL_TEXTURE_2D,
      0,
      0,
      y,
      pass->width,
      1,
      format->format,
      format->type,
      src
    );
  }
  free(row);
  glBindTexture(GL_TEXTURE_2D, 0);

  glGenFramebuffers(1, &pass->fbo);
  glBindFramebuffer(GL_FRAMEBUFFER, pass->fbo);
  glFramebufferTexture2D(
    GL_FRAMEBUFFER,
    GL_COLOR_ATTACHMENT0,
    GL_TEXTURE_2D,
    pass->shm_texture,
    0
  );
  GLenum status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
  glBindFramebuffer(GL_FRAMEBUFFER, 0);
  if (status != GL_FRAMEBUFFER_COMPLETE) {
    log::error("SHM framebuffer is incomplete: 0x{:x}", status);
    glDeleteFramebuffers(1, &pass->fbo);
    glDeleteTextures(1, &pass->shm_texture);
    pass->fbo = 0;
    pass->shm_texture = 0;
    return false;
  }
  return true;
}

static bool convert_readback_row(
  const uint8_t* rgba,
  uint8_t* dst,
  int width,
  uint32_t format
) {
  switch (format) {
    case DRM_FORMAT_ABGR8888:
    case DRM_FORMAT_XBGR8888:
      memcpy(dst, rgba, static_cast<size_t>(width) * 4);
      return true;
    case DRM_FORMAT_ARGB8888:
    case DRM_FORMAT_XRGB8888:
      for (int x = 0; x < width; x++) {
        dst[x * 4 + 0] = rgba[x * 4 + 2];
        dst[x * 4 + 1] = rgba[x * 4 + 1];
        dst[x * 4 + 2] = rgba[x * 4 + 0];
        dst[x * 4 + 3] = rgba[x * 4 + 3];
      }
      return true;
    case DRM_FORMAT_BGRA8888:
    case DRM_FORMAT_BGRX8888:
      for (int x = 0; x < width; x++) {
        dst[x * 4 + 0] = rgba[x * 4 + 3];
        dst[x * 4 + 1] = rgba[x * 4 + 0];
        dst[x * 4 + 2] = rgba[x * 4 + 1];
        dst[x * 4 + 3] = rgba[x * 4 + 2];
      }
      return true;
    case DRM_FORMAT_RGBA8888:
    case DRM_FORMAT_RGBX8888:
      for (int x = 0; x < width; x++) {
        dst[x * 4 + 0] = rgba[x * 4 + 3];
        dst[x * 4 + 1] = rgba[x * 4 + 2];
        dst[x * 4 + 2] = rgba[x * 4 + 1];
        dst[x * 4 + 3] = rgba[x * 4 + 0];
      }
      return true;
    case DRM_FORMAT_RGB565:
      for (int x = 0; x < width; x++) {
        uint16_t r = rgba[x * 4 + 0] >> 3;
        uint16_t g = rgba[x * 4 + 1] >> 2;
        uint16_t b = rgba[x * 4 + 2] >> 3;
        uint16_t value = static_cast<uint16_t>((r << 11) | (g << 5) | b);
        memcpy(dst + x * 2, &value, sizeof(value));
      }
      return true;
    case DRM_FORMAT_ABGR2101010:
    case DRM_FORMAT_XBGR2101010:
      for (int x = 0; x < width; x++) {
        uint32_t r = static_cast<uint32_t>(rgba[x * 4 + 0]) << 2;
        uint32_t g = static_cast<uint32_t>(rgba[x * 4 + 1]) << 2;
        uint32_t b = static_cast<uint32_t>(rgba[x * 4 + 2]) << 2;
        uint32_t a = format == DRM_FORMAT_ABGR2101010
          ? static_cast<uint32_t>(rgba[x * 4 + 3]) << 2
          : 0x3u;
        uint32_t value = (a << 30) | (b << 20) | (g << 10) | r;
        memcpy(dst + x * 4, &value, sizeof(value));
      }
      return true;
    default:
      return false;
  }
}

bool readback_shm(RenderPass* pass) {
  if (!pass->shm_access || !pass->shm_writable)
    return false;

  auto* format = gl_format_from_drm(pass->shm_format);
  if (!format)
    return false;
  auto bpp = format->bytes_per_pixel();
  if (bpp == 0)
    return false;
  if (pass->shm_stride < static_cast<size_t>(pass->width) * bpp)
    return false;

  glBindFramebuffer(GL_FRAMEBUFFER, pass->fbo);
  glFinish();
  glPixelStorei(GL_PACK_ALIGNMENT, 1);

  auto row =
    static_cast<uint8_t*>(malloc(static_cast<size_t>(pass->width) * 4));
  if (!row)
    return false;

  auto dst = static_cast<uint8_t*>(pass->shm_data);
  bool ok = true;
  for (int y = 0; y < pass->height; y++) {
    glReadPixels(0, y, pass->width, 1, GL_RGBA, GL_UNSIGNED_BYTE, row);
    if (!convert_readback_row(
          row,
          dst + static_cast<size_t>(y) * pass->shm_stride,
          pass->width,
          pass->shm_format
        )) {
      ok = false;
      break;
    }
  }

  free(row);

  glBindFramebuffer(GL_FRAMEBUFFER, 0);
  return ok;
}

} // namespace ura::render::raylib
