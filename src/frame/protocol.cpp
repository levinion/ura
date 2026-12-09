#include "frame/planner.hpp"

#include <algorithm>
#include <optional>
#include <unordered_set>
#include <utility>
#include <vector>

#include "core/world_context.hpp"
#include "core/wayland_state.hpp"
#include "internal/wlr_headers.hpp"
#include "view/output.hpp"
#include "view/surface_tracker.hpp"

namespace ura {

void finish_frame_plan(
  hierro::World& world,
  entt::entity entity,
  const OutputFrameState& output,
  OutputCompositorState& state,
  FramePlan& plan
) {
  auto& registry = world.registry();
  auto* out = registry.try_get<Output>(entity);
  if (!out || !out->handle)
    return;

  struct Candidate {
    entt::entity output;
    wlr_box box;
  };

  std::vector<Candidate> candidates;
  auto outputs = registry.view<Output>();
  for (auto candidate_entity : outputs) {
    auto& candidate = outputs.get<Output>(candidate_entity);
    if (!candidate.handle || !candidate.handle->enabled)
      continue;
    candidates.push_back(
      Candidate {
        .output = candidate_entity,
        .box = output::logical_geometry(world, candidate_entity).to_wlr_box(),
      }
    );
  }

  auto primary_output_for_box = [&](const wlr_box& box) -> entt::entity {
    entt::entity best = entt::null;
    int best_area = 0;
    for (auto& candidate : candidates) {
      wlr_box intersection;
      if (!wlr_box_intersection(&intersection, &box, &candidate.box))
        continue;
      auto area = intersection.width * intersection.height;
      if (best == entt::null || area > best_area) {
        best = candidate.output;
        best_area = area;
      }
    }
    return best;
  };

  std::unordered_set<wlr_surface*> entered_surfaces;
  entered_surfaces.reserve(plan.surfaces.size());

  auto& tracker = world.resource<SurfaceTracker>();
  auto scale = out->handle->scale;
  for (auto& surface : plan.surfaces) {
    surface.primary_output = primary_output_for_box(surface.dst_box) == entity;
    if (!surface.surface)
      continue;

    tracker.track_surface(surface.surface);

    bool newly_entered = !state.entered_surfaces.contains(surface.surface);
    if (newly_entered && out->handle)
      wlr_surface_send_enter(surface.surface, out->handle);

    if (surface.primary_output && out->handle) {
      auto scale_it = state.notified_scales.find(surface.surface);
      if (
        scale_it == state.notified_scales.end() || scale_it->second != scale
      ) {
        tracker.notify_scale(surface.surface, scale);
        state.notified_scales[surface.surface] = scale;
      }
    } else {
      state.notified_scales.erase(surface.surface);
    }

    entered_surfaces.insert(surface.surface);
  }

  if (out->handle) {
    for (auto* surface : state.entered_surfaces) {
      if (entered_surfaces.contains(surface))
        continue;
      wlr_surface_send_leave(surface, out->handle);
      state.notified_scales.erase(surface);
    }
  }
  state.entered_surfaces = std::move(entered_surfaces);
  (void)output;
}

void cancel_output_retry(OutputCompositorState& state) {
  if (state.retry_source) {
    wl_event_source_remove(state.retry_source);
    state.retry_source = nullptr;
  }
  state.retry_failures = 0;
  state.retry_entity = entt::null;
}

namespace {

  int handle_output_retry(void* data) {
    auto* state = static_cast<OutputCompositorState*>(data);
    auto* out = ura::world().registry().try_get<Output>(state->retry_entity);
    if (out && out->handle && out->handle->enabled) {
      state->needs_render = true;
      wlr_output_schedule_frame(out->handle);
    }
    return 0;
  }

} // namespace

void schedule_output_retry(
  hierro::World& world,
  entt::entity entity,
  OutputCompositorState& state
) {
  auto* out = world.registry().try_get<Output>(entity);
  if (!out || !out->handle || !out->handle->enabled)
    return;

  state.retry_entity = entity;
  state.retry_failures = std::min<uint32_t>(state.retry_failures + 1, 5);
  auto delay = std::min<uint32_t>(16u << (state.retry_failures - 1), 250u);

  if (!state.retry_source) {
    auto* display = wayland_state().display;
    if (!display) {
      wlr_output_schedule_frame(out->handle);
      return;
    }
    auto* loop = wl_display_get_event_loop(display);
    state.retry_source =
      wl_event_loop_add_timer(loop, handle_output_retry, &state);
    if (!state.retry_source) {
      wlr_output_schedule_frame(out->handle);
      return;
    }
  }
  wl_event_source_timer_update(state.retry_source, static_cast<int>(delay));
}

void reset_output_compositor(hierro::World& world, entt::entity entity) {
  auto* state = world.registry().try_get<OutputCompositorState>(entity);
  if (!state)
    return;
  auto* out = world.registry().try_get<Output>(entity);
  if (out && out->handle) {
    for (auto* surface : state->entered_surfaces)
      wlr_surface_send_leave(surface, out->handle);
  }
  cancel_output_retry(*state);
  state->initialized = false;
  state->logical_box = {};
  state->scale = 1.f;
  state->transform = WL_OUTPUT_TRANSFORM_NORMAL;
  state->software_cursor = false;
  state->force_full_redraw = true;
  state->damage_dirty = false;
  state->needs_render = false;
  state->entered_surfaces.clear();
  state->notified_scales.clear();
  state->previous_surfaces.clear();
  state->previous_rects.clear();
  state->orphan_damage.clear();
  state->scratch_surfaces.clear();
  state->scratch_rects.clear();
  state->surface_index.clear();
  state->spare_plan = {};
}

void remove_output_compositor(hierro::World& world, entt::entity entity) {
  reset_output_compositor(world, entity);
}

void forget_surface(hierro::World& world, wlr_surface* surface) {
  if (!surface)
    return;
  for (auto [entity, state] :
       world.registry().view<OutputCompositorState>().each()) {
    (void)entity;
    state.entered_surfaces.erase(surface);
    state.notified_scales.erase(surface);
    for (auto& previous : state.previous_surfaces) {
      if (previous.surface == surface)
        state.orphan_damage.push_back(
          previous.effect.outset.apply(previous.dst_box)
        );
    }
    std::erase_if(
      state.previous_surfaces,
      [&](const PreviousSurface& previous) {
        return previous.surface == surface;
      }
    );
  }
}

} // namespace ura
