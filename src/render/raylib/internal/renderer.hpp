#pragma once

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES2/gl2.h>
#include <GLES2/gl2ext.h>
#include <drm_fourcc.h>
#include <pixman.h>
#include <raymath.h>
#include <cstddef>
#include <cstdint>
#include <ctime>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include "ura/render/effect.hpp"
#include "ura/render/raylib/effect_renderer.hpp"

extern "C" {
#include <wayland-server-core.h>
}

#define static
#define class class_
#define namespace namespace_
#define delete delete_
extern "C" {
#include <wlr/backend.h>
#include <wlr/render/dmabuf.h>
#include <wlr/render/drm_format_set.h>
#include <wlr/render/drm_syncobj.h>
#include <wlr/render/interface.h>
#include <wlr/render/pass.h>
#include <wlr/render/wlr_renderer.h>
#include <wlr/render/wlr_texture.h>
#include <wlr/types/wlr_buffer.h>
#include <wlr/util/addon.h>
}
#undef static
#undef class
#undef namespace
#undef delete

struct gbm_device;

namespace ura::render::raylib {

struct Renderer;
struct RenderPass;
struct Texture;
struct Buffer;
struct RenderTimer;

struct GlFormat {
  uint32_t drm_format;
  GLint internal_format;
  GLenum format;
  GLenum type;
  // Whether the format carries an alpha channel.
  bool alpha;
  // Byte indices (R,G,B,A) used to convert DRM memory order to GL_RGBA.
  uint8_t upload_swizzle[4];

  size_t bytes_per_pixel() const;
  bool needs_swizzle() const;
  void swizzle_row(const uint8_t* src, uint8_t* dst, int width) const;

  static const GlFormat* from_drm(uint32_t format);
  static const GlFormat* from_gl(GLenum format, GLenum type, bool alpha);
  static bool has_alpha(uint32_t format);
  static bool is_ycbcr(uint32_t format);
};

struct Shader {
  GLuint id;
  int mvp;
  int texture;
  int color;
  int pos_attrib;
  int tex_attrib;
  int tint;
  int direction;
  int opaque;
  bool valid;

  static Shader compile(
    const char* vert,
    const char* frag,
    bool require_texture,
    bool require_color = true
  );
  static Shader load_fragment(const char* fragment_source);
  void destroy();
  void set_projection(int width, int height) const;
};

struct ShaderLibrary {
  Shader rect {};
  Shader tex_rgba {};
  Shader tex_rgbx {};
  Shader external {};
  Shader effect_copy {};

  bool init(bool has_external_oes);
  void finish();
};

struct EglSavedContext {
  EGLDisplay display;
  EGLContext context;
  EGLSurface draw_surface;
  EGLSurface read_surface;
};

class EglContext {
public:
  class ScopedCurrent {
  public:
    explicit ScopedCurrent(EglContext& egl) noexcept;
    ~ScopedCurrent() noexcept;
    ScopedCurrent(const ScopedCurrent&) = delete;
    ScopedCurrent& operator=(const ScopedCurrent&) = delete;

    [[nodiscard]] bool ok() const noexcept {
      return this->active_;
    }

  private:
    EglSavedContext saved_ {};
    bool active_ = false;
  };

  EglContext();
  ~EglContext();
  EglContext(const EglContext&) = delete;
  EglContext& operator=(const EglContext&) = delete;

  bool init(wlr_backend* backend);
  void finish();
  bool init_surface_formats();
  [[nodiscard]] bool
  wait_timeline(wlr_drm_syncobj_timeline* timeline, uint64_t point) const;
  [[nodiscard]] bool
  signal_timeline(wlr_drm_syncobj_timeline* timeline, uint64_t point) const;
  [[nodiscard]] ScopedCurrent make_current() noexcept;
  [[nodiscard]] bool valid() const noexcept;
  static bool has_extension(const char* extensions, const char* name);

