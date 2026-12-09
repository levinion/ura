#include "src/render/raylib/internal/renderer.hpp"
#include "ura/core/log.hpp"
#include "ura/render/effect.hpp"
#include "ura/render/raylib/effect_renderer.hpp"

#include <raymath.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <vector>

extern "C" {
#include <wlr/util/box.h>
#include <wlr/util/transform.h>
}

namespace ura::render::raylib {

static void effect_target_destroy(EffectTarget& target) {
  if (target.fbo) {
    glDeleteFramebuffers(1, &target.fbo);
    target.fbo = 0;
  }
  if (target.texture) {
    glDeleteTextures(1, &target.texture);
    target.texture = 0;
  }
  target.width = 0;
  target.height = 0;
}

void EffectManager::finish_targets() {
  for (auto& target : this->targets) effect_target_destroy(target);
  this->targets.clear();
}

EffectTarget* EffectManager::ensure_target(int index, int width, int height) {
  auto& targets = this->targets;
  if (targets.size() <= static_cast<std::size_t>(index))
    targets.resize(static_cast<std::size_t>(index) + 1);
  auto& target = targets[index];
  if (target.texture && target.width == width && target.height == height)
    return &target;

  effect_target_destroy(target);

  while (glGetError() != GL_NO_ERROR) {}
  glGenTextures(1, &target.texture);
  glBindTexture(GL_TEXTURE_2D, target.texture);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  glTexImage2D(
    GL_TEXTURE_2D,
    0,
    GL_RGBA,
    width,
    height,
    0,
    GL_RGBA,
    GL_UNSIGNED_BYTE,
    nullptr
  );
  glBindTexture(GL_TEXTURE_2D, 0);

  glGenFramebuffers(1, &target.fbo);
  glBindFramebuffer(GL_FRAMEBUFFER, target.fbo);
  glFramebufferTexture2D(
    GL_FRAMEBUFFER,
    GL_COLOR_ATTACHMENT0,
    GL_TEXTURE_2D,
    target.texture,
    0
  );
  auto status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
  glBindFramebuffer(GL_FRAMEBUFFER, 0);
  if (status != GL_FRAMEBUFFER_COMPLETE) {
    log::error("EffectInstance framebuffer is incomplete: 0x{:x}", status);
    effect_target_destroy(target);
    return nullptr;
  }

  target.width = width;
  target.height = height;
  return &target;
}

static void effect_pass_begin(int width, int height, GLuint fbo) {
  glBindFramebuffer(GL_FRAMEBUFFER, fbo);
  glViewport(0, 0, width, height);
  glDisable(GL_SCISSOR_TEST);
  glDisable(GL_BLEND);
  glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
  glClear(GL_COLOR_BUFFER_BIT);
}

static void draw_effect_copy(
  Renderer* renderer,
  Texture* source,
  const wlr_render_texture_options* options,
  int target_width,
  int target_height,
  const wlr_box& dst,
  float alpha
) {
  auto matrix = RenderPass::texture_matrix(*options, *source);
  auto uv0 = Vector2Transform({ 0.0f, 0.0f }, matrix);
  auto uv1 = Vector2Transform({ 1.0f, 0.0f }, matrix);
  auto uv2 = Vector2Transform({ 1.0f, 1.0f }, matrix);
  auto uv3 = Vector2Transform({ 0.0f, 1.0f }, matrix);

  float x1 = static_cast<float>(dst.x);
  float y1 = static_cast<float>(dst.y);
  float x2 = static_cast<float>(dst.x + dst.width);
  float y2 = static_cast<float>(dst.y + dst.height);
  const float vertices[] = {
    x1, y1, uv0.x, uv0.y, x2, y1, uv1.x, uv1.y, x2, y2, uv2.x, uv2.y,
    x1, y1, uv0.x, uv0.y, x2, y2, uv2.x, uv2.y, x1, y2, uv3.x, uv3.y,
  };

  auto& shader = renderer->shaders.effect_copy;
  RenderPass::reset_vertex_attributes();
  glUseProgram(shader.id);
  shader.set_projection(target_width, target_height);
  glUniform1i(shader.texture, 0);
  glUniform4f(shader.color, 1.0f, 1.0f, 1.0f, alpha);
  glUniform4f(shader.tint, 1.0f, 1.0f, 1.0f, 1.0f);
  if (shader.opaque >= 0)
    glUniform1f(shader.opaque, source->has_alpha ? 0.0f : 1.0f);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, source->tex);
  glEnableVertexAttribArray(shader.pos_attrib);
  glVertexAttribPointer(
    shader.pos_attrib,
    4,
    GL_FLOAT,
    GL_FALSE,
    4 * sizeof(float),
    vertices
  );
  glDrawArrays(GL_TRIANGLES, 0, 6);
  glDisableVertexAttribArray(shader.pos_attrib);
  glBindTexture(GL_TEXTURE_2D, 0);
  glUseProgram(0);
}

