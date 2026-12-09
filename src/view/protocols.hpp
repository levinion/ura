#pragma once

#include <string_view>
#include <unordered_map>
#include <vector>

#include <hierro/core/app.hpp>
#include <hierro/core/plugin.hpp>
#include <hierro/core/plugin_group.hpp>

#include "core/wlr.hpp"
#include "core/entity.hpp"
#include "core/wlr_fwd.hpp"

namespace ura {

struct OutputProtocolState {
  wlr::SignalGroup signals;
  wlr_output_manager_v1* output_manager = nullptr;
  wlr_output_power_manager_v1* output_power_manager = nullptr;
};

struct XdgShellProtocolState {
  wlr::SignalGroup signals;
  std::unordered_map<wlr_xdg_toplevel_decoration_v1*, wlr::SignalGroup>
    decorations;
  std::unordered_map<wlr_server_decoration*, wlr::SignalGroup>
    server_decorations;
  wlr_xdg_shell* xdg_shell = nullptr;
  wlr_xdg_toplevel_icon_manager_v1* toplevel_icon_manager = nullptr;
  wlr_server_decoration_manager* server_decoration_manager = nullptr;
  wlr_xdg_decoration_manager_v1* decoration_manager = nullptr;
  wlr_xdg_activation_v1* activation = nullptr;
  wlr_foreign_toplevel_manager_v1* foreign_manager = nullptr;
};

struct LayerShellProtocolState {
  wlr::SignalGroup signals;
  wlr_layer_shell_v1* layer_shell = nullptr;
};

struct SessionLockProtocolState {
  wlr::SignalGroup signals;
  wlr_session_lock_manager_v1* session_lock_manager = nullptr;
  wlr_idle_notifier_v1* idle_notifier = nullptr;
  wlr_idle_inhibit_manager_v1* idle_inhibit_manager = nullptr;
};

struct InputProtocolsState {
  wlr::SignalGroup signals;
  std::unordered_map<wlr_keyboard_shortcuts_inhibitor_v1*, wlr::SignalGroup>
    shortcuts_inhibitors;
  std::unordered_map<wlr_pointer_constraint_v1*, wlr::SignalGroup> constraints;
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
  return application_world().resource<OutputProtocolState>();
}

inline XdgShellProtocolState& xdg_shell_protocol_state() {
  return application_world().resource<XdgShellProtocolState>();
}

inline LayerShellProtocolState& layer_shell_protocol_state() {
  return application_world().resource<LayerShellProtocolState>();
}

inline SessionLockProtocolState& session_lock_protocol_state() {
  return application_world().resource<SessionLockProtocolState>();
}

inline InputProtocolsState& input_protocols_state() {
  return application_world().resource<InputProtocolsState>();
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

} // namespace ura
