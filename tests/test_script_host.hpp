#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

#include "script/engine.hpp"
#include "script/host.hpp"

namespace ura::test {

struct WindowClose {
  uint64_t id = 0;
};

struct WindowFocus {
  uint64_t id = 0;
};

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

struct WindowSetRotation {
  uint64_t id = 0;
  double rotation = 0.0;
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

struct WindowSwapOrder {
  uint64_t id_a = 0;
  uint64_t id_b = 0;
};

struct WindowMoveBefore {
  uint64_t id = 0;
  uint64_t target_id = 0;
};

struct WindowAnimateClose {
  uint64_t id = 0;
  int x = 0;
  int y = 0;
  int width = 0;
  int height = 0;
  double duration = 0.0;
  EasingParam easing;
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

struct WindowSetFullscreen {
  uint64_t id = 0;
  bool fullscreen = false;
};

struct WindowSetCornerRadius {
  uint64_t id = 0;
  float radius = 0.f;
};

struct WindowSetBorderColor {
  uint64_t id = 0;
  std::string color;
};

struct WindowBeginMove {
  uint64_t id = 0;
};

struct WindowBeginResize {
  uint64_t id = 0;
};

struct OutputSelectTags {
  uint64_t id = 0;
  std::vector<std::string> tags;
};

struct OutputSetDpms {
  uint64_t id = 0;
  bool enabled = true;
};

struct OutputSetDefaultTags {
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

struct RegisterKeybindTable {
  std::vector<KeybindSpec> keybinds;
};

struct InputSetKeyboard {
  std::optional<int> repeat_rate;
  std::optional<int> repeat_delay;
  std::string layout;
  std::string variant;
  std::string options;
};

struct InputSetPointer {
  std::optional<double> accel_speed;
  std::string accel_profile;
  std::optional<bool> natural_scroll;
};

struct InputSetTouchpad {
  std::optional<bool> tap_to_click;
  std::optional<bool> natural_scroll;
  std::optional<bool> disable_while_typing;
  std::optional<double> accel_speed;
};

struct InputSetFocus {
  std::optional<bool> follow_mouse;
  std::optional<bool> unfocus_on_leave;
  std::optional<int> delay;
};

struct CursorSetTheme {
  std::string name;
  double size = 0.0;
};

struct CursorSetShape {
  std::string name;
};

struct CursorSetVisible {
  bool visible = false;
};

struct EnvSet {
  std::string name;
  std::string value;
};

struct EnvUnset {
  std::string name;
};

struct IdleSetInhibitor {
  bool enabled = false;
};

struct IdleNotifyActivity {};

struct IdleAddTimeout {
  std::string name;
  int64_t timeout_ms = 0;
};

struct IdleRemoveTimeout {
  std::string name;
};

struct IdleClearTimeouts {};

using RecordedAction = std::variant<
  WindowClose,
  WindowFocus,
  WindowMove,
  WindowResize,
  WindowSetOpacity,
  WindowSetGeometry,
  WindowSwapOrder,
  WindowMoveBefore,
  WindowAnimateClose,
  WindowSetRotation,
  OutputSetDpms,
  OutputSetDefaultTags,
  WindowSetZIndex,
  WindowSetTags,
  WindowSetFullscreen,
  WindowSetCornerRadius,
  OutputSelectTags,
  SpawnProcess,
  Notify,
  CompositorQuit,
  CompositorReload,
  RegisterKeybindTable,
  WindowSetBorderColor,
  WindowBeginMove,
  WindowBeginResize,
  InputSetKeyboard,
  InputSetPointer,
  InputSetTouchpad,
  InputSetFocus,
  CursorSetTheme,
  CursorSetShape,
  CursorSetVisible,
  EnvSet,
  EnvUnset,
  IdleSetInhibitor,
  IdleNotifyActivity,
  IdleAddTimeout,
  IdleRemoveTimeout,
  IdleClearTimeouts>;

struct WorldState {
  std::vector<WindowInfo> windows;
  std::vector<OutputInfo> outputs;
  std::optional<uint64_t> focused_window_id;
  std::optional<uint64_t> focused_output_id;
  double cursor_x = 0.0;
  double cursor_y = 0.0;
  bool cursor_visible = true;
  bool idle = false;
};

class TestScriptHost final: public ScriptHost {
public:
  WorldState state;
  std::vector<RecordedAction> actions;
  // Opt-in compositor geometry model: window mutations immediately update the
  // queried layout target, mirroring the live host where window_info_from()
  // reports the authoritative logical target instead of the pre-commit node
  // bounds.
  bool track_layout_target = false;
  std::size_t layout_batch_calls = 0;
  std::vector<std::size_t> layout_batch_sizes;

