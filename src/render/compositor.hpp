#pragma once

#include "render/plan.hpp"
#include "core/wlr_fwd.hpp"

namespace ura {

// Optional CPU-side breakdown for URA_FRAME_TRACE. All values are
// milliseconds wall-clock.
struct FrameTimings {
  // Time spent inside wlr_output_commit_state() (KMS atomic commit).
  double commit_state_ms = 0.0;
};

bool render_frame(
  wlr_renderer* renderer,
  const FramePlan& plan,
  FrameTimings* timings = nullptr
);

bool has_software_cursor(wlr_output* output);

// Destroy the cached default-background logo texture owned by `renderer`.
// Call before destroying that renderer; safe to call when no logo was made.
void destroy_logo_texture(wlr_renderer* renderer);

} // namespace ura
