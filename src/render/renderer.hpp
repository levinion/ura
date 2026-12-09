#pragma once

#include <cstddef>

#include "core/world_context.hpp"
#include "core/wlr_fwd.hpp"

struct wlr_backend;
struct wlr_render_pass;
struct wlr_render_rect_options;
struct wlr_render_texture_options;
struct wlr_renderer;

extern "C" {

// Creates the hierro Vulkan compositor renderer.
struct wlr_renderer* ura_renderer_create(struct wlr_backend* backend);

struct wlr_renderer* ura_hierro_renderer_create(struct wlr_backend* backend);

} // extern "C"

namespace ura {

struct RenderState {
  wlr_renderer* renderer = nullptr;
  wlr_allocator* allocator = nullptr;
};

inline RenderState& render_state() {
  return resource<RenderState>();
}

} // namespace ura
