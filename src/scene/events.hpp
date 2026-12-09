#pragma once

#include <cstdint>

#include <entt/entt.hpp>

#include "util/rect.hpp"
#include "wlr_fwd.hpp"

namespace ura {

struct OutputLayoutChangedEvent {};

// Immediate scene notification. Observers schedule damage and wake outputs
// synchronously so a mutation made from a Wayland callback is never lost.
struct SceneDirtyEvent {};

// A visual-only change (bounds, opacity, effect). It damages the union of the
// old and new rectangles instead of rebuilding every output.
struct VisualBoundsChangedEvent {
  entt::entity entity = entt::null;
  Rect<double> previous;
  Rect<double> current;
};

// Deferred output wake request. The PostUpdate wake system coalesces duplicate
// requests before touching the wlr output frame clock.
struct OutputFrameRequestedEvent {
  entt::entity output = entt::null;
};

// Emitted when a detached close-animation node has finished sampling. The
// cleanup system processes it after the final visual frame was rendered.
struct CloseAnimationFinishedEvent {
  entt::entity entity = entt::null;
};

// Thin notification from a tracked wl_surface commit listener.
struct SurfaceCommittedEvent {
  wlr_surface* surface = nullptr;
};

} // namespace ura
