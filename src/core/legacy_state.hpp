#pragma once

#include "render/profiler.hpp"
#include "render/renderer.hpp"
#include "scene/animation_system.hpp"
#include "scene/scene.hpp"
#include "seat/cursor.hpp"
#include "seat/seat.hpp"
#include "seat/text_input.hpp"

namespace ura {

// Temporary compatibility accessors for layers that still need the implicit
// application world. They live outside the domains migrated in this phase so
// those domains can operate on an explicit hierro::World.
inline CursorState& cursor_state() {
  return application_world().resource<CursorState>();
}

inline SeatState& seat_state() {
  return application_world().resource<SeatState>();
}

inline TextInputState& text_input_state() {
  return application_world().resource<TextInputState>();
}

inline FrameProfiler& frame_profiler() {
  return application_world().resource<FrameProfiler>();
}

inline RenderState& render_state() {
  return application_world().resource<RenderState>();
}

inline AnimationSystem& animation_system() {
  return application_world().resource<AnimationSystem>();
}

inline Scene& scene_resource() {
  return application_world().resource<Scene>();
}

} // namespace ura
