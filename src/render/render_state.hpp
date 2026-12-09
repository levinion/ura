#pragma once

#include "core/world_context.hpp"
#include "wlr_fwd.hpp"

namespace ura {

struct RenderState {
  wlr_renderer* renderer = nullptr;
  wlr_allocator* allocator = nullptr;
};

inline RenderState& render_state() {
  return resource<RenderState>();
}

} // namespace ura
