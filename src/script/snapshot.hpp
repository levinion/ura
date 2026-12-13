#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace ura {

struct WindowSnapshot {
  uint64_t id = 0;
  std::string app_id;
  std::string title;
  uint64_t output = 0;
  double x = 0;
  double y = 0;
  double width = 0;
  double height = 0;
  bool focused = false;
  bool fullscreen = false;
  bool maximized = false;
  bool mapped = false;
  double opacity = 1.0;
  int64_t pid = 0;
  uint64_t lru = 0;
  double rotation = 0.0;
  std::string border_color = "";
  float corner_radius = 0.f;
  int z_index = 0;
  std::vector<std::string> tags;
};

struct OutputSnapshot {
  uint64_t id = 0;
  std::string name;
  double x = 0;
  double y = 0;
  double width = 0;
  double height = 0;
  double usable_x = 0;
  double usable_y = 0;
  double usable_width = 0;
  double usable_height = 0;
  double scale = 1.0;
  bool focused = false;
  bool dpms = true;
  std::vector<std::string> tags;
};

struct WorldSnapshot {
  std::vector<WindowSnapshot> windows;
  std::vector<OutputSnapshot> outputs;
  std::optional<uint64_t> focused_window_id;
  std::optional<uint64_t> focused_output_id;
  double cursor_x = 0.0;
  double cursor_y = 0.0;
  bool cursor_visible = true;
  bool idle = false;
};

} // namespace ura