  void set_state(WorldState next) {
    // Mirror the compositor's authoritative layout order: an existing
    // window keeps its slot across state refreshes, and newly appearing
    // windows are appended in snapshot order.
    std::vector<WindowInfo> ordered;
    ordered.reserve(next.windows.size());
    std::vector<bool> placed(next.windows.size(), false);
    for (const auto& previous : this->state.windows) {
      for (std::size_t i = 0; i < next.windows.size(); ++i) {
        if (placed[i] || next.windows[i].id != previous.id)
          continue;
        ordered.push_back(std::move(next.windows[i]));
        placed[i] = true;
        break;
      }
    }
    for (std::size_t i = 0; i < next.windows.size(); ++i) {
      if (!placed[i])
        ordered.push_back(std::move(next.windows[i]));
    }
    next.windows = std::move(ordered);
    this->state = std::move(next);
  }

  void update_tracked_geometry(
    uint64_t id,
    std::optional<int> x,
    std::optional<int> y,
    std::optional<int> width,
    std::optional<int> height
  ) {
    if (!this->track_layout_target)
      return;
    for (auto& window : this->state.windows) {
      if (window.id != id)
        continue;
      if (x)
        window.x = *x;
      if (y)
        window.y = *y;
      if (width)
        window.width = *width;
      if (height)
        window.height = *height;
      return;
    }
  }

  std::vector<RecordedAction> take_actions() {
    std::vector<RecordedAction> result;
    result.swap(this->actions);
    return result;
  }

  void clear_actions() {
    this->actions.clear();
  }

  std::optional<WindowInfo> window(uint64_t id) const override {
    for (const auto& w : this->state.windows) {
      if (w.id == id)
        return w;
    }
    return std::nullopt;
  }

  std::vector<WindowInfo> windows() const override {
    return this->state.windows;
  }

  std::optional<uint64_t> focused_window_id() const override {
    return this->state.focused_window_id;
  }

  std::optional<OutputInfo> output(uint64_t id) const override {
    for (const auto& o : this->state.outputs) {
      if (o.id == id)
        return o;
    }
    return std::nullopt;
  }

  std::vector<OutputInfo> outputs() const override {
    return this->state.outputs;
  }

  std::optional<uint64_t> focused_output_id() const override {
    return this->state.focused_output_id;
  }

  CursorInfo cursor() const override {
    return CursorInfo {
      .x = this->state.cursor_x,
      .y = this->state.cursor_y,
      .visible = this->state.cursor_visible,
    };
  }

  bool is_idle() const override {
    return this->state.idle;
  }

  void close_window(uint64_t id) override {
    this->actions.emplace_back(WindowClose { id });
  }

  void focus_window(uint64_t id) override {
    this->actions.emplace_back(WindowFocus { id });
  }

  void move_window(
    uint64_t id,
    int x,
    int y,
    const WindowAnimParams& anim
  ) override {
    this->actions.emplace_back(
      WindowMove {
        .id = id,
        .x = x,
        .y = y,
        .duration = anim.duration,
        .easing = anim.easing,
        .from = anim.from,
        .from_opacity = anim.from_opacity,
        .opacity = anim.opacity,
        .rotation = anim.rotation,
      }
    );
    this->update_tracked_geometry(id, x, y, std::nullopt, std::nullopt);
  }