static void draw_effect_rect(
  Renderer* renderer,
  int target_width,
  int target_height,
  const wlr_box& dst,
  const wlr_render_color& color
) {
  auto& shader = renderer->shaders.rect;
  if (!shader.valid)
    return;

  float x1 = static_cast<float>(dst.x);
  float y1 = static_cast<float>(dst.y);
  float x2 = static_cast<float>(dst.x + dst.width);
  float y2 = static_cast<float>(dst.y + dst.height);
  const float vertices[] = {
    x1, y1, x2, y1, x2, y2, x1, y1, x2, y2, x1, y2,
  };

  RenderPass::reset_vertex_attributes();
  glUseProgram(shader.id);
  shader.set_projection(target_width, target_height);
  glUniform4f(shader.color, color.r, color.g, color.b, color.a);
  glEnableVertexAttribArray(shader.pos_attrib);
  glVertexAttribPointer(shader.pos_attrib, 2, GL_FLOAT, GL_FALSE, 0, vertices);
  glDrawArrays(GL_TRIANGLES, 0, 6);
  glDisableVertexAttribArray(shader.pos_attrib);
  glUseProgram(0);
}

static void draw_effect_pass(
  Renderer* renderer,
  EffectPassProgram& pass_program,
  const EffectPass& pass,
  const EffectInstance& instance,
  const std::vector<GLuint>& inputs,
  GLuint source,
  GLuint fbo,
  int width,
  int height
) {
  effect_pass_begin(width, height, fbo);

  float w = static_cast<float>(width);
  float h = static_cast<float>(height);
  const float vertices[] = {
    0.0f, 0.0f, 0.0f, 0.0f, w, 0.0f, 1.0f, 0.0f, w,    h, 1.0f, 1.0f,
    0.0f, 0.0f, 0.0f, 0.0f, w, h,    1.0f, 1.0f, 0.0f, h, 0.0f, 1.0f,
  };

  auto& shader = pass_program.shader;
  RenderPass::reset_vertex_attributes();
  glUseProgram(shader.id);
  shader.set_projection(width, height);
  if (shader.texture >= 0)
    glUniform1i(shader.texture, 0);

  auto upload = [&](const EffectUniform& uniform) {
    auto it = pass_program.uniforms.find(uniform.name);
    if (it == pass_program.uniforms.end() || it->second < 0)
      return;
    auto location = it->second;
    auto* values = uniform.values.data();
    switch (uniform.type) {
      case EffectUniformType::Float:
        glUniform1f(location, values[0]);
        break;
      case EffectUniformType::Int:
      case EffectUniformType::Bool:
        glUniform1i(location, static_cast<int>(values[0]));
        break;
      case EffectUniformType::Vec2:
        glUniform2f(location, values[0], values[1]);
        break;
      case EffectUniformType::Vec3:
        glUniform3f(location, values[0], values[1], values[2]);
        break;
      case EffectUniformType::Vec4:
        glUniform4f(location, values[0], values[1], values[2], values[3]);
        break;
    }
  };

  for (auto& uniform : instance.uniforms) upload(uniform);
  for (auto& uniform : pass.uniforms) upload(uniform);
  if (pass_program.texel_size >= 0)
    glUniform2f(pass_program.texel_size, 1.0f / w, 1.0f / h);

  if (pass.inputs.empty()) {
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, source);
    auto it = pass_program.samplers.find("texture0");
    if (it != pass_program.samplers.end() && it->second >= 0)
      glUniform1i(it->second, 0);
  } else {
    for (std::size_t i = 0; i < pass.inputs.size() && i < inputs.size(); ++i) {
      glActiveTexture(GL_TEXTURE0 + static_cast<GLenum>(i));
      glBindTexture(GL_TEXTURE_2D, inputs[i]);
      auto it = pass_program.samplers.find(pass.inputs[i].name);
      if (it != pass_program.samplers.end() && it->second >= 0)
        glUniform1i(it->second, static_cast<int>(i));
    }
  }
  glEnableVertexAttribArray(shader.pos_attrib);
  glVertexAttribPointer(
    shader.pos_attrib,
    4,
    GL_FLOAT,
    GL_FALSE,
    4 * sizeof(float),
    vertices
  );
  glDrawArrays(GL_TRIANGLES, 0, 6);
  glDisableVertexAttribArray(shader.pos_attrib);
  glBindTexture(GL_TEXTURE_2D, 0);
  glUseProgram(0);
}

