#include "core/wl_listeners.hpp"
#include "protocols/protocols.hpp"

#include "core/wayland_state.hpp"
#include "internal/wlr_headers.hpp"
#include "plugins/plugins.hpp"
#include "protocols/callbacks.hpp"
#include "seat/seat.hpp"

namespace ura {

std::string_view InputProtocolsPlugin::name() const {
  return "ura_protocol_input";
}

std::vector<hierro::PluginId> InputProtocolsPlugin::requires_plugins() const {
  return { hierro::plugin_id<SeatPlugin>() };
}

hierro::Status InputProtocolsPlugin::build(hierro::App& app) {
  auto* wayland = app.world().try_resource<WaylandState>();
  if (!wayland || !wayland->display)
    return hierro::FailedPrecondition("Wayland plugin must be built first");

  auto& state = app.world().ensure_resource<InputProtocolsState>();
  auto& listeners = wl_listeners();

  state.keyboard_shortcuts_inhibit_manager =
    wlr_keyboard_shortcuts_inhibit_v1_create(wayland->display);
  listeners.register_callback(
    &state.keyboard_shortcuts_inhibit_manager->events.new_inhibitor,
    on_new_keyboard_shortcuts_inhibitor,
    nullptr
  );

  state.relative_pointer_manager =
    wlr_relative_pointer_manager_v1_create(wayland->display);

  state.pointer_constraints =
    wlr_pointer_constraints_v1_create(wayland->display);
  listeners.register_callback(
    &state.pointer_constraints->events.new_constraint,
    on_pointer_constraints_new_constraint,
    nullptr
  );

  state.tablet_manager = wlr_tablet_v2_create(wayland->display);

  state.virtual_pointer_manager =
    wlr_virtual_pointer_manager_v1_create(wayland->display);
  listeners.register_callback(
    &state.virtual_pointer_manager->events.new_virtual_pointer,
    on_new_virtual_pointer,
    nullptr
  );

  state.text_input_manager = wlr_text_input_manager_v3_create(wayland->display);
  listeners.register_callback(
    &state.text_input_manager->events.new_text_input,
    on_new_text_input,
    nullptr
  );

  state.input_method_manager =
    wlr_input_method_manager_v2_create(wayland->display);
  listeners.register_callback(
    &state.input_method_manager->events.new_input_method,
    on_new_input_method,
    nullptr
  );

  state.virtual_keyboard_manager =
    wlr_virtual_keyboard_manager_v1_create(wayland->display);
  listeners.register_callback(
    &state.virtual_keyboard_manager->events.new_virtual_keyboard,
    on_new_virtual_keyboard,
    nullptr
  );

  app
    .add_system(
      hierro::Stage::Shutdown,
      [](hierro::World& world) -> hierro::Status {
        if (auto* state = world.try_resource<InputProtocolsState>())
          *state = InputProtocolsState {};
        return hierro::Ok();
      }
    )
    .named("input_protocols_shutdown");
  return hierro::Ok();
}

} // namespace ura