  void resize_window(
    uint64_t id,
    int width,
    int height,
    const WindowAnimParams& anim
  ) override {
    this->actions.emplace_back(
      WindowResize {
        .id = id,
        .width = width,
        .height = height,
        .duration = anim.duration,
        .easing = anim.easing,
        .from = anim.from,
        .from_opacity = anim.from_opacity,
        .opacity = anim.opacity,
        .rotation = anim.rotation,
      }
    );
    this
      ->update_tracked_geometry(id, std::nullopt, std::nullopt, width, height);
  }

  void set_window_geometry(
    uint64_t id,
    int x,
    int y,
    int width,
    int height,
    const WindowAnimParams& anim
  ) override {
    this->actions.emplace_back(
      WindowSetGeometry {
        .id = id,
        .x = x,
        .y = y,
        .width = width,
        .height = height,
        .duration = anim.duration,
        .easing = anim.easing,
        .from = anim.from,
        .from_opacity = anim.from_opacity,
        .opacity = anim.opacity,
        .rotation = anim.rotation,
      }
    );
    this->update_tracked_geometry(id, x, y, width, height);
  }

  bool swap_window_order(uint64_t id_a, uint64_t id_b) override {
    if (id_a == id_b)
      return false;
    std::size_t first = this->state.windows.size();
    std::size_t second = this->state.windows.size();
    for (std::size_t i = 0; i < this->state.windows.size(); ++i) {
      if (this->state.windows[i].id == id_a)
        first = i;
      if (this->state.windows[i].id == id_b)
        second = i;
    }
    if (
      first >= this->state.windows.size()
      || second >= this->state.windows.size()
    )
      return false;
    std::swap(this->state.windows[first], this->state.windows[second]);
    this->actions.emplace_back(WindowSwapOrder { id_a, id_b });
    return true;
  }

  bool move_window_before(uint64_t id, uint64_t target_id) override {
    if (id == target_id)
      return false;
    std::size_t from = this->state.windows.size();
    std::size_t target = this->state.windows.size();
    for (std::size_t i = 0; i < this->state.windows.size(); ++i) {
      if (this->state.windows[i].id == id)
        from = i;
      if (this->state.windows[i].id == target_id)
        target = i;
    }
    if (
      from >= this->state.windows.size()
      || target >= this->state.windows.size()
    )
      return false;
    WindowInfo moved = std::move(this->state.windows[from]);
    this->state.windows.erase(this->state.windows.begin() + from);
    target = this->state.windows.size();
    for (std::size_t i = 0; i < this->state.windows.size(); ++i) {
      if (this->state.windows[i].id == target_id) {
        target = i;
        break;
      }
    }
    this->state.windows.insert(
      this->state.windows.begin() + target,
      std::move(moved)
    );
    this->actions.emplace_back(WindowMoveBefore { id, target_id });
    return true;
  }

  void apply_layout_batch(
    const std::vector<LayoutPlacement>& placements
  ) override {
    this->layout_batch_calls++;
    this->layout_batch_sizes.push_back(placements.size());
    for (const auto& placement : placements) {
      WindowInfo* window = nullptr;
      for (auto& candidate : this->state.windows) {
        if (candidate.id == placement.id) {
          window = &candidate;
          break;
        }
      }
      if (!window)
        continue;
      if (
        window->x == placement.rect.x && window->y == placement.rect.y
        && window->width == placement.rect.width
        && window->height == placement.rect.height
      )
        continue;
      const WindowAnimParams empty {};
      const auto& anim = placement.anim ? *placement.anim : empty;
      this->actions.emplace_back(
        WindowSetGeometry {
          .id = placement.id,
          .x = placement.rect.x,
          .y = placement.rect.y,
          .width = placement.rect.width,
          .height = placement.rect.height,
          .duration = anim.duration,
          .easing = anim.easing,
          .from = anim.from,
          .from_opacity = anim.from_opacity,
          .opacity = anim.opacity,
          .rotation = anim.rotation,
        }
      );
      this->update_tracked_geometry(
        placement.id,
        placement.rect.x,
        placement.rect.y,
        placement.rect.width,
        placement.rect.height
      );
    }
  }