static void draw_effect_composite(
  RenderPass& pass,
  GLuint texture,
  const wlr_box& dst,
  const wlr_render_texture_options* options,
  float rotation,
  double rotation_center_x,
  double rotation_center_y
) {
  Renderer* renderer = pass.renderer;
  auto& shader = renderer->shaders.tex_rgba;
  float alpha = wlr_render_texture_options_get_alpha(options);
  // The offscreen target may contain transparent padding (especially for
  // blur), so alpha == 1 does not imply that opaque overwrite is safe.
  bool blend_none = options->blend_mode == WLR_RENDER_BLEND_MODE_NONE;
  pass.set_blend(blend_none);

  glBindFramebuffer(GL_FRAMEBUFFER, pass.fbo);
  glViewport(0, 0, pass.width, pass.height);
  glDisable(GL_SCISSOR_TEST);

  auto corner = [&](double x, double y) {
    if (rotation == 0.f)
      return std::array<double, 2> { x, y };
    auto c = std::cos(rotation);
    auto s = std::sin(rotation);
    auto dx = x - rotation_center_x;
    auto dy = y - rotation_center_y;
    return std::array<double, 2> {
      rotation_center_x + dx * c - dy * s,
      rotation_center_y + dx * s + dy * c,
    };
  };
  auto p0 = corner(dst.x, dst.y);
  auto p1 = corner(dst.x + dst.width, dst.y);
  auto p2 = corner(dst.x + dst.width, dst.y + dst.height);
  auto p3 = corner(dst.x, dst.y + dst.height);
  const float vertices[] = {
    static_cast<float>(p0[0]), static_cast<float>(p0[1]), 0.0f, 0.0f,
    static_cast<float>(p1[0]), static_cast<float>(p1[1]), 1.0f, 0.0f,
    static_cast<float>(p2[0]), static_cast<float>(p2[1]), 1.0f, 1.0f,
    static_cast<float>(p0[0]), static_cast<float>(p0[1]), 0.0f, 0.0f,
    static_cast<float>(p2[0]), static_cast<float>(p2[1]), 1.0f, 1.0f,
    static_cast<float>(p3[0]), static_cast<float>(p3[1]), 0.0f, 1.0f,
  };

  wlr_box damage_box = dst;
  if (rotation != 0.f) {
    auto left = std::min({ p0[0], p1[0], p2[0], p3[0] });
    auto top = std::min({ p0[1], p1[1], p2[1], p3[1] });
    auto right = std::max({ p0[0], p1[0], p2[0], p3[0] });
    auto bottom = std::max({ p0[1], p1[1], p2[1], p3[1] });
    damage_box = {
      static_cast<int>(std::floor(left)),
      static_cast<int>(std::floor(top)),
      static_cast<int>(std::ceil(right) - std::floor(left)),
      static_cast<int>(std::ceil(bottom) - std::floor(top)),
    };
  }

  pixman_region32_t region;
  pixman_region32_init_rect(
    &region,
    damage_box.x,
    damage_box.y,
    damage_box.width,
    damage_box.height
  );
  if (options->clip)
    pixman_region32_intersect(&region, &region, options->clip);

  int rects_len = 0;
  const pixman_box32_t* rects = pixman_region32_rectangles(&region, &rects_len);

  RenderPass::reset_vertex_attributes();
  glUseProgram(shader.id);
  shader.set_projection(pass.width, pass.height);
  glUniform1i(shader.texture, 0);
  glUniform4f(shader.color, 1.0f, 1.0f, 1.0f, alpha);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, texture);
  glEnableVertexAttribArray(shader.pos_attrib);
  glVertexAttribPointer(
    shader.pos_attrib,
    4,
    GL_FLOAT,
    GL_FALSE,
    4 * sizeof(float),
    vertices
  );

  for (int i = 0; i < rects_len; i++) {
    if (!pass.apply_scissor(rects[i]))
      continue;
    glDrawArrays(GL_TRIANGLES, 0, 6);
    glDisable(GL_SCISSOR_TEST);
  }

  glDisableVertexAttribArray(shader.pos_attrib);
  glBindTexture(GL_TEXTURE_2D, 0);
  glUseProgram(0);
  pixman_region32_fini(&region);
  pass.add_damage(damage_box);
}

