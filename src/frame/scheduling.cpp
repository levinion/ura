#include "frame/scheduling.hpp"

#include <algorithm>
#include <vector>

#include "core/entity.hpp"
#include "core/world_context.hpp"
#include "internal/wlr_headers.hpp"
#include "scene/events.hpp"
#include "frame/scheduler.hpp"
#include "frame/plan.hpp"
#include "view/output.hpp"

namespace ura {

void request_output_frame(hierro::World& world, entt::entity output) {
  auto* out = world.registry().try_get<Output>(output);
  if (!out || !out->handle || !out->handle->enabled)
    return;
  if (
    auto* compositor = world.registry().try_get<OutputCompositorState>(output)
  ) {
    compositor->needs_render = true;
    compositor->damage_dirty = true;
    compositor->scene_dirty = true;
  }
  if (auto* scheduler = world.try_resource<FrameScheduler>())
    scheduler->mark_output_dirty(output);
  world.send_event(OutputFrameRequestedEvent { .output = output });
}

void request_all_output_frames(hierro::World& world, bool invalidate_world) {
  if (invalidate_world) {
    if (auto* scheduler = world.try_resource<FrameScheduler>())
      scheduler->invalidate();
  }
  for (auto entity : world.registry().view<Output>())
    request_output_frame(world, entity);
}

void schedule_surface(hierro::World& world, wlr_surface* surface) {
  if (!surface)
    return;

  bool scheduled = false;
  wlr_surface_output* surface_output;
  wl_list_for_each(surface_output, &surface->current_outputs, link) {
    auto entity = output::find_by_wlr(world, surface_output->output);
    if (entity == entt::null)
      continue;
    request_output_frame(world, entity);
    scheduled = true;
  }

  if (!scheduled) {
    // A newly created surface has no current_outputs until its first frame is
    // presented and enter is sent. Do not lose that first commit.
    auto entity = output::current(world);
    if (entity != entt::null)
      request_output_frame(world, entity);
    else
      request_all_output_frames(world, true);
  }
}

void schedule_visual_change(
  hierro::World& world,
  const Rect<double>& previous,
  const Rect<double>& current
) {
  auto view = world.registry().view<Output>();
  for (auto entity : view) {
    auto geometry = output::logical_geometry(world, entity);
    if (!previous.intersects(geometry) && !current.intersects(geometry))
      continue;
    request_output_frame(world, entity);
  }
}

void wake_outputs(hierro::World& world) {
  output::wake_all(world);
}

void drain_output_frame_requests(hierro::World& world) {
  auto* events =
    world.try_resource<hierro::Events<OutputFrameRequestedEvent>>();
  if (!events)
    return;

  std::vector<entt::entity> pending;
  events->for_each([&](const OutputFrameRequestedEvent& event) {
    if (event.output == entt::null)
      return;
    if (std::ranges::find(pending, event.output) == pending.end())
      pending.push_back(event.output);
  });
  events->clear();

  for (auto entity : pending) {
    auto* out = world.registry().try_get<Output>(entity);
    if (out && out->handle && out->handle->enabled)
      wlr_output_schedule_frame(out->handle);
  }
}

} // namespace ura
