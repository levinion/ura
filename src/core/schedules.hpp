#pragma once

namespace ura {

// Explicit labels for schedules that sit between hierro's built-in stages.
struct WaylandDispatch {};

struct FrameExtract {};

struct FrameRender {};

struct WaylandFlush {};

} // namespace ura
