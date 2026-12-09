#pragma once

#include <memory>

#include <wayland-server-core.h>

#include "core/world_context.hpp"
#include "ext_workspace.hpp"
#include "wlr_fwd.hpp"

namespace ura {

struct WaylandState {
  wl_display* display = nullptr;
  wlr_backend* backend = nullptr;
  wlr_session* session = nullptr;
  wlr_output_layout* output_layout = nullptr;
  std::unique_ptr<UraExtWorkspace> ext_workspace;
};

inline WaylandState& wayland_state() {
  return resource<WaylandState>();
}

} // namespace ura
