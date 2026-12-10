#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <variant>
#include <vector>
#include <glaze/json/generic.hpp>

#include "util/rect.hpp"

namespace ura {

struct WindowClose {
  uint64_t id = 0;
};

struct WindowFocus {
  uint64_t id = 0;
};

using EasingParam =
  std::variant<std::monostate, std::array<float, 4>, std::vector<float>>;

struct WindowMove {
  uint64_t id = 0;
  int x = 0;
  int y = 0;
  double duration = 0.0;
  EasingParam easing;
  std::optional<Rect<int>> from;
  std::optional<double> from_opacity;
  std::optional<double> opacity;
  std::optional<double> rotation;
};

struct WindowResize {
  uint64_t id = 0;
  int width = 0;
  int height = 0;
  double duration = 0.0;
  EasingParam easing;
  std::optional<Rect<int>> from;
  std::optional<double> from_opacity;
  std::optional<double> opacity;
  std::optional<double> rotation;
};

struct WindowSetOpacity {
  uint64_t id = 0;
  double opacity = 1.0;
  double duration = 0.0;
  EasingParam easing;
};

struct WindowSetGeometry {
  uint64_t id = 0;
  int x = 0;
  int y = 0;
  int width = 0;
  int height = 0;
  double duration = 0.0;
  EasingParam easing;
  std::optional<Rect<int>> from;
  std::optional<double> from_opacity;
  std::optional<double> opacity;
  std::optional<double> rotation;
};

struct WindowSetZIndex {
  uint64_t id = 0;
  int z_index = 0;
};

struct WindowSetTags {
  uint64_t id = 0;
  std::vector<std::string> tags;
};

struct WindowSetFloating {
  uint64_t id = 0;
  bool floating = false;
};

struct WindowSetFullscreen {
  uint64_t id = 0;
  bool fullscreen = false;
};

struct OutputSelectTags {
  uint64_t id = 0;
  std::vector<std::string> tags;
};

struct SpawnProcess {
  std::vector<std::string> argv;
};

struct Notify {
  std::string summary;
  std::string body;
};

struct CompositorQuit {};

struct CompositorReload {};

struct KeybindSpec {
  std::string mods;
  std::string key;
  std::string command;
};

struct RegisterKeybindTable {
  std::vector<KeybindSpec> keybinds;
};

struct WindowRuleSpec {
  std::string app_id;
  std::string title;
  std::string output;
  std::vector<std::string> tags;
  std::optional<bool> floating;
  std::optional<bool> fullscreen;
};

struct RegisterRuleTable {
  std::vector<WindowRuleSpec> rules;
};

using CompositorCommand = std::variant<
  WindowClose,
  WindowFocus,
  WindowMove,
  WindowResize,
  WindowSetOpacity,
  WindowSetGeometry,
  WindowSetZIndex,
  WindowSetTags,
  WindowSetFloating,
  WindowSetFullscreen,
  OutputSelectTags,
  SpawnProcess,
  Notify,
  CompositorQuit,
  CompositorReload,
  RegisterKeybindTable,
  RegisterRuleTable>;

} // namespace ura
