#include "src/render/raylib/internal/renderer.hpp"
#include "ura/core/log.hpp"

#include <unistd.h>

namespace ura::render::raylib {

bool EglContext::signal_timeline(
  wlr_drm_syncobj_timeline* timeline,
  uint64_t point
) const {
  if (
    !this->has_native_fence || !this->create_sync || !this->dup_native_fence_fd
  )
    return false;

  const EGLint attrs[] = {
    EGL_SYNC_NATIVE_FENCE_FD_ANDROID,
    -1,
    EGL_NONE,
  };
  EGLSyncKHR sync =
    this->create_sync(this->display, EGL_SYNC_NATIVE_FENCE_ANDROID, attrs);
  if (sync == EGL_NO_SYNC_KHR) {
    log::error("Failed to create EGL native fence sync");
    return false;
  }

  glFlush();
  int fd = this->dup_native_fence_fd(this->display, sync);
  this->destroy_sync(this->display, sync);
  if (fd < 0) {
    log::error("Failed to export EGL native fence");
    return false;
  }

  bool ok = wlr_drm_syncobj_timeline_import_sync_file(timeline, point, fd);
  close(fd);
  return ok;
}

bool EglContext::wait_timeline(
  wlr_drm_syncobj_timeline* timeline,
  uint64_t point
) const {
  // Point 0 is the timeline's initial value: there is nothing to wait for.
  // Exporting it through drmSyncobjTransfer returns EINVAL on some drivers and
  // would otherwise make the surface be skipped every frame.
  if (!timeline || point == 0)
    return true;

  if (!this->has_native_fence || !this->create_sync || !this->destroy_sync)
    return false;

  int fd = wlr_drm_syncobj_timeline_export_sync_file(timeline, point);
  if (fd < 0) {
    log::error("Failed to export render wait timeline");
    return false;
  }

  const EGLint attrs[] = {
    EGL_SYNC_NATIVE_FENCE_FD_ANDROID,
    fd,
    EGL_NONE,
  };
  EGLSyncKHR sync =
    this->create_sync(this->display, EGL_SYNC_NATIVE_FENCE_ANDROID, attrs);
  if (sync == EGL_NO_SYNC_KHR) {
    close(fd);
    log::error("Failed to create EGL wait fence");
    return false;
  }

  bool ok = true;
  if (this->wait_sync) {
    ok = this->wait_sync(this->display, sync, 0);
  } else if (this->client_wait_sync) {
    ok = this->client_wait_sync(this->display, sync, 0, EGL_FOREVER_KHR)
      == EGL_CONDITION_SATISFIED_KHR;
  } else {
    ok = false;
  }
  this->destroy_sync(this->display, sync);
  return ok;
}

} // namespace ura::render::raylib