  EGLDisplay display = EGL_NO_DISPLAY;
  EGLContext context = EGL_NO_CONTEXT;
  EGLSurface surface = EGL_NO_SURFACE;
  EGLConfig config = nullptr;
  struct gbm_device* gbm_device = nullptr;
  int drm_fd = -1;
  bool owns_drm_fd = false;
  bool owns_gbm_device = false;
  bool surfaceless = false;
  const char* display_backend = nullptr;

  bool has_image_base = false;
  bool has_dmabuf_import = false;
  bool has_dmabuf_modifiers = false;
  bool has_surfaceless_context = false;
  bool has_native_fence = false;
  bool has_fence_sync = false;
  bool has_wait_sync = false;
  bool has_bgra = false;
  bool has_egl_image_external = false;

  PFNEGLCREATEIMAGEKHRPROC create_image = nullptr;
  PFNEGLDESTROYIMAGEKHRPROC destroy_image = nullptr;
  PFNEGLQUERYDMABUFFORMATSEXTPROC query_dmabuf_formats = nullptr;
  PFNEGLQUERYDMABUFMODIFIERSEXTPROC query_dmabuf_modifiers = nullptr;
  PFNEGLCREATESYNCKHRPROC create_sync = nullptr;
  PFNEGLDESTROYSYNCKHRPROC destroy_sync = nullptr;
  PFNEGLCLIENTWAITSYNCKHRPROC client_wait_sync = nullptr;
  PFNEGLWAITSYNCKHRPROC wait_sync = nullptr;
  PFNEGLDUPNATIVEFENCEFDANDROIDPROC dup_native_fence_fd = nullptr;
  PFNGLEGLIMAGETARGETTEXTURE2DOESPROC image_target_texture = nullptr;
  PFNGLEGLIMAGETARGETRENDERBUFFERSTORAGEOESPROC image_target_renderbuffer =
    nullptr;

  wlr_drm_format_set texture_formats {};
  wlr_drm_format_set render_formats {};
  wlr_drm_format_set shm_formats {};

private:
  friend struct RenderPass;

  bool make_current_raw(EglSavedContext& saved);
  static void restore_context(const EglSavedContext& saved);
};

struct EffectTarget {
  GLuint texture = 0;
  GLuint fbo = 0;
  int width = 0;
  int height = 0;
};

struct EffectPassProgram {
  Shader shader;
  std::unordered_map<std::string, int> uniforms;
  std::unordered_map<std::string, int> samplers;
  int texel_size = -1;
};

struct EffectProgram {
  EffectHandle handle;
  // Keep only a weak reference so unregistered pipelines can release their
  // GPU programs once all EffectInstances/FramePlans are gone.
  std::weak_ptr<const EffectPipeline> pipeline;
  std::vector<EffectPassProgram> passes;
  bool failed = false;
};

struct EffectTextureProgram {
  std::weak_ptr<const EffectTexture> texture;
  GLuint id = 0;
  int width = 0;
  int height = 0;
};

// Owns all GL objects that are cached for effect pipelines. The GL resources
// are destroyed explicitly by Renderer while the EGL context is current; this
// container itself has no GL calls in its destructor.
struct EffectManager {
  std::vector<EffectTarget> targets;
  std::unordered_map<const EffectPipeline*, EffectProgram> programs;
  std::unordered_map<const EffectTexture*, EffectTextureProgram> textures;

  EffectProgram*
  get_program(Renderer& renderer, const EffectInstance& instance);
  GLuint get_texture(Renderer& renderer, const EffectTexture& texture);

  bool compose(
    RenderPass& pass,
    const EffectGroupItem* items,
    std::size_t count,
    const EffectInstance& effect,
    float scale,
    float rotation,
    double rotation_center_x,
    double rotation_center_y
  );

  EffectTarget* ensure_target(int index, int width, int height);
  void prune_programs();
  void prune_textures();
  void finish_programs();
  void finish_textures();
  void finish_targets();
};

struct Renderer {
  wlr_renderer base {};
  EglContext egl;
  int drm_fd = -1;
  ShaderLibrary shaders;
  std::unique_ptr<EffectManager> effects;
  wl_list buffers {}; // Buffer::link
  wl_list textures {}; // Texture::link

  Renderer();
  ~Renderer();

