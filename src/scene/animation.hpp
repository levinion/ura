#pragma once

#include <chrono>
#include <hierro/core/easing.hpp>

namespace ura {

using AnimationClock = std::chrono::steady_clock;
using AnimationTimePoint = AnimationClock::time_point;
using AnimationDuration = AnimationClock::duration;

using EasingCurve = hierro::EasingCurve;

struct AnimationOptions {
  std::chrono::milliseconds duration { 200 };
  EasingCurve easing = EasingCurve::ease_in_out_cubic();
  bool animate_opacity = false;
  float opacity = 1.f;
  bool animate_rotation = false;
  // Radians, around the center of SceneNode.bounds.
  float rotation = 0.f;
};

} // namespace ura
