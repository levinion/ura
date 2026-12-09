#include "ura/render/backend.hpp"
#include "ura/render/raylib/effect_renderer.hpp"

namespace ura::render {

bool render_pass_add_texture_effect(
  wlr_render_pass* pass,
  const wlr_render_texture_options* options,
  const EffectInstance& effect
) {
  return raylib::render_pass_add_texture_effect(pass, options, effect);
}

bool render_pass_add_texture_group_effect(
  wlr_render_pass* pass,
  const wlr_render_texture_options* options,
  std::size_t count,
  const EffectInstance& effect
) {
  return raylib::render_pass_add_texture_group_effect(
    pass,
    options,
    count,
    effect
  );
}

bool render_pass_add_group_effect(
  wlr_render_pass* pass,
  const EffectGroupItem* items,
  std::size_t count,
  const EffectInstance& effect,
  float scale,
  float rotation,
  double rotation_center_x,
  double rotation_center_y
) {
  return raylib::render_pass_add_group_effect(
    pass,
    items,
    count,
    effect,
    scale,
    rotation,
    rotation_center_x,
    rotation_center_y
  );
}

} // namespace ura::render