bool EffectManager::compose(
  RenderPass& pass,
  const EffectGroupItem* items,
  std::size_t count,
  const EffectInstance& effect,
  float scale,
  float rotation,
  double rotation_center_x,
  double rotation_center_y
) {
  if (!items || count == 0 || (!effect.active() && rotation == 0.f))
    return false;

  Renderer* renderer = pass.renderer;

  wlr_box union_box {};
  bool has_box = false;
  const pixman_region32_t* clip = nullptr;
  for (std::size_t i = 0; i < count; ++i) {
    wlr_box dst {};
    const wlr_render_texture_options* texture = items[i].texture;
    const wlr_render_rect_options* rect = items[i].rect;
    if (texture) {
      if (!texture->texture)
        return false;
      Texture* source = wl_container_of(texture->texture, source, base);
      if (source->target != GL_TEXTURE_2D)
        return false;
      wlr_render_texture_options_get_dst_box(texture, &dst);
      if (!clip)
        clip = texture->clip;
    } else if (rect) {
      dst = rect->box;
      if (!clip)
        clip = rect->clip;
    } else {
      continue;
    }
    if (dst.width <= 0 || dst.height <= 0)
      continue;

    if (!has_box) {
      union_box = dst;
      has_box = true;
      continue;
    }
    auto right = std::max(union_box.x + union_box.width, dst.x + dst.width);
    auto bottom = std::max(union_box.y + union_box.height, dst.y + dst.height);
    union_box.x = std::min(union_box.x, dst.x);
    union_box.y = std::min(union_box.y, dst.y);
    union_box.width = right - union_box.x;
    union_box.height = bottom - union_box.y;
  }

  if (!has_box)
    return true;

  auto logical_outset = effect.outset;
  auto scale_outset = [&](int value) {
    if (value <= 0)
      return 0;
    return static_cast<int>(
      std::ceil(static_cast<float>(value) * std::max(scale, 0.0f))
    );
  };
  PaintOutset outset {
    .left = scale_outset(logical_outset.left),
    .top = scale_outset(logical_outset.top),
    .right = scale_outset(logical_outset.right),
    .bottom = scale_outset(logical_outset.bottom),
  };
  wlr_box target_box = outset.apply(union_box);
  if (target_box.width <= 0 || target_box.height <= 0)
    return false;

  GLint max_texture_size = 0;
  glGetIntegerv(GL_MAX_TEXTURE_SIZE, &max_texture_size);
  if (
    max_texture_size > 0
    && (target_box.width > max_texture_size || target_box.height > max_texture_size)
  )
    return false;

  auto current = renderer->egl.make_current();
  if (!current.ok())
    return false;

  auto restore = [&] {
    glBindFramebuffer(GL_FRAMEBUFFER, pass.fbo);
    glViewport(0, 0, pass.width, pass.height);
  };

  auto target_count = effect.active() ? effect.pipeline->passes.size() + 1 : 2;
  target_count = std::max<std::size_t>(target_count, 2);
  for (std::size_t i = 0; i < target_count; ++i) {
    if (!this->ensure_target(
          static_cast<int>(i),
          target_box.width,
          target_box.height
        )) {
      restore();
      return false;
    }
  }
  auto* target0 = &this->targets[0];

  effect_pass_begin(target_box.width, target_box.height, target0->fbo);
  glEnable(GL_BLEND);
  glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);

  bool drew_any = false;
  for (std::size_t i = 0; i < count; ++i) {
    const wlr_render_texture_options* texture = items[i].texture;
    const wlr_render_rect_options* rect = items[i].rect;
    wlr_box dst {};
    if (texture) {
      if (!texture->texture)
        continue;
      if (!renderer->egl
             .wait_timeline(texture->wait_timeline, texture->wait_point))
        continue;
      wlr_render_texture_options_get_dst_box(texture, &dst);
      if (dst.width <= 0 || dst.height <= 0)
        continue;

      Texture* source = wl_container_of(texture->texture, source, base);
      wlr_box relative {
        .x = dst.x - target_box.x,
        .y = dst.y - target_box.y,
        .width = dst.width,
        .height = dst.height,
      };
      draw_effect_copy(
        renderer,
        source,
        texture,
        target_box.width,
        target_box.height,
        relative,
        wlr_render_texture_options_get_alpha(texture)
      );
      drew_any = true;
    } else if (rect) {
      dst = rect->box;
      if (dst.width <= 0 || dst.height <= 0)
        continue;
      wlr_box relative {
        .x = dst.x - target_box.x,
        .y = dst.y - target_box.y,
        .width = dst.width,
        .height = dst.height,
      };
      draw_effect_rect(
        renderer,
        target_box.width,
        target_box.height,
        relative,
        rect->color
      );
      drew_any = true;
    }
  }

  if (!drew_any) {
    glDisable(GL_BLEND);
    restore();
    return true;
  }

  glDisable(GL_BLEND);
  GLuint final_texture = target0->texture;
  if (effect.active()) {
    auto* program = this->get_program(*renderer, effect);
    if (program) {
      GLuint source = target0->texture;
      for (std::size_t i = 0; i < program->passes.size(); ++i) {
        auto& pass_program = program->passes[i];
        auto& effect_pass = effect.pipeline->passes[i];
        auto& destination = this->targets[i + 1];

        std::vector<GLuint> inputs;
        inputs.reserve(effect_pass.inputs.size());
        for (auto& input : effect_pass.inputs) {
          if (input.texture) {
            auto texture = this->get_texture(*renderer, *input.texture);
            inputs.push_back(texture ? texture : target0->texture);
            continue;
          }
          if (input.source == "source") {
            inputs.push_back(target0->texture);
            continue;
          }
          if (input.source == "previous") {
            inputs.push_back(source);
            continue;
          }

          GLuint texture = target0->texture;
          for (std::size_t previous = 0; previous < i; ++previous) {
            if (effect.pipeline->passes[previous].id == input.source) {
              texture = this->targets[previous + 1].texture;
              break;
            }
          }
          inputs.push_back(texture);
        }

        draw_effect_pass(
          renderer,
          pass_program,
          effect_pass,
          effect,
          inputs,
          source,
          destination.fbo,
          target_box.width,
          target_box.height
        );
        source = destination.texture;
      }
      final_texture = source;
    }
  }

  wlr_render_texture_options composite {};
  composite.dst_box = target_box;
  composite.clip = clip;
  composite.blend_mode = WLR_RENDER_BLEND_MODE_PREMULTIPLIED;
  draw_effect_composite(
    pass,
    final_texture,
    target_box,
    &composite,
    rotation,
    rotation_center_x,
    rotation_center_y
  );
  restore();
  return true;
}

