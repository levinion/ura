#include "src/render/raylib/internal/renderer.hpp"
#include "ura/core/log.hpp"

#include <unistd.h>

namespace ura::render::raylib {

bool signal_timeline(RenderPass* pass) {
  Renderer* renderer = pass->renderer;
  EglContext* egl = &renderer->egl;
  if (!egl->has_native_fence || !egl->create_sync || !egl->dup_native_fence_fd)
    return false;

  const EGLint attrs[] = {
    EGL_SYNC_NATIVE_FENCE_FD_ANDROID,
    -1,
    EGL_NONE,
  };
  EGLSyncKHR sync =
    egl->create_sync(egl->display, EGL_SYNC_NATIVE_FENCE_ANDROID, attrs);
  if (sync == EGL_NO_SYNC_KHR) {
    log::error("Failed to create EGL native fence sync");
    return false;
  }

  glFlush();
  int fd = egl->dup_native_fence_fd(egl->display, sync);
  egl->destroy_sync(egl->display, sync);
  if (fd < 0) {
    log::error("Failed to export EGL native fence");
    return false;
  }

  bool ok = wlr_drm_syncobj_timeline_import_sync_file(
    pass->signal_timeline,
    pass->signal_point,
    fd
  );
  close(fd);
  return ok;
}

bool wait_for_timeline(
  Renderer* renderer,
  wlr_drm_syncobj_timeline* timeline,
  uint64_t point
) {
  // Point 0 is the timeline's initial value: there is nothing to wait for.
  // Exporting it through drmSyncobjTransfer returns EINVAL on some drivers and
  // would otherwise make the surface be skipped every frame.
  if (!timeline || point == 0)
    return true;

  EglContext* egl = &renderer->egl;
  if (!egl->has_native_fence || !egl->create_sync || !egl->destroy_sync)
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
    egl->create_sync(egl->display, EGL_SYNC_NATIVE_FENCE_ANDROID, attrs);
  if (sync == EGL_NO_SYNC_KHR) {
    close(fd);
    log::error("Failed to create EGL wait fence");
    return false;
  }

  bool ok = true;
  if (egl->wait_sync) {
    ok = egl->wait_sync(egl->display, sync, 0);
  } else if (egl->client_wait_sync) {
    ok = egl->client_wait_sync(egl->display, sync, 0, EGL_FOREVER_KHR)
      == EGL_CONDITION_SATISFIED_KHR;
  } else {
    ok = false;
  }
  egl->destroy_sync(egl->display, sync);
  return ok;
}

} // namespace ura::render::raylib