  void animate_window_close(
    uint64_t id,
    int x,
    int y,
    int width,
    int height,
    const WindowAnimParams& anim
  ) override {
    this->actions.emplace_back(
      WindowAnimateClose {
        .id = id,
        .x = x,
        .y = y,
        .width = width,
        .height = height,
        .duration = anim.duration,
        .easing = anim.easing,
        .opacity = anim.opacity,
        .rotation = anim.rotation,
      }
    );
  }

  void set_window_opacity(
    uint64_t id,
    double opacity,
    double duration,
    const EasingParam& easing
  ) override {
    this->actions.emplace_back(
      WindowSetOpacity {
        .id = id,
        .opacity = opacity,
        .duration = duration,
        .easing = easing,
      }
    );
  }

  void set_window_rotation(
    uint64_t id,
    double rotation,
    double duration,
    const EasingParam& easing
  ) override {
    this->actions.emplace_back(
      WindowSetRotation {
        .id = id,
        .rotation = rotation,
        .duration = duration,
        .easing = easing,
      }
    );
  }

  void set_window_z_index(uint64_t id, int z_index) override {
    this->actions.emplace_back(WindowSetZIndex { id, z_index });
  }

  void
  set_window_tags(uint64_t id, const std::vector<std::string>& tags) override {
    this->actions.emplace_back(WindowSetTags { id, tags });
  }

  void set_window_fullscreen(uint64_t id, bool fullscreen) override {
    this->actions.emplace_back(WindowSetFullscreen { id, fullscreen });
  }

  void set_window_corner_radius(uint64_t id, float radius) override {
    this->actions.emplace_back(WindowSetCornerRadius { id, radius });
  }

  void set_window_border_color(uint64_t id, const std::string& color) override {
    this->actions.emplace_back(WindowSetBorderColor { id, color });
  }

  void begin_window_move(uint64_t id) override {
    this->actions.emplace_back(WindowBeginMove { id });
  }

  void begin_window_resize(uint64_t id) override {
    this->actions.emplace_back(WindowBeginResize { id });
  }

  void select_output_tags(
    uint64_t id,
    const std::vector<std::string>& tags
  ) override {
    this->actions.emplace_back(OutputSelectTags { id, tags });
  }

  void set_output_dpms(uint64_t id, bool enabled) override {
    this->actions.emplace_back(OutputSetDpms { id, enabled });
  }

  void set_default_output_tags(const std::vector<std::string>& tags) override {
    this->actions.emplace_back(OutputSetDefaultTags { tags });
  }

  void set_keyboard_config(const KeyboardConfig& config) override {
    this->actions.emplace_back(
      InputSetKeyboard {
        .repeat_rate = config.repeat_rate,
        .repeat_delay = config.repeat_delay,
        .layout = config.layout,
        .variant = config.variant,
        .options = config.options,
      }
    );
  }

  void set_pointer_config(const PointerConfig& config) override {
    this->actions.emplace_back(
      InputSetPointer {
        .accel_speed = config.accel_speed,
        .accel_profile = config.accel_profile,
        .natural_scroll = config.natural_scroll,
      }
    );
  }

  void set_touchpad_config(const TouchpadConfig& config) override {
    this->actions.emplace_back(
      InputSetTouchpad {
        .tap_to_click = config.tap_to_click,
        .natural_scroll = config.natural_scroll,
        .disable_while_typing = config.disable_while_typing,
        .accel_speed = config.accel_speed,
      }
    );
  }

  void set_focus_config(const FocusConfig& config) override {
    this->actions.emplace_back(
      InputSetFocus {
        .follow_mouse = config.follow_mouse,
        .unfocus_on_leave = config.unfocus_on_leave,
        .delay = config.delay,
      }
    );
  }

