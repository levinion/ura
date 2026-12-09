#pragma once

#include "core/world_context.hpp"
#include "wlr_fwd.hpp"

namespace ura {

struct ShellState {
  wlr_xdg_shell* xdg_shell = nullptr;
  wlr_xdg_toplevel_icon_manager_v1* toplevel_icon_manager = nullptr;
  wlr_server_decoration_manager* server_decoration_manager = nullptr;
  wlr_xdg_decoration_manager_v1* decoration_manager = nullptr;
  wlr_layer_shell_v1* layer_shell = nullptr;
  wlr_output_manager_v1* output_manager = nullptr;
  wlr_output_power_manager_v1* output_power_manager = nullptr;
  wlr_idle_notifier_v1* idle_notifier = nullptr;
  wlr_idle_inhibit_manager_v1* idle_inhibit_manager = nullptr;
  wlr_xdg_activation_v1* activation = nullptr;
  wlr_foreign_toplevel_manager_v1* foreign_manager = nullptr;
  wlr_session_lock_manager_v1* session_lock_manager = nullptr;
};

inline ShellState& shell_state() {
  return resource<ShellState>();
}

} // namespace ura
