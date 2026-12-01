#include "ura/render/raylib/raylib_renderer.hpp"
#include "ura/core/log.hpp"
#include "src/render/raylib/internal/renderer.hpp"

#include <cstdlib>
#include <new>
#include "src/internal/wlr_headers.hpp"

namespace ura::render::raylib {

static int renderer_timer_get_duration_ns(wlr_render_timer* timer);
static void renderer_timer_destroy(wlr_render_timer* timer);

static const wlr_render_timer_impl render_timer_impl = {
  .get_duration_ns = renderer_timer_get_duration_ns,
  .destroy = renderer_timer_destroy,
};

Renderer::Renderer() :
  effects(std::make_unique<EffectManager>()) {
  wl_list_init(&this->buffers);
  wl_list_init(&this->textures);
}

Renderer::~Renderer() {
  // Texture and buffer helpers make the EGL context current themselves. The
  // outer guard keeps effect/shader/rlgl teardown in one context scope.
  Texture* texture;
  Texture* texture_tmp;
  wl_list_for_each_safe(texture, texture_tmp, &this->textures, link) {
    delete texture;
  }

  Buffer* buffer;
  Buffer* buffer_tmp;
  wl_list_for_each_safe(buffer, buffer_tmp, &this->buffers, link) {
    delete buffer;
  }

  if (this->egl.valid()) {
    auto current = this->egl.make_current();
    if (current.ok()) {
      this->effects->finish_programs();
      this->effects->finish_textures();
      this->effects->finish_targets();
      shader_finish(this);
      if (this->rlgl_ready)
        rlglClose();
    }
  }
  this->rlgl_ready = false;

  // EglContext's destructor finishes the display/context after all GL owners
  // above have run.
}

RenderPass* Renderer::begin_buffer_pass(
  wlr_buffer* buffer,
  const wlr_buffer_pass_options* options
) {
  return RenderPass::begin(*this, buffer, options);
}

Texture* Renderer::create_texture_from_buffer(wlr_buffer* buffer) {
  return Texture::from_buffer(*this, buffer);
}

static const wlr_drm_format_set*
renderer_get_texture_formats(wlr_renderer* wlr_renderer, uint32_t buffer_caps) {
  Renderer* renderer = Renderer::from(wlr_renderer);
  if (buffer_caps & WLR_BUFFER_CAP_DMABUF)
    return &renderer->egl.texture_formats;
  if (buffer_caps & (WLR_BUFFER_CAP_DATA_PTR | WLR_BUFFER_CAP_SHM))
    return &renderer->egl.shm_formats;
  return nullptr;
}

static const wlr_drm_format_set*
renderer_get_render_formats(wlr_renderer* wlr_renderer) {
  Renderer* renderer = Renderer::from(wlr_renderer);
  if (renderer->egl.render_formats.len > 0)
    return &renderer->egl.render_formats;
  return &renderer->egl.shm_formats;
}

static int renderer_get_drm_fd(wlr_renderer* wlr_renderer) {
  return Renderer::from(wlr_renderer)->egl.drm_fd;
}

static wlr_texture*
renderer_texture_from_buffer(wlr_renderer* wlr_renderer, wlr_buffer* buffer) {
  Renderer* renderer = Renderer::from(wlr_renderer);
  Texture* texture = renderer->create_texture_from_buffer(buffer);
  return texture ? &texture->base : nullptr;
}

static wlr_render_pass* renderer_begin_buffer_pass(
  wlr_renderer* wlr_renderer,
  wlr_buffer* buffer,
  const wlr_buffer_pass_options* options
) {
  Renderer* renderer = Renderer::from(wlr_renderer);
  RenderPass* pass = renderer->begin_buffer_pass(buffer, options);
  return pass ? &pass->base : nullptr;
}

static wlr_render_timer* renderer_timer_create(wlr_renderer* wlr_renderer) {
  (void)wlr_renderer;
  auto* timer = new (std::nothrow) RenderTimer();
  if (!timer)
    return nullptr;
  timer->base.impl = &render_timer_impl;
  return &timer->base;
}

static int renderer_timer_get_duration_ns(wlr_render_timer* wlr_timer) {
  RenderTimer* timer = wl_container_of(wlr_timer, timer, base);
  if (timer->end.tv_sec == 0 && timer->end.tv_nsec == 0)
    return -1;
  time_t sec = timer->end.tv_sec - timer->start.tv_sec;
  long nsec = timer->end.tv_nsec - timer->start.tv_nsec;
  return static_cast<int>(sec * 1000000000L + nsec);
}

static void renderer_timer_destroy(wlr_render_timer* wlr_timer) {
  RenderTimer* timer = wl_container_of(wlr_timer, timer, base);
  delete timer;
}

static void renderer_destroy(wlr_renderer* wlr_renderer) {
  delete Renderer::from(wlr_renderer);
}

static const wlr_renderer_impl renderer_impl = {
  .get_texture_formats = renderer_get_texture_formats,
  .get_render_formats = renderer_get_render_formats,
  .destroy = renderer_destroy,
  .get_drm_fd = renderer_get_drm_fd,
  .texture_from_buffer = renderer_texture_from_buffer,
  .begin_buffer_pass = renderer_begin_buffer_pass,
  .render_timer_create = renderer_timer_create,
};

bool Renderer::init(wlr_backend* backend) {
  if (!this->egl.init(backend)) {
    ura::log::error("Failed to initialize EGL for raylib renderer");
    return false;
  }

  auto current = this->egl.make_current();
  if (!current.ok())
    return false;

  rlLoadExtensions(reinterpret_cast<void*>(eglGetProcAddress));
  rlglInit(1, 1);
  if (rlGetShaderIdDefault() == 0 || rlGetTextureIdDefault() == 0) {
    ura::log::error("Failed to initialize rlgl");
    this->rlgl_ready = true; // The destructor must call rlglClose().
    return false;
  }
  this->rlgl_ready = true;
  this->white_texture = rlGetTextureIdDefault();

  const char* gl_renderer =
    reinterpret_cast<const char*>(glGetString(GL_RENDERER));
  const char* gl_version =
    reinterpret_cast<const char*>(glGetString(GL_VERSION));
  ura::log::info(
    "Raylib renderer GL: {} ({})",
    gl_renderer ? gl_renderer : "unknown",
    gl_version ? gl_version : "unknown"
  );

  if (!shader_init(this))
    return false;

  if (!renderer_init_surface_formats(this)) {
    ura::log::error("Raylib renderer has no usable surface formats");
    return false;
  }

  uint32_t caps = WLR_BUFFER_CAP_DATA_PTR | WLR_BUFFER_CAP_SHM;
  if (this->egl.has_dmabuf_import)
    caps |= WLR_BUFFER_CAP_DMABUF;

  wlr_renderer_init(&this->base, &renderer_impl, caps);
  this->base.features.input_color_transform = false;
  this->base.features.output_color_transform = false;
  this->base.features.timeline = this->egl.has_native_fence
    && this->egl.has_fence_sync && this->egl.has_wait_sync;
  this->drm_fd = this->egl.drm_fd;

  ura::log::info(
    "Created raylib renderer (GLES2 via rlgl, drm_fd={}, dmabuf={}, "
    "modifiers={}, timeline={})",
    this->drm_fd,
    this->egl.has_dmabuf_import ? "yes" : "no",
    this->egl.has_dmabuf_modifiers ? "yes" : "no",
    this->base.features.timeline ? "yes" : "no"
  );
  return true;
}

} // namespace ura::render::raylib

extern "C" struct wlr_renderer*
ura_raylib_renderer_create(struct wlr_backend* backend) {
  using namespace ura::render::raylib;

  if (!backend)
    return nullptr;

  auto* renderer = new (std::nothrow) Renderer();
  if (!renderer)
    return nullptr;

  if (!renderer->init(backend)) {
    delete renderer;
    return nullptr;
  }

  return &renderer->base;
}
