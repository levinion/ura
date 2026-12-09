#include "ura/render/backend.hpp"

#include "src/render/hierro/internal/renderer.hpp"

#include <cmath>

namespace ura::render {

// Phase 1 deliberately composes the original item list. The render-graph
// effect pipeline is introduced in Phase 2; until then windows, borders and
// subsurfaces keep their unmodified contents while the backend is A/B tested.
// Group rotation (not an effect shader) is still applied to the queued quads.
bool render_pass_add_texture_effect(
  wlr_render_pass* pass,
  const wlr_render_texture_options* options,
  const EffectInstance& effect
) {
  (void)effect;
  if (!pass || !options)
    return false;
  wlr_render_pass_add_texture(pass, options);
  return true;
}

bool render_pass_add_texture_group_effect(
  wlr_render_pass* pass,
  const wlr_render_texture_options* options,
  std::size_t count,
  const EffectInstance& effect
) {
  (void)effect;
  if (!pass || !options)
    return false;
  for (std::size_t i = 0; i < count; i++)
    wlr_render_pass_add_texture(pass, &options[i]);
  return count > 0;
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
  (void)effect;
  (void)scale;
  if (!pass || !items)
    return false;

  auto* hierro_pass = hierro_backend::RenderPass::try_from(pass);
  const std::size_t first = hierro_pass ? hierro_pass->commands.size() : 0;

  for (std::size_t i = 0; i < count; i++) {
    if (items[i].texture) {
      wlr_render_pass_add_texture(pass, items[i].texture);
    } else if (items[i].rect) {
      wlr_render_pass_add_rect(pass, items[i].rect);
    }
  }

  if (hierro_pass && rotation != 0.f) {
    const float c = std::cos(rotation);
    const float s = std::sin(rotation);
    for (std::size_t i = first; i < hierro_pass->commands.size(); i++) {
      auto& command = hierro_pass->commands[i];
      command.instance.transform[0] = static_cast<float>(rotation_center_x);
      command.instance.transform[1] = static_cast<float>(rotation_center_y);
      command.instance.transform[2] = c;
      command.instance.transform[3] = s;
    }
  }
  return count > 0;
}

} // namespace ura::render
