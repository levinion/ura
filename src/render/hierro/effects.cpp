#include "ura/render/backend.hpp"

#include "src/render/hierro/internal/renderer.hpp"

#include <vector>

namespace ura::render {

namespace {

  bool compose_effect(
    wlr_render_pass* base,
    const EffectGroupItem* items,
    std::size_t count,
    const EffectInstance& effect,
    float scale,
    float rotation,
    double rotation_center_x,
    double rotation_center_y
  ) {
    auto* pass = hierro_backend::RenderPass::try_from(base);
    if (!pass || !pass->renderer || !pass->renderer->effects)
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

  void draw_items(
    wlr_render_pass* pass,
    const EffectGroupItem* items,
    std::size_t count
  ) {
    for (std::size_t i = 0; i < count; i++) {
      if (items[i].texture)
        wlr_render_pass_add_texture(pass, items[i].texture);
      else if (items[i].rect)
        wlr_render_pass_add_rect(pass, items[i].rect);
    }
  }

} // namespace

bool render_pass_add_texture_effect(
  wlr_render_pass* pass,
  const wlr_render_texture_options* options,
  const EffectInstance& effect
) {
  if (!pass || !options)
    return false;
  if (!effect.active()) {
    wlr_render_pass_add_texture(pass, options);
    return true;
  }
  EffectGroupItem item { .texture = options };
  if (compose_effect(pass, &item, 1, effect, 1.f, 0.f, 0.0, 0.0))
    return true;
  wlr_render_pass_add_texture(pass, options);
  return false;
}

bool render_pass_add_texture_group_effect(
  wlr_render_pass* pass,
  const wlr_render_texture_options* options,
  std::size_t count,
  const EffectInstance& effect
) {
  if (!pass || !options)
    return false;
  std::vector<EffectGroupItem> items;
  items.reserve(count);
  for (std::size_t i = 0; i < count; i++)
    items.push_back(EffectGroupItem { .texture = &options[i] });
  if (!effect.active()) {
    draw_items(pass, items.data(), items.size());
    return true;
  }
  if (compose_effect(pass, items.data(), items.size(), effect, 1.f, 0.f, 0.0, 0.0))
    return true;
  draw_items(pass, items.data(), items.size());
  return false;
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
  if (!pass || !items)
    return false;
  if (!effect.active() && rotation == 0.f) {
    draw_items(pass, items, count);
    return true;
  }
  return compose_effect(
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