  bool init(wlr_backend* backend);

  RenderPass*
  begin_buffer_pass(wlr_buffer* buffer, const wlr_buffer_pass_options* options);
  Texture* create_texture_from_buffer(wlr_buffer* buffer);
  Buffer* get_or_create_buffer(wlr_buffer* buffer);

  Renderer(const Renderer&) = delete;
  Renderer& operator=(const Renderer&) = delete;

  static Renderer* from(wlr_renderer* renderer) {
    Renderer* sample = nullptr;
    return wl_container_of(renderer, sample, base);
  }
};

struct Buffer {
  Renderer* renderer = nullptr;
  wlr_buffer* buffer = nullptr;
  EGLImageKHR image = EGL_NO_IMAGE_KHR;
  bool external_only = false;
  GLuint rbo = 0;
  GLuint fbo = 0;
  int width = 0;
  int height = 0;
  uint32_t format = 0;
  wlr_addon addon {};
  wl_list link {}; // Renderer::buffers
  bool addon_registered = false;
  bool linked = false;

  Buffer();
  ~Buffer();
  bool ensure_render_target();
  Buffer(const Buffer&) = delete;
  Buffer& operator=(const Buffer&) = delete;
};

struct Texture {
  wlr_texture base {};
  Renderer* renderer = nullptr;
  GLuint tex = 0;
  GLenum target = 0;
  bool has_alpha = false;
  bool mutable_texture = false;
  uint32_t drm_format = 0;
  Buffer* buffer = nullptr;
  wl_list link {}; // Renderer::textures

  Texture();
  ~Texture();
  static Texture* from_buffer(Renderer& renderer, wlr_buffer* buffer);
  Texture(const Texture&) = delete;
  Texture& operator=(const Texture&) = delete;
};

struct RenderPass {
  wlr_render_pass base {};
  Renderer* renderer = nullptr;
  wlr_buffer* buffer = nullptr;
  Buffer* target = nullptr;
  GLuint fbo = 0;
  GLuint shm_texture = 0;
  bool shm_access = false;
  bool shm_writable = false;
  void* shm_data = nullptr;
  size_t shm_stride = 0;
  uint32_t shm_format = 0;
  int width = 0;
  int height = 0;
  pixman_region32_t damage {};
  wlr_drm_syncobj_timeline* signal_timeline = nullptr;
  uint64_t signal_point = 0;
  RenderTimer* timer = nullptr;
  EglSavedContext saved {};

  bool buffer_locked = false;
  bool damage_initialized = false;
  bool saved_context = false;

  static RenderPass* from(wlr_render_pass* pass) {
    return reinterpret_cast<RenderPass*>(pass);
  }

  static RenderPass* try_from(wlr_render_pass* base);

  RenderPass() = default;
  ~RenderPass();

  static RenderPass* begin(
    Renderer& renderer,
    wlr_buffer* buffer,
    const wlr_buffer_pass_options* options
  );

  RenderPass(const RenderPass&) = delete;
  RenderPass& operator=(const RenderPass&) = delete;

  bool submit();
  void add_texture(const wlr_render_texture_options* options);
  void add_rect(const wlr_render_rect_options* options);

  void add_damage(const wlr_box& box);
  void set_blend(bool none);
  bool apply_scissor(const pixman_box32_t& rect);
  void draw_rect(
    const wlr_box& box,
    const wlr_render_color& color,
    const pixman_region32_t* clip,
    bool blend_none
  );
  bool init_shm_target(const GlFormat& format);
  bool readback_shm();
  bool signal_render_timeline();
  void apply_debug_tint();
  static void reset_vertex_attributes();
  static Matrix transform_matrix(enum wl_output_transform transform);
  static Matrix texture_matrix(
    const wlr_render_texture_options& options,
    const Texture& texture
  );

private:
  void
  draw_rect_region(const pixman_box32_t& rect, const wlr_render_color& color);
};

struct RenderTimer {
  wlr_render_timer base {};
  timespec start {};
  timespec end {};
  bool started = false;
};

} // namespace ura::render::raylib
