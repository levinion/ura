#pragma once

#include "scene/frame_plan.hpp"
#include "wlr_fwd.hpp"

namespace ura {

bool render_frame(wlr_renderer* renderer, const FramePlan& plan);

} // namespace ura
