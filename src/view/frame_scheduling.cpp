#include "view/frame_scheduling.hpp"

#include <algorithm>
#include <vector>

#include "core/entity.hpp"
#include "core/world_context.hpp"
#include "scene/events.hpp"
#include "scene/frame_scheduler.hpp"
#include "view/output.hpp"
#include "view/output_registry.hpp"
#include "internal/wlr_headers.hpp"

namespace ura {

void request_output_frame(hierro::World& world, UraOutput* output) {
  if (!output || !output->output || !output->output->enabled)
    return;
  if (auto* scheduler = world.try_resource<UraFrameScheduler>())
    scheduler->mark_output_dirty(output);
  world.send_event(OutputFrameRequestedEvent { .output = output->entity });
}

void request_all_output_frames(hierro::World& world, bool invalidate_world) {
  auto* registry = world.try_resource<OutputRegistry>();
  if (!registry)
    return;
  if (invalidate_world) {
    if (auto* scheduler = world.try_resource<UraFrameScheduler>())
      scheduler->invalidate();
  }
  for (auto& [name, output] : registry->outputs) {
    (void)name;
    request_output_frame(world, output);
  }
}

void schedule_surface(hierro::World& world, wlr_surface* surface) {
  if (!surface)
    return;

  auto* registry = world.try_resource<OutputRegistry>();
  if (!registry)
    return;

  bool scheduled = false;
  wlr_surface_output* surface_output;
  wl_list_for_each(surface_output, &surface->current_outputs, link) {
    auto* output = UraOutput::from(surface_output->output);
    if (!output || !output->output || !output->output->enabled)
      continue;
    request_output_frame(world, output);
    scheduled = true;
  }

  if (!scheduled) {
    // A newly created surface has no current_outputs until its first frame is
    // presented and enter is sent. Do not lose that first commit.
    auto* output = registry->current_output();
    if (output && output->output && output->output->enabled)
      request_output_frame(world, output);
    else
      request_all_output_frames(world, true);
  }
}

void schedule_visual_change(
  hierro::World& world,
  const Rect<double>& previous,
  const Rect<double>& current
) {
  auto* registry = world.try_resource<OutputRegistry>();
  if (!registry)
    return;

  for (auto& [name, output] : registry->outputs) {
    (void)name;
    if (!output->output || !output->output->enabled)
      continue;
    auto geometry = output->logical_geometry();
    if (!previous.intersects(geometry) && !current.intersects(geometry))
      continue;
    request_output_frame(world, output);
  }
}

void wake_outputs(hierro::World& world) {
  if (auto* registry = world.try_resource<OutputRegistry>())
    registry->wake_outputs();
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

  auto& registry = world.registry();
  for (auto entity : pending) {
    if (!registry.valid(entity))
      continue;
    auto* output = entity_registry().output(entity);
    if (output && output->output && output->output->enabled)
      wlr_output_schedule_frame(output->output);
  }
}

} // namespace ura
