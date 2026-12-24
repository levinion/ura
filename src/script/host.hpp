#pragma once

#include <array>
#include <cstdint>
#include <cstdlib>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "util/rect.hpp"

namespace ura {

struct WindowInfo {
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

struct OutputInfo {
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

struct CursorInfo {
  double x = 0.0;
  double y = 0.0;
  bool visible = true;
};

using EasingParam =
  std::variant<std::monostate, std::array<float, 4>, std::vector<float>>;

struct WindowAnimParams {
  double duration = 0.0;
  EasingParam easing;
  std::optional<Rect<int>> from;
  std::optional<double> from_opacity;
  std::optional<double> opacity;
  std::optional<double> rotation;
};

struct LayoutPlacement {
  uint64_t id = 0;
  Rect<int> rect {};
  std::optional<WindowAnimParams> anim;
};

struct KeybindSpec {
  std::string mods;
  std::string key;
  std::string command;
  bool repeat = false;
  bool locked = false;
  bool release = false;
};

struct KeyboardConfig {
  std::optional<int> repeat_rate;
  std::optional<int> repeat_delay;
  std::string layout;
  std::string variant;
  std::string options;
};

struct PointerConfig {
  std::optional<double> accel_speed;
  std::string accel_profile;
  std::optional<bool> natural_scroll;
};

struct TouchpadConfig {
  std::optional<bool> tap_to_click;
  std::optional<bool> natural_scroll;
  std::optional<bool> disable_while_typing;
  std::optional<double> accel_speed;
};

struct FocusConfig {
  std::optional<bool> follow_mouse;
  std::optional<bool> unfocus_on_leave;
  std::optional<int> delay;
};

// Synchronous host interface between QuickJS (running on the compositor main
// thread) and compositor state. Every query reads live state without JSON
// serialization; every mutation executes in place.
class ScriptHost {
public:
  virtual ~ScriptHost() = default;

  // Queries
  virtual std::optional<WindowInfo> window(uint64_t id) const {
    (void)id;
    return std::nullopt;
  }
  virtual std::vector<WindowInfo> windows() const { return {}; }
  virtual std::optional<uint64_t> focused_window_id() const {
    return std::nullopt;
  }

  virtual std::optional<OutputInfo> output(uint64_t id) const {
    (void)id;
    return std::nullopt;
  }
  virtual std::vector<OutputInfo> outputs() const { return {}; }
  virtual std::optional<uint64_t> focused_output_id() const {
    return std::nullopt;
  }

  virtual CursorInfo cursor() const { return {}; }
  virtual bool is_idle() const { return false; }

  // Window mutations
  virtual void close_window(uint64_t id) { (void)id; }
  virtual void focus_window(uint64_t id) { (void)id; }
  virtual void
  move_window(uint64_t id, int x, int y, const WindowAnimParams& anim) {
    (void)id;
    (void)x;
    (void)y;
    (void)anim;
  }
  virtual void resize_window(
    uint64_t id,
    int width,
    int height,
    const WindowAnimParams& anim
  ) {
    (void)id;
    (void)width;
    (void)height;
    (void)anim;
  }
  virtual void set_window_geometry(
    uint64_t id,
    int x,
    int y,
    int width,
    int height,
    const WindowAnimParams& anim
  ) {
    (void)id;
    (void)x;
    (void)y;
    (void)width;
    (void)height;
    (void)anim;
  }
  virtual bool swap_window_order(uint64_t id_a, uint64_t id_b) {
    (void)id_a;
    (void)id_b;
    return false;
  }
  virtual bool move_window_before(uint64_t id, uint64_t target_id) {
    (void)id;
    (void)target_id;
    return false;
  }
  virtual void apply_layout_batch(
    const std::vector<LayoutPlacement>& placements
  ) {
    (void)placements;
  }
  virtual void animate_window_close(
    uint64_t id,
    int x,
    int y,
    int width,
    int height,
    const WindowAnimParams& anim
  ) {
    (void)id;
    (void)x;
    (void)y;
    (void)width;
    (void)height;
    (void)anim;
  }
  virtual void set_window_opacity(
    uint64_t id,
    double opacity,
    double duration,
    const EasingParam& easing
  ) {
    (void)id;
    (void)opacity;
    (void)duration;
    (void)easing;
  }
  virtual void set_window_rotation(
    uint64_t id,
    double rotation,
    double duration,
    const EasingParam& easing
  ) {
    (void)id;
    (void)rotation;
    (void)duration;
    (void)easing;
  }
  virtual void set_window_z_index(uint64_t id, int z_index) {
    (void)id;
    (void)z_index;
  }
  virtual void
  set_window_tags(uint64_t id, const std::vector<std::string>& tags) {
    (void)id;
    (void)tags;
  }
  virtual void set_window_fullscreen(uint64_t id, bool fullscreen) {
    (void)id;
    (void)fullscreen;
  }
  virtual void set_window_corner_radius(uint64_t id, float radius) {
    (void)id;
    (void)radius;
  }
  virtual void set_window_border_color(uint64_t id, const std::string& color) {
    (void)id;
    (void)color;
  }
  virtual void begin_window_move(uint64_t id) { (void)id; }
  virtual void begin_window_resize(uint64_t id) { (void)id; }

  // Output mutations
  virtual void
  select_output_tags(uint64_t id, const std::vector<std::string>& tags) {
    (void)id;
    (void)tags;
  }
  virtual void set_output_dpms(uint64_t id, bool enabled) {
    (void)id;
    (void)enabled;
  }
  virtual void set_default_output_tags(const std::vector<std::string>& tags) {
    (void)tags;
  }

  // Input and cursor mutations
  virtual void set_keyboard_config(const KeyboardConfig& config) {
    (void)config;
  }
  virtual void set_pointer_config(const PointerConfig& config) {
    (void)config;
  }
  virtual void set_touchpad_config(const TouchpadConfig& config) {
    (void)config;
  }
  virtual void set_focus_config(const FocusConfig& config) {
    (void)config;
  }
  virtual void set_cursor_theme(const std::string& name, double size) {
    (void)name;
    (void)size;
  }
  virtual void set_cursor_shape(const std::string& name) { (void)name; }
  virtual void set_cursor_visible(bool visible) { (void)visible; }

  // Idle mutations
  virtual void set_idle_inhibitor(bool enabled) { (void)enabled; }
  virtual void notify_idle_activity() {}
  virtual void add_idle_timeout(const std::string& name, int64_t timeout_ms) {
    (void)name;
    (void)timeout_ms;
  }
  virtual void remove_idle_timeout(const std::string& name) { (void)name; }
  virtual void clear_idle_timeouts() {}

  // Environment mutations
  virtual void set_env(const std::string& name, const std::string& value) {
    (void)name;
    (void)value;
  }
  virtual void unset_env(const std::string& name) { (void)name; }

  // Compositor and keybind actions
  virtual void spawn(const std::vector<std::string>& argv) { (void)argv; }
  virtual void notify(const std::string& summary, const std::string& body) {
    (void)summary;
    (void)body;
  }
  virtual void quit() {}
  virtual void reload() {}
  virtual void replace_keybinds(const std::vector<KeybindSpec>& keybinds) {
    (void)keybinds;
  }
};

} // namespace ura
