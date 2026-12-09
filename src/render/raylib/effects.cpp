#include "src/render/raylib/internal/renderer.hpp"
#include "ura/core/log.hpp"

#include <cstdlib>

#include "ura/util/rgb.hpp"

namespace ura::render::raylib {

void RenderPass::apply_debug_tint() {
  auto* renderer = this->renderer;
  if (!renderer || !renderer->shaders.rect.valid)
    return;

  const char* value = getenv("URA_RAYLIB_EFFECT_TINT");
  if (!value || !*value)
    return;

  auto rgba = ura::util::hex2rgba(value);
  if (!rgba || (*rgba)[3] <= 0.0f)
    return;

  // Premultiplied full-screen overlay. This reproduces the previous effect
  // shader (tint over the composited frame) with ONE /
  // ONE_MINUS_SRC_ALPHA blending, without going through a vertex batch.
  wlr_render_color color {
    .r = (*rgba)[0] * (*rgba)[3],
    .g = (*rgba)[1] * (*rgba)[3],
    .b = (*rgba)[2] * (*rgba)[3],
    .a = (*rgba)[3],
  };
  wlr_box box {
    .x = 0,
    .y = 0,
    .width = this->width,
    .height = this->height,
  };
  this->draw_rect(box, color, nullptr, false);
  glDisable(GL_BLEND);
  log::debug("Applied raylib tint effect {}", value);
}

} // namespace ura::render::raylib
