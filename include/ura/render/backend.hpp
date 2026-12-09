#pragma once

#include <cstddef>

namespace ura {
struct EffectInstance;
}

struct wlr_backend;
struct wlr_render_pass;
struct wlr_render_rect_options;
struct wlr_render_texture_options;
struct wlr_renderer;

extern "C" {

// Creates the compositor renderer selected at build time.
struct wlr_renderer* ura_renderer_create(struct wlr_backend* backend);

#if defined(URA_RENDERER_HIERRO)
struct wlr_renderer* ura_hierro_renderer_create(struct wlr_backend* backend);
#else
struct wlr_renderer* ura_raylib_renderer_create(struct wlr_backend* backend);
#endif

} // extern "C"

namespace ura::render {

// A composited group member. Exactly one of the two pointers is non-null.
// Texture items are sampled with their own wlr_render_texture_options; rect
// items are composited with their own wlr_render_rect_options.
struct EffectGroupItem {
  const wlr_render_texture_options* texture = nullptr;
  const wlr_render_rect_options* rect = nullptr;
};

// Phase 1 backend-neutral effect entry points. The hierro backend draws the
// original items (and applies group rotation) so frames keep rendering while
// effect pipelines are migrated. The raylib backend keeps its existing compose
// implementation.
bool render_pass_add_texture_effect(
  wlr_render_pass* pass,
  const wlr_render_texture_options* options,
  const EffectInstance& effect
);

bool render_pass_add_texture_group_effect(
  wlr_render_pass* pass,
  const wlr_render_texture_options* options,
  std::size_t count,
  const EffectInstance& effect
);

bool render_pass_add_group_effect(
  wlr_render_pass* pass,
  const EffectGroupItem* items,
  std::size_t count,
  const EffectInstance& effect,
  float scale = 1.0f,
  float rotation = 0.0f,
  double rotation_center_x = 0.0,
  double rotation_center_y = 0.0
);

} // namespace ura::render
