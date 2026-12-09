#pragma once

#include <algorithm>
#include <chrono>
#include <cmath>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "scene/animation_system.hpp"
#include "util/flexible.hpp"
#include "util/rect.hpp"
#include "util/tag.hpp"

namespace ura::api::detail {

inline flexible::object rect_table(const Rect<int>& rect) {
  auto table = flexible::create_table();
  table.set("x", rect.x);
  table.set("y", rect.y);
  table.set("width", rect.width);
  table.set("height", rect.height);
  return table;
}

inline EasingCurve easing_curve(const flexible::object& value) {
  if (value.valid() && value.is<std::string>())
    return EasingCurve::from_name(value.as<std::string>());

  if (value.valid() && value.is<sol::table>()) {
    auto table = value.as<sol::table>();
    std::vector<float> samples;
    samples.reserve(EasingCurve::sample_count);
    for (int i = 1; i <= static_cast<int>(EasingCurve::sample_count); ++i) {
      auto sample = table.get<std::optional<float>>(i);
      if (!sample)
        break;
      samples.push_back(*sample);
    }
    if (!samples.empty())
      return EasingCurve::from_samples(samples);
  }

  return EasingCurve::from_name("in_out_cubic");
}

inline float
table_number(const sol::table& table, std::string_view key, float fallback) {
  auto value = table.get<std::optional<float>>(std::string(key));
  return value.value_or(fallback);
}

inline AnimationOptions animation_options(
  double duration,
  const flexible::object& easing,
  bool animate_opacity = false,
  float opacity = 1.f
) {
  AnimationOptions options;
  auto milliseconds = std::llround(std::max(0.0, duration));
  options.duration = std::chrono::milliseconds(milliseconds);
  options.easing = easing_curve(easing);
  options.animate_opacity = animate_opacity;
  options.opacity = opacity;
  return options;
}

inline std::vector<Tag> parse_tags(const std::vector<std::string>& values) {
  std::set<Tag, TagLess> unique;
  for (auto& value : values) {
    if (auto tag = Tag::parse_or_default(value))
      unique.insert(std::move(*tag));
  }
  return { unique.begin(), unique.end() };
}

inline flexible::object tag_table(const std::vector<Tag>& tags) {
  auto table = flexible::create_table();
  for (auto& tag : tags) table.add(tag.name());
  return table;
}

} // namespace ura::api::detail
