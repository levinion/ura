#include "scene/frame_planner.hpp"

#include <unordered_set>
#include <vector>

#include "core/world_context.hpp"
#include "internal/wlr_headers.hpp"
#include "view/output.hpp"
#include "view/surface_tracker.hpp"

namespace ura {

void UraFramePlanner::finish_plan(entt::entity output, FramePlan& plan) {
  auto state_it = this->outputs.find(output);
  if (state_it == this->outputs.end())
    return;
  auto& state = state_it->second;
  auto& registry = world().registry();
  auto* out = registry.try_get<Output>(output);
  if (!out || !out->handle)
    return;

  struct Candidate {
    entt::entity output;
    wlr_box box;
  };

  std::vector<Candidate> candidates;
  auto outputs = registry.view<Output>();
  for (auto entity : outputs) {
    auto& candidate = outputs.get<Output>(entity);
    if (!candidate.handle || !candidate.handle->enabled)
      continue;
    candidates.push_back(
      Candidate {
        .output = entity,
        .box = output::logical_geometry(world(), entity).to_wlr_box(),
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

  auto& tracker = world().resource<SurfaceTracker>();
  auto scale = out->handle->scale;
  for (auto& surface : plan.surfaces) {
    surface.primary_output = primary_output_for_box(surface.dst_box) == output;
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
}

void UraFramePlanner::reset_output(entt::entity output) {
  auto it = this->outputs.find(output);
  if (it == this->outputs.end())
    return;
  auto* out = world().registry().try_get<Output>(output);
  if (out && out->handle) {
    for (auto* surface : it->second.entered_surfaces)
      wlr_surface_send_leave(surface, out->handle);
  }
  it->second = OutputState {};
}

void UraFramePlanner::forget_surface(wlr_surface* surface) {
  for (auto& [output, state] : this->outputs) {
    (void)output;
    state.entered_surfaces.erase(surface);
    state.notified_scales.erase(surface);
    for (auto& previous : state.surfaces) {
      if (previous.surface == surface)
        state.orphan_damage.push_back(
          previous.effect.outset.apply(previous.dst_box)
        );
    }
    std::erase_if(state.surfaces, [&](const PreviousSurface& previous) {
      return previous.surface == surface;
    });
  }
}

void UraFramePlanner::remove(entt::entity output) {
  auto it = this->outputs.find(output);
  if (it == this->outputs.end())
    return;
  auto* out = world().registry().try_get<Output>(output);
  if (out && out->handle) {
    for (auto* surface : it->second.entered_surfaces)
      wlr_surface_send_leave(surface, out->handle);
  }
  this->outputs.erase(it);
  this->scratches.erase(output);
}

} // namespace ura
