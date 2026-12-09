#pragma once

#include "render/frame_plan.hpp"
#include "core/wlr_fwd.hpp"

namespace ura {

bool render_frame(wlr_renderer* renderer, const FramePlan& plan);

} // namespace ura
