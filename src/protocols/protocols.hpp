#pragma once

#include <string_view>
#include <vector>

#include <hierro/core/app.hpp>
#include <hierro/core/plugin.hpp>
#include <hierro/core/plugin_group.hpp>

#include "core/world_context.hpp"
#include "wlr_fwd.hpp"

struct wl_listener;

namespace ura {

struct OutputProtocolState {
  wlr_output_manager_v1* output_manager = nullptr;
  wlr_output_power_manager_v1* output_power_manager = nullptr;
};

struct XdgShellProtocolState {
  wlr_xdg_shell* xdg_shell = nullptr;
  wlr_xdg_toplevel_icon_manager_v1* toplevel_icon_manager = nullptr;
  wlr_server_decoration_manager* server_decoration_manager = nullptr;
  wlr_xdg_decoration_manager_v1* decoration_manager = nullptr;
  wlr_xdg_activation_v1* activation = nullptr;
  wlr_foreign_toplevel_manager_v1* foreign_manager = nullptr;
};

struct LayerShellProtocolState {
  wlr_layer_shell_v1* layer_shell = nullptr;
};

struct SessionLockProtocolState {
  wlr_session_lock_manager_v1* session_lock_manager = nullptr;
  wlr_idle_notifier_v1* idle_notifier = nullptr;
  wlr_idle_inhibit_manager_v1* idle_inhibit_manager = nullptr;
};

struct InputProtocolsState {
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
};

inline OutputProtocolState& output_protocol_state() {
  return resource<OutputProtocolState>();
}

inline XdgShellProtocolState& xdg_shell_protocol_state() {
  return resource<XdgShellProtocolState>();
}

inline LayerShellProtocolState& layer_shell_protocol_state() {
  return resource<LayerShellProtocolState>();
}

inline SessionLockProtocolState& session_lock_protocol_state() {
  return resource<SessionLockProtocolState>();
}

inline InputProtocolsState& input_protocols_state() {
  return resource<InputProtocolsState>();
}

class OutputProtocolPlugin final: public hierro::Plugin {
public:
  std::string_view name() const override;
  hierro::Status build(hierro::App& app) override;
  std::vector<hierro::PluginId> requires_plugins() const override;
};

class XdgShellPlugin final: public hierro::Plugin {
public:
  std::string_view name() const override;
  hierro::Status build(hierro::App& app) override;
  std::vector<hierro::PluginId> requires_plugins() const override;
};

class LayerShellPlugin final: public hierro::Plugin {
public:
  std::string_view name() const override;
  hierro::Status build(hierro::App& app) override;
  std::vector<hierro::PluginId> requires_plugins() const override;
};

class SessionLockPlugin final: public hierro::Plugin {
public:
  std::string_view name() const override;
  hierro::Status build(hierro::App& app) override;
  std::vector<hierro::PluginId> requires_plugins() const override;
};

class InputProtocolsPlugin final: public hierro::Plugin {
public:
  std::string_view name() const override;
  hierro::Status build(hierro::App& app) override;
  std::vector<hierro::PluginId> requires_plugins() const override;
};

class SurfaceExtensionsPlugin final: public hierro::Plugin {
public:
  std::string_view name() const override;
  hierro::Status build(hierro::App& app) override;
  std::vector<hierro::PluginId> requires_plugins() const override;
};

class WaylandProtocolsPluginGroup final: public hierro::PluginGroup {
public:
  std::string_view name() const override;
  hierro::PluginGroupBuilder build() const override;
  void append_to(hierro::PluginGroupBuilder& builder) const;
};

// Wayland event callbacks implemented by their owning domain/protocol
// translation units.
// output/callback.cpp
void on_new_output(wl_listener* listener, void* data);
void on_output_frame(wl_listener* listener, void* data);
void on_output_request_state(wl_listener* listener, void* data);
void on_output_damage(wl_listener* listener, void* data);
void on_output_needs_frame(wl_listener* listener, void* data);
void on_output_destroy(wl_listener* listener, void* data);
void on_output_manager_apply(wl_listener* listener, void* data);
void on_output_layout_change(wl_listener* listener, void* data);
void on_output_power_manager_set_mode(wl_listener* listener, void* data);

// seat/callback.cpp
void on_new_input(wl_listener* listener, void* data);

// seat/idle.cpp
void on_new_idle_inhibitor(wl_listener* listener, void* data);
void on_idle_inhibitor_destroy(wl_listener* listener, void* data);

// seat/cursor/callback.cpp
void on_cursor_motion(wl_listener* listener, void* data);
void on_cursor_motion_absolute(wl_listener* listener, void* data);
void on_cursor_button(wl_listener* listener, void* data);
void on_cursor_axis(wl_listener* listener, void* data);
void on_cursor_frame(wl_listener* listener, void* data);
void on_seat_request_cursor(wl_listener* listener, void* data);
void on_seat_request_set_selection(wl_listener* listener, void* data);
void on_cursor_request_set_shape(wl_listener* listener, void* data);
void on_seat_request_set_primary_selection(wl_listener* listener, void* data);
void on_seat_request_start_drag(wl_listener* listener, void* data);
void on_seat_start_drag(wl_listener* listener, void* data);

// seat/pointer/callback.cpp
void on_pointer_constraints_new_constraint(wl_listener* listener, void* data);
void on_pointer_constraints_constraint_set_region(
  wl_listener* listener,
  void* data
);
void on_pointer_constraints_constraint_destroy(
  wl_listener* listener,
  void* data
);
void on_new_virtual_pointer(wl_listener* listener, void* data);

// seat/keyboard/callback.cpp
void on_keyboard_modifiers(wl_listener* listener, void* data);
void on_keyboard_key(wl_listener* listener, void* data);
void on_keyboard_destroy(wl_listener* listener, void* data);
void on_new_virtual_keyboard(wl_listener* listener, void* data);
void on_new_keyboard_shortcuts_inhibitor(wl_listener* listener, void* data);
void on_keyboard_shortcuts_inhibitor_destroy(wl_listener* listener, void* data);

// seat/tablet/callback.cpp
void on_tablet_tip(wl_listener* listener, void* data);
void on_tablet_button(wl_listener* listener, void* data);
void on_tablet_axis(wl_listener* listener, void* data);
void on_tablet_proximity(wl_listener* listener, void* data);
void on_tablet_destroy(wl_listener* listener, void* data);

// view/toplevel/callback.cpp
void on_new_toplevel(wl_listener* listener, void* data);
void on_toplevel_map(wl_listener* listener, void* data);
void on_toplevel_unmap(wl_listener* listener, void* data);
void on_toplevel_commit(wl_listener* listener, void* data);
void on_toplevel_destroy(wl_listener* listener, void* data);
// void on_toplevel_request_move(wl_listener* listener, void* data);
// void on_toplevel_request_resize(wl_listener* listener, void* data);
void on_toplevel_request_maximize(wl_listener* listener, void* data);
void on_toplevel_request_fullscreen(wl_listener* listener, void* data);
void on_toplevel_set_app_id(wl_listener* listener, void* data);
void on_toplevel_set_title(wl_listener* listener, void* data);
void on_toplevel_set_icon(wl_listener* listener, void* data);

// view/toplevel/decoration.cpp
void on_new_toplevel_decoration(wl_listener* listener, void* data);
void on_toplevel_decoration_destroy(wl_listener* listener, void* data);
void on_toplevel_decoration_request_mode(wl_listener* listener, void* data);
void on_new_server_decoration(wl_listener* listener, void* data);
void on_server_decoration_mode(wl_listener* listener, void* data);
void on_server_decoration_destroy(wl_listener* listener, void* data);

// view/toplevel/activation.cpp
void on_activation_request_activate(wl_listener* listener, void* data);

// view/toplevel/foreign.cpp
void on_foreign_toplevel_handle_request_activate(
  wl_listener* listener,
  void* data
);
void on_foreign_toplevel_handle_request_fullscreen(
  wl_listener* listener,
  void* data
);

// view/popup/callback.cpp
void on_new_popup(wl_listener* listener, void* data);
void on_popup_commit(wl_listener* listener, void* data);
void on_popup_destroy(wl_listener* listener, void* data);

// view/layer_shell/callback.cpp
void on_layer_shell_new_surface(wl_listener* listener, void* data);
void on_layer_shell_surface_commit(wl_listener* listener, void* data);
void on_layer_shell_surface_destroy(wl_listener* listener, void* data);
void on_layer_shell_surface_map(wl_listener* listener, void* data);
void on_layer_shell_surface_unmap(wl_listener* listener, void* data);

// view/session_lock/callback.cpp
void on_new_session_lock(wl_listener* listener, void* data);
void on_session_lock_unlock(wl_listener* listener, void* data);
void on_session_lock_destroy(wl_listener* listener, void* data);
void on_session_lock_new_surface(wl_listener* listener, void* data);
void on_session_lock_surface_commit(wl_listener* listener, void* data);
void on_session_lock_surface_destroy(wl_listener* listener, void* data);

// seat/text_input/callback.cpp
void on_new_text_input(wl_listener* listener, void* data);
void on_text_input_enable(wl_listener* listener, void* data);
void on_text_input_disable(wl_listener* listener, void* data);
void on_text_input_commit(wl_listener* listener, void* data);
void on_text_input_destroy(wl_listener* listener, void* data);

void on_new_input_method(wl_listener* listener, void* data);
void on_input_method_destroy(wl_listener* listener, void* data);
void on_input_method_commit(wl_listener* listener, void* data);
void on_input_method_grab_keyboard(wl_listener* listener, void* data);
void on_input_method_grab_keyboard_destroy(wl_listener* listener, void* data);
void on_input_method_new_popup_surface(wl_listener* listener, void* data);
void on_input_method_popup_surface_destroy(wl_listener* listener, void* data);
void on_input_method_popup_surface_map(wl_listener* listener, void* data);
void on_input_method_popup_surface_unmap(wl_listener* listener, void* data);
void on_input_method_popup_surface_commit(wl_listener* listener, void* data);

// view/surface.cpp
void on_new_surface(wl_listener* listener, void* data);
void on_surface_commit(wl_listener* listener, void* data);
void on_surface_destroy(wl_listener* listener, void* data);

// ipc.cpp
void on_ura_ipc_request(wl_listener* listener, void* data);

} // namespace ura
