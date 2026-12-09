#pragma once

#include <chrono>
#include <optional>
#include <string>
#include <vector>

#include <entt/entt.hpp>
#include <sol/sol.hpp>
#include <hierro/core/world.hpp>

#include "wlr_fwd.hpp"

namespace ura {

class UraClient;
struct Toplevel;

struct SeatState {
  wlr_seat* seat = nullptr;
  bool locked = false;
  bool keyboard_shortcuts_inhibited = false;
  entt::entity logical_focused = entt::null;
  bool idle = false;
  bool idle_inhibited = false;

  wlr_cursor_shape_manager_v1* cursor_shape_manager = nullptr;
  wlr_text_input_manager_v3* text_input_manager = nullptr;
  wlr_input_method_manager_v2* input_method_manager = nullptr;
  wlr_virtual_keyboard_manager_v1* virtual_keyboard_manager = nullptr;
  wlr_keyboard_shortcuts_inhibit_manager_v1*
    keyboard_shortcuts_inhibit_manager = nullptr;
  wlr_relative_pointer_manager_v1* relative_pointer_manager = nullptr;
  wlr_pointer_constraints_v1* pointer_constraints = nullptr;
  wlr_tablet_manager_v2* tablet_manager = nullptr;
  wlr_virtual_pointer_manager_v1* virtual_pointer_manager = nullptr;

  Toplevel* focused_toplevel();
  std::optional<UraClient> focused_client();
  void init();
  void attach_new_input(wlr_input_device* device);
  void unfocus();
  void focus(UraClient client);
  void focus_toplevel(entt::entity toplevel);
  void focus_layer_shell(entt::entity layer_shell);
  void focus_lru();
  void notify_idle_activity();
  void set_idle_inhibitor(bool flag);
  void add_idle_timeout(
    std::string name,
    std::chrono::milliseconds timeout,
    std::optional<sol::protected_function> on_idle = {},
    std::optional<sol::protected_function> on_resume = {}
  );
  void remove_idle_timeout(const std::string& name);
  void clear_idle_timeouts();
  bool is_idle() const;
  uint32_t get_modifiers();
  void update_capability();

  struct IdleTimeout {
    std::string name;
    std::chrono::milliseconds timeout { 0 };
    int timer = -1;
    bool fired = false;
    std::optional<sol::protected_function> on_idle;
    std::optional<sol::protected_function> on_resume;
  };

  std::vector<IdleTimeout> idle_timeouts;
  std::chrono::steady_clock::time_point idle_since;

private:
  void cancel_idle_timers();
  void restart_idle_timers();
  void on_idle_stage(const std::string& name);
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
} // namespace seat

} // namespace ura
