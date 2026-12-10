#pragma once

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <string_view>
#include <vector>
#include <hierro/core/easing.hpp>

namespace ura {

using AnimationClock = std::chrono::steady_clock;
using AnimationTimePoint = AnimationClock::time_point;
using AnimationDuration = AnimationClock::duration;

using EasingCurve = hierro::EasingCurve;

inline EasingCurve easing_from_name(std::string_view name) {
  if (name == "linear")
    return EasingCurve::linear();
  if (name == "in_quad")
    return EasingCurve::ease_in_quad();
  if (name == "out_quad")
    return EasingCurve::ease_out_quad();
  if (name == "in_out_quad")
    return EasingCurve::ease_in_out_quad();
  if (name == "in_cubic")
    return EasingCurve::ease_in_cubic();
  if (name == "out_cubic")
    return EasingCurve::ease_out_cubic();
  if (name == "in_quart")
    return EasingCurve::from_function([](float t) { return t * t * t * t; });
  if (name == "out_quart")
    return EasingCurve::from_function([](float t) {
      const float v = 1.0f - t;
      return 1.0f - v * v * v * v;
    });
  if (name == "in_out_quart")
    return EasingCurve::from_function([](float t) {
      if (t < 0.5f)
        return 8.0f * t * t * t * t;
      const float v = -2.0f * t + 2.0f;
      return 1.0f - v * v * v * v * 0.5f;
    });
  if (name == "in_expo")
    return EasingCurve::from_function([](float t) {
      return t == 0.0f ? 0.0f : std::exp2(10.0f * t - 10.0f);
    });
  if (name == "out_expo")
    return EasingCurve::ease_out_expo();
  if (name == "in_out_expo")
    return EasingCurve::from_function([](float t) {
      if (t == 0.0f)
        return 0.0f;
      if (t == 1.0f)
        return 1.0f;
      return t < 0.5f ? std::exp2(20.0f * t - 10.0f) * 0.5f
                      : (2.0f - std::exp2(-20.0f * t + 10.0f)) * 0.5f;
    });
  if (name == "out_back")
    return EasingCurve::from_function([](float t) {
      constexpr float c1 = 1.70158f;
      constexpr float c3 = c1 + 1.0f;
      const float v = t - 1.0f;
      return 1.0f + c3 * v * v * v + c1 * v * v;
    });
  if (name == "in_out_back")
    return EasingCurve::from_function([](float t) {
      constexpr float c1 = 1.70158f;
      constexpr float c2 = c1 * 1.525f;
      if (t < 0.5f) {
        const float v = 2.0f * t;
        return v * v * ((c2 + 1.0f) * v - c2) * 0.5f;
      }
      const float v = 2.0f * t - 2.0f;
      return (v * v * ((c2 + 1.0f) * v + c2) + 2.0f) * 0.5f;
    });
  return EasingCurve::ease_in_out_cubic();
}

struct AnimationOptions {
  std::chrono::milliseconds duration { 200 };
  EasingCurve easing = easing_from_name("in_out_cubic");
  bool animate_opacity = false;
  float opacity = 1.f;
  bool animate_rotation = false;
  // Radians, around the center of SceneNode.bounds.
  float rotation = 0.f;
};

} // namespace ura
