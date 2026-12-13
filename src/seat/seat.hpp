#pragma once

#include <chrono>
#include <functional>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>
#include <entt/entt.hpp>
#include <hierro/core/world.hpp>
#include "core/wlr.hpp"
#include "core/wlr_fwd.hpp"

namespace ura {

class Client;
struct Toplevel;

struct SeatState {
  hierro::World* world = nullptr;
  wlr::SignalGroup signals;
  std::unordered_map<wlr_idle_inhibitor_v1*, wlr::SignalGroup> idle_inhibitors;
  wlr_seat* seat = nullptr;
  bool locked = false;
  bool keyboard_shortcuts_inhibited = false;
  entt::entity logical_focused = entt::null;
  bool idle = false;
  bool idle_inhibited = false;

  Toplevel* focused_toplevel();
  std::optional<Client> focused_client();
  void init();
  void attach_new_input(wlr_input_device* device);
  void unfocus();
  void focus(Client client);
  void focus_toplevel(entt::entity toplevel);
  void focus_layer_shell(entt::entity layer_shell);
  void focus_lru(entt::entity preferred_output = entt::null);
  void notify_idle_activity();
  void set_idle_inhibitor(bool flag);
  void add_idle_timeout(
    std::string name,
    std::chrono::milliseconds timeout,
    std::function<void()> on_idle = {},
    std::function<void()> on_resume = {}
  );
  void remove_idle_timeout(const std::string& name);
  void clear_idle_timeouts();
  bool is_idle() const;
  uint32_t get_modifiers();
  void update_capability();

  // Stored input configuration applied to current and future devices.
  int keyboard_repeat_rate = 40;
  int keyboard_repeat_delay = 300;
  bool keyboard_layout_configured = false;
  std::string keyboard_layout;
  std::string keyboard_variant;
  std::string keyboard_options;

  std::optional<double> pointer_accel_speed;
  std::string pointer_accel_profile;
  std::optional<bool> pointer_natural_scroll;

  std::optional<bool> touchpad_tap_to_click;
  std::optional<bool> touchpad_natural_scroll;
  std::optional<bool> touchpad_disable_while_typing;
  std::optional<double> touchpad_accel_speed;

  struct IdleTimeout {
    std::string name;
    std::chrono::milliseconds timeout { 0 };
    wlr::Timer timer;
    bool fired = false;
    std::function<void()> on_idle;
    std::function<void()> on_resume;
  };

  std::vector<IdleTimeout> idle_timeouts;
  std::chrono::steady_clock::time_point idle_since;
  // Last restart_idle_timers() run from notify_idle_activity(); used to
  // throttle timer re-arms on high-frequency input events. Empty means
  // the next activity resets immediately.
  std::chrono::steady_clock::time_point last_idle_timer_reset {};

private:
  void cancel_idle_timers();
  void restart_idle_timers();
  void handle_idle_stage(const std::string& name);
};

namespace seat {
  void init(hierro::World& world);
  void focus_toplevel(hierro::World& world, entt::entity toplevel);
  void focus_layer_shell(hierro::World& world, entt::entity layer_shell);
  void unfocus(hierro::World& world);
  void focus_lru(hierro::World& world);
  void notify_idle_activity(hierro::World& world);
  void set_idle_inhibitor(hierro::World& world, bool flag);
  void remove_idle_timeout(hierro::World& world, const std::string& name);
  void clear_idle_timeouts(hierro::World& world);
  bool is_idle(hierro::World& world);
  uint32_t get_modifiers(hierro::World& world);
  void install_idle_inhibitor(
    hierro::World& world,
    wlr_idle_inhibit_manager_v1* manager
  );
} // namespace seat

} // namespace ura
