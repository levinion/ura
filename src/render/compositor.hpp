#pragma once

#include "render/plan.hpp"
#include "core/wlr_fwd.hpp"

namespace ura {

bool render_frame(wlr_renderer* renderer, const FramePlan& plan);

// Destroy the cached default-background logo texture owned by `renderer`.
// Call before destroying that renderer; safe to call when no logo was made.
void destroy_logo_texture(wlr_renderer* renderer);

} // namespace ura
