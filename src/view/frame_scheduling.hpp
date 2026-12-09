#pragma once

#include <entt/entt.hpp>
#include <hierro/core/world.hpp>

#include "util/rect.hpp"
#include "wlr_fwd.hpp"

namespace ura {

class UraOutput;

void request_output_frame(hierro::World& world, UraOutput* output);
void request_all_output_frames(hierro::World& world, bool invalidate_world);
void schedule_surface(hierro::World& world, wlr_surface* surface);
void schedule_visual_change(
  hierro::World& world,
  const Rect<double>& previous,
  const Rect<double>& current
);
void wake_outputs(hierro::World& world);
void drain_output_frame_requests(hierro::World& world);

} // namespace ura
