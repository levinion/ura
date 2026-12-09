#include "src/render/raylib/internal/renderer.hpp"
#include "ura/core/log.hpp"

#include <raymath.h>

#include <new>

extern "C" {
#include <wlr/util/box.h>
#include <wlr/util/transform.h>
}

namespace ura::render::raylib {

static bool render_pass_submit_cb(wlr_render_pass* pass);
static void render_pass_add_texture_cb(
  wlr_render_pass* pass,
  const wlr_render_texture_options* options
);
static void render_pass_add_rect_cb(
  wlr_render_pass* pass,
  const wlr_render_rect_options* options
);

static const wlr_render_pass_impl render_pass_impl = {
  .submit = render_pass_submit_cb,
  .add_texture = render_pass_add_texture_cb,
  .add_rect = render_pass_add_rect_cb,
};

RenderPass* RenderPass::try_from(wlr_render_pass* base) {
  if (!base || base->impl != &render_pass_impl)
    return nullptr;
  return RenderPass::from(base);
}

// raymath stores matrices in row-major order, but MatrixMultiply(A, B)
// returns B * A for that layout. Callers below therefore put the new factor
// on the left to append it to the current transform.
Matrix RenderPass::transform_matrix(enum wl_output_transform transform) {
  switch (transform) {
    case WL_OUTPUT_TRANSFORM_NORMAL:
      return MatrixIdentity();
    case WL_OUTPUT_TRANSFORM_90:
      return MatrixRotateZ(90.0f * DEG2RAD);
    case WL_OUTPUT_TRANSFORM_180:
      return MatrixRotateZ(180.0f * DEG2RAD);
    case WL_OUTPUT_TRANSFORM_270:
      return MatrixRotateZ(270.0f * DEG2RAD);
    case WL_OUTPUT_TRANSFORM_FLIPPED:
      return MatrixScale(-1.0f, 1.0f, 1.0f);
    case WL_OUTPUT_TRANSFORM_FLIPPED_90:
      return MatrixMultiply(
        MatrixRotateZ(90.0f * DEG2RAD),
        MatrixScale(-1.0f, 1.0f, 1.0f)
      );
    case WL_OUTPUT_TRANSFORM_FLIPPED_180:
      return MatrixMultiply(
        MatrixRotateZ(180.0f * DEG2RAD),
        MatrixScale(-1.0f, 1.0f, 1.0f)
      );
    case WL_OUTPUT_TRANSFORM_FLIPPED_270:
      return MatrixMultiply(
        MatrixRotateZ(270.0f * DEG2RAD),
        MatrixScale(-1.0f, 1.0f, 1.0f)
      );
  }
  return MatrixIdentity();
}

Matrix RenderPass::texture_matrix(
  const wlr_render_texture_options& options,
  const Texture& texture
) {
  wlr_fbox src {};
  wlr_render_texture_options_get_src_box(&options, &src);
  src.x /= texture.base.width;
  src.y /= texture.base.height;
  src.width /= texture.base.width;
  src.height /= texture.base.height;

  auto transform = options.transform;
  if (transform & WL_OUTPUT_TRANSFORM_90)
    transform = wlr_output_transform_invert(transform);

  Matrix matrix = MatrixIdentity();
  matrix = MatrixMultiply(
    MatrixTranslate(static_cast<float>(src.x), static_cast<float>(src.y), 0),
    matrix
  );
  matrix = MatrixMultiply(
    MatrixScale(
      static_cast<float>(src.width),
      static_cast<float>(src.height),
      1
    ),
    matrix
  );
  matrix = MatrixMultiply(MatrixTranslate(0.5f, 0.5f, 0), matrix);
  matrix = MatrixMultiply(transform_matrix(transform), matrix);
  matrix = MatrixMultiply(MatrixTranslate(-0.5f, -0.5f, 0), matrix);
  return matrix;
}

void RenderPass::add_damage(const wlr_box& box) {
  wlr_box clipped {};
  wlr_box bounds = {
    .x = 0,
    .y = 0,
    .width = this->width,
    .height = this->height,
  };
  if (!wlr_box_intersection(&clipped, &box, &bounds))
    return;
  if (clipped.width <= 0 || clipped.height <= 0)
    return;
  pixman_region32_union_rect(
    &this->damage,
    &this->damage,
    clipped.x,
    clipped.y,
    clipped.width,
    clipped.height
  );
}

void RenderPass::reset_vertex_attributes() {
  for (GLuint i = 0; i < 8; i++) glDisableVertexAttribArray(i);
  glBindBuffer(GL_ARRAY_BUFFER, 0);
  glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
}

void RenderPass::set_blend(bool none) {
  if (none) {
    glDisable(GL_BLEND);
  } else {
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
  }
}

bool RenderPass::apply_scissor(const pixman_box32_t& rect) {
  int x = rect.x1;
  int y = rect.y1;
  int width = rect.x2 - rect.x1;
  int height = rect.y2 - rect.y1;
  if (x < 0) {
    width += x;
    x = 0;
  }
  if (y < 0) {
    height += y;
    y = 0;
  }
  if (x + width > this->width)
    width = this->width - x;
  if (y + height > this->height)
    height = this->height - y;
  if (width <= 0 || height <= 0)
    return false;

  glEnable(GL_SCISSOR_TEST);
  glScissor(x, y, width, height);
  return true;
}

void RenderPass::draw_rect_region(
  const pixman_box32_t& rect,
  const wlr_render_color& color
) {
  auto& shader = this->renderer->shaders.rect;
  if (!shader.valid)
    return;

  if (!this->apply_scissor(rect))
    return;

  float x1 = static_cast<float>(rect.x1);
  float y1 = static_cast<float>(rect.y1);
  float x2 = static_cast<float>(rect.x2);
  float y2 = static_cast<float>(rect.y2);
  const float positions[] = {
    x1, y1, x2, y1, x2, y2, x1, y1, x2, y2, x1, y2,
  };

  reset_vertex_attributes();
  glUseProgram(shader.id);
  shader.set_projection(this->width, this->height);
  glUniform4f(shader.color, color.r, color.g, color.b, color.a);
  glEnableVertexAttribArray(shader.pos_attrib);
  glVertexAttribPointer(shader.pos_attrib, 2, GL_FLOAT, GL_FALSE, 0, positions);
  glDrawArrays(GL_TRIANGLES, 0, 6);
  glDisableVertexAttribArray(shader.pos_attrib);
  glUseProgram(0);

  glDisable(GL_SCISSOR_TEST);
}

void RenderPass::draw_rect(
  const wlr_box& box,
  const wlr_render_color& color,
  const pixman_region32_t* clip,
  bool blend_none
) {
  this->set_blend(blend_none);

  pixman_region32_t region;
  pixman_region32_init_rect(&region, box.x, box.y, box.width, box.height);
  if (clip)
    pixman_region32_intersect(&region, &region, clip);

  int rects_len = 0;
  const pixman_box32_t* rects = pixman_region32_rectangles(&region, &rects_len);
  for (int i = 0; i < rects_len; i++) this->draw_rect_region(rects[i], color);

  pixman_region32_fini(&region);
  this->add_damage(box);
}

RenderPass* RenderPass::begin(
  Renderer& renderer_ref,
  wlr_buffer* buffer,
  const wlr_buffer_pass_options* options
) {
  Renderer* renderer = &renderer_ref;
  if (!buffer)
    return nullptr;

  auto* pass = new (std::nothrow) RenderPass();
  if (!pass)
    return nullptr;

  wlr_render_pass_init(&pass->base, &render_pass_impl);
  pass->renderer = renderer;
  pass->buffer = wlr_buffer_lock(buffer);
  pass->buffer_locked = true;
  pass->width = buffer->width;
  pass->height = buffer->height;
  pass->shm_format = DRM_FORMAT_INVALID;
  pixman_region32_init(&pass->damage);
  pass->damage_initialized = true;

  if (options) {
    pass->signal_timeline = options->signal_timeline
      ? wlr_drm_syncobj_timeline_ref(options->signal_timeline)
      : nullptr;
    pass->signal_point = options->signal_point;
    if (options->timer)
      pass->timer = wl_container_of(options->timer, pass->timer, base);
  }

  if (!renderer->egl.make_current_raw(pass->saved)) {
    delete pass;
    return nullptr;
  }
  pass->saved_context = true;

  wlr_dmabuf_attributes attributes {};
  if (wlr_buffer_get_dmabuf(buffer, &attributes)) {
    pass->target = renderer->get_or_create_buffer(buffer);
    if (!pass->target || !pass->target->ensure_render_target()) {
      delete pass;
      return nullptr;
    }
    pass->fbo = pass->target->fbo;
  } else {
    void* data = nullptr;
    uint32_t format = DRM_FORMAT_INVALID;
    size_t stride = 0;
    uint32_t access =
      WLR_BUFFER_DATA_PTR_ACCESS_READ | WLR_BUFFER_DATA_PTR_ACCESS_WRITE;
    if (!wlr_buffer_begin_data_ptr_access(
          buffer,
          access,
          &data,
          &format,
          &stride
        )) {
      access = WLR_BUFFER_DATA_PTR_ACCESS_READ;
      if (!wlr_buffer_begin_data_ptr_access(
            buffer,
            access,
            &data,
            &format,
            &stride
          )) {
        delete pass;
        return nullptr;
      }
      log::info("SHM render target is read-only");
    }

    pass->shm_access = true;
    pass->shm_writable = access & WLR_BUFFER_DATA_PTR_ACCESS_WRITE;
    pass->shm_data = data;
    pass->shm_format = format;
    pass->shm_stride = stride;

    const GlFormat* gl_format = GlFormat::from_drm(format);
    if (!gl_format || !pass->init_shm_target(*gl_format)) {
      delete pass;
      return nullptr;
    }
  }

  if (pass->timer) {
    clock_gettime(CLOCK_MONOTONIC, &pass->timer->start);
    pass->timer->started = true;
  }

  glBindFramebuffer(GL_FRAMEBUFFER, pass->fbo);
  glViewport(0, 0, pass->width, pass->height);
  glDisable(GL_SCISSOR_TEST);
  glDisable(GL_DEPTH_TEST);
  glDisable(GL_CULL_FACE);

  return pass;
}

RenderPass::~RenderPass() {
  if (this->shm_texture) {
    glDeleteFramebuffers(1, &this->fbo);
    glDeleteTextures(1, &this->shm_texture);
  }

  if (this->shm_access)
    wlr_buffer_end_data_ptr_access(this->buffer);

  if (this->signal_timeline)
    wlr_drm_syncobj_timeline_unref(this->signal_timeline);

  if (this->saved_context)
    EglContext::restore_context(this->saved);

  if (this->buffer_locked)
    wlr_buffer_unlock(this->buffer);

  if (this->damage_initialized)
    pixman_region32_fini(&this->damage);
}

bool RenderPass::signal_render_timeline() {
  if (!this->signal_timeline)
    return false;
  return this->renderer->egl.signal_timeline(
    this->signal_timeline,
    this->signal_point
  );
}

bool RenderPass::submit() {
  glBindFramebuffer(GL_FRAMEBUFFER, this->fbo);
  this->apply_debug_tint();

  bool ok = true;
  if (this->shm_texture) {
    if (!this->readback_shm()) {
      log::error("Failed to read back SHM render target");
      ok = false;
    }
  }

  if (this->signal_timeline) {
    if (!this->signal_render_timeline()) {
      log::error("Failed to signal render timeline");
      ok = false;
    }
  } else if (!this->shm_texture) {
    // No explicit synchronization was supplied by the caller. Keep the
    // legacy GPU-completion barrier only for this fallback path.
    glFinish();
  }

  if (this->timer && this->timer->started) {
    clock_gettime(CLOCK_MONOTONIC, &this->timer->end);
    this->timer->started = false;
  }

  glBindFramebuffer(GL_FRAMEBUFFER, 0);
  delete this;
  return ok;
}

void RenderPass::add_rect(const wlr_render_rect_options* options) {
  if (!options)
    return;

  wlr_box box {};
  wlr_render_rect_options_get_box(options, this->buffer, &box);
  if (box.width <= 0 || box.height <= 0)
    return;

  bool blend_none = options->color.a == 1.0f
    || options->blend_mode == WLR_RENDER_BLEND_MODE_NONE;
  this->draw_rect(box, options->color, options->clip, blend_none);
}

void RenderPass::add_texture(const wlr_render_texture_options* options) {
  if (!options || !options->texture)
    return;

  Texture* texture = wl_container_of(options->texture, texture, base);
  wlr_box dst {};
  wlr_render_texture_options_get_dst_box(options, &dst);
  if (dst.width <= 0 || dst.height <= 0)
    return;

  float alpha = wlr_render_texture_options_get_alpha(options);
  bool blend_none = (!texture->has_alpha && alpha == 1.0f)
    || options->blend_mode == WLR_RENDER_BLEND_MODE_NONE;
  this->set_blend(blend_none);

  Renderer* renderer = this->renderer;
  Shader* shader = nullptr;
  if (texture->target == GL_TEXTURE_EXTERNAL_OES)
    shader = &renderer->shaders.external;
  else
    shader = texture->has_alpha ? &renderer->shaders.tex_rgba
                                : &renderer->shaders.tex_rgbx;
  if (!shader->valid)
    return;

  auto current = renderer->egl.make_current();
  if (!current.ok())
    return;

  if (!renderer->egl.wait_timeline(options->wait_timeline, options->wait_point))
    return;

  glBindTexture(texture->target, texture->tex);
  switch (options->filter_mode) {
    case WLR_SCALE_FILTER_BILINEAR:
      glTexParameteri(texture->target, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
      glTexParameteri(texture->target, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
      break;
    case WLR_SCALE_FILTER_NEAREST:
      glTexParameteri(texture->target, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
      glTexParameteri(texture->target, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
      break;
  }
  glBindTexture(texture->target, 0);

  auto tex_matrix = texture_matrix(*options, *texture);
  auto uv0 = Vector2Transform({ 0.0f, 0.0f }, tex_matrix);
  auto uv1 = Vector2Transform({ 1.0f, 0.0f }, tex_matrix);
  auto uv2 = Vector2Transform({ 1.0f, 1.0f }, tex_matrix);
  auto uv3 = Vector2Transform({ 0.0f, 1.0f }, tex_matrix);

  float x1 = static_cast<float>(dst.x);
  float y1 = static_cast<float>(dst.y);
  float x2 = static_cast<float>(dst.x + dst.width);
  float y2 = static_cast<float>(dst.y + dst.height);
  const float vertices[] = {
    x1, y1, uv0.x, uv0.y, x2, y1, uv1.x, uv1.y, x2, y2, uv2.x, uv2.y,
    x1, y1, uv0.x, uv0.y, x2, y2, uv2.x, uv2.y, x1, y2, uv3.x, uv3.y,
  };

  pixman_region32_t region;
  pixman_region32_init_rect(&region, dst.x, dst.y, dst.width, dst.height);
  if (options->clip)
    pixman_region32_intersect(&region, &region, options->clip);

  int rects_len = 0;
  const pixman_box32_t* rects = pixman_region32_rectangles(&region, &rects_len);

  reset_vertex_attributes();
  glUseProgram(shader->id);
  shader->set_projection(this->width, this->height);
  if (shader->texture >= 0)
    glUniform1i(shader->texture, 0);
  glUniform4f(shader->color, 1.0f, 1.0f, 1.0f, alpha);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(texture->target, texture->tex);

  glEnableVertexAttribArray(shader->pos_attrib);
  glVertexAttribPointer(
    shader->pos_attrib,
    4,
    GL_FLOAT,
    GL_FALSE,
    4 * sizeof(float),
    vertices
  );

  for (int i = 0; i < rects_len; i++) {
    if (!this->apply_scissor(rects[i]))
      continue;
    glDrawArrays(GL_TRIANGLES, 0, 6);
    glDisable(GL_SCISSOR_TEST);
  }

  glDisableVertexAttribArray(shader->pos_attrib);
  glBindTexture(texture->target, 0);
  glUseProgram(0);

  pixman_region32_fini(&region);
  this->add_damage(dst);
}

static bool render_pass_submit_cb(wlr_render_pass* pass) {
  RenderPass* render_pass = RenderPass::from(pass);
  render_pass->renderer->effects->prune_programs();
  render_pass->renderer->effects->prune_textures();
  return render_pass->submit();
}

static void render_pass_add_texture_cb(
  wlr_render_pass* pass,
  const wlr_render_texture_options* options
) {
  RenderPass::from(pass)->add_texture(options);
}

static void render_pass_add_rect_cb(
  wlr_render_pass* pass,
  const wlr_render_rect_options* options
) {
  RenderPass::from(pass)->add_rect(options);
}

} // namespace ura::render::raylib
