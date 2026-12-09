#pragma once

#include <entt/entt.hpp>
#include <hierro/core/world.hpp>

#include "render/frame_plan.hpp"

namespace ura {

// Build a candidate frame plan from the immutable RenderScene. Previous-frame
// history and the next frame's history scratch buffers live on the output
// component; no per-output maps are kept by the planner.
FramePlan build_frame_plan(
  const OutputFrameState& output,
  OutputCompositorState& state,
  const RenderScene& scene,
  FramePlan&& reuse = {}
);

// Announce enter/leave and scale to surfaces after a plan has been built, but
// before it is rendered. Protocol associations survive a failed render.
void finish_frame_plan(
  hierro::World& world,
  entt::entity entity,
  const OutputFrameState& output,
  OutputCompositorState& state,
  FramePlan& plan
);

// Promote the candidate history after a successful render (or a clean skip).
void commit_frame_state(
  OutputCompositorState& state,
  const OutputFrameState& output
);

// Discard the candidate frame history and force a full repaint on the next
// build after a transient render failure.
void abort_frame(OutputCompositorState& state);

// Full output reset: sends leave, cancels retry timers and forgets history.
void reset_output_compositor(hierro::World& world, entt::entity entity);
void remove_output_compositor(hierro::World& world, entt::entity entity);

// Remove a destroyed surface from every output's protocol and damage history.
void forget_surface(hierro::World& world, wlr_surface* surface);

void schedule_output_retry(
  hierro::World& world,
  entt::entity entity,
  OutputCompositorState& state
);
void cancel_output_retry(OutputCompositorState& state);

} // namespace ura