  void set_cursor_theme(const std::string& name, double size) override {
    this->actions.emplace_back(CursorSetTheme { name, size });
  }

  void set_cursor_shape(const std::string& name) override {
    this->actions.emplace_back(CursorSetShape { name });
  }

  void set_cursor_visible(bool visible) override {
    this->actions.emplace_back(CursorSetVisible { visible });
  }

  void set_idle_inhibitor(bool enabled) override {
    this->actions.emplace_back(IdleSetInhibitor { enabled });
  }

  void notify_idle_activity() override {
    this->actions.emplace_back(IdleNotifyActivity {});
  }

  void add_idle_timeout(const std::string& name, int64_t timeout_ms) override {
    this->actions.emplace_back(IdleAddTimeout { name, timeout_ms });
  }

  void remove_idle_timeout(const std::string& name) override {
    this->actions.emplace_back(IdleRemoveTimeout { name });
  }

  void clear_idle_timeouts() override {
    this->actions.emplace_back(IdleClearTimeouts {});
  }

  void set_env(const std::string& name, const std::string& value) override {
    this->actions.emplace_back(EnvSet { name, value });
  }

  void unset_env(const std::string& name) override {
    this->actions.emplace_back(EnvUnset { name });
  }

  void spawn(const std::vector<std::string>& argv) override {
    this->actions.emplace_back(SpawnProcess { argv });
  }

  void notify(const std::string& summary, const std::string& body) override {
    this->actions.emplace_back(Notify { summary, body });
  }

  void quit() override {
    this->actions.emplace_back(CompositorQuit {});
  }

  void reload() override {
    this->actions.emplace_back(CompositorReload {});
  }

  void replace_keybinds(const std::vector<KeybindSpec>& keybinds) override {
    this->actions.emplace_back(RegisterKeybindTable { keybinds });
  }
};

class TestEngine {
public:
  TestScriptHost host;
  ScriptEngine engine;

  TestEngine() : engine(&this->host) {}

  explicit TestEngine(ScriptOptions options) :
    engine(&this->host, std::move(options)) {}

  void set_state(WorldState state) {
    this->host.set_state(std::move(state));
  }

  void set_state(const std::shared_ptr<const WorldState>& state) {
    if (state)
      this->host.set_state(*state);
  }

  std::optional<std::vector<RecordedAction>> take_actions() {
    auto list = this->host.take_actions();
    if (list.empty())
      return std::nullopt;
    return list;
  }

  void clear_actions() {
    this->host.clear_actions();
  }

  bool has_event_subscribers(std::string_view event) const {
    return this->engine.has_event_subscribers(event);
  }

  hierro::StatusOr<std::string> eval(
    std::string_view code,
    std::chrono::milliseconds timeout = std::chrono::milliseconds(2000)
  ) {
    return this->engine.eval(code, timeout);
  }

  void emit_event(std::string_view event, const glz::generic& data) {
    this->engine.emit_event(event, data);
  }

  hierro::StatusOr<glz::generic>
  run_command(std::string_view name, const glz::generic& args = {}) {
    return this->engine.run_command(name, args);
  }

  hierro::Status load_extension_file(std::string path) {
    return this->engine.load_extension_file(std::move(path));
  }

  hierro::Status
  discover_extensions(const std::vector<std::string>& dirs = {}) {
    return this->engine.discover_extensions(dirs);
  }

  bool has_extensions() const {
    return this->engine.has_extensions();
  }

  hierro::Status reload() {
    return this->engine.reload();
  }

  void tick_timers() {
    this->engine.tick_timers();
  }

  bool wait_until_idle(std::chrono::milliseconds) {
    this->engine.tick_timers();
    return true;
  }

  ScriptStatus status() const {
    return this->engine.status();
  }

  ScriptEngine* raw() {
    return &this->engine;
  }
};

} // namespace ura::test