bool render_pass_add_group_effect(
  wlr_render_pass* base,
  const EffectGroupItem* items,
  std::size_t count,
  const EffectInstance& effect,
  float scale,
  float rotation,
  double rotation_center_x,
  double rotation_center_y
) {
  auto* pass = RenderPass::try_from(base);
  if (!pass)
    return false;
  return pass->renderer->effects->compose(
    *pass,
    items,
    count,
    effect,
    scale,
    rotation,
    rotation_center_x,
    rotation_center_y
  );
}

bool render_pass_add_texture_group_effect(
  wlr_render_pass* base,
  const wlr_render_texture_options* options,
  std::size_t count,
  const EffectInstance& effect
) {
  if (!options || count == 0)
    return false;
  std::vector<EffectGroupItem> items;
  items.reserve(count);
  for (std::size_t i = 0; i < count; ++i)
    items.push_back(EffectGroupItem { .texture = &options[i] });
  return ::ura::render::raylib::render_pass_add_group_effect(
    base,
    items.data(),
    items.size(),
    effect,
    1.0f
  );
}

bool render_pass_add_texture_effect(
  wlr_render_pass* base,
  const wlr_render_texture_options* options,
  const EffectInstance& effect
) {
  return ::ura::render::raylib::render_pass_add_texture_group_effect(
    base,
    options,
    1,
    effect
  );
}

} // namespace ura::render::raylib
