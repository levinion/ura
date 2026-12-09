#pragma once

#include "render/plan.hpp"
#include "core/wlr_fwd.hpp"

namespace ura {

bool render_frame(wlr_renderer* renderer, const FramePlan& plan);

} // namespace ura
