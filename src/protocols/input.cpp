#include "core/wlr.hpp"
#include "protocols/protocols.hpp"

#include "core/wayland_state.hpp"
#include "internal/wlr_headers.hpp"
#include "plugins/plugins.hpp"
#include "protocols/protocols.hpp"
#include "seat/seat.hpp"

namespace ura {

void on_new_text_input();
void on_new_input_method(wlr_input_method_v2* input_method);
void on_new_virtual_keyboard(wlr_virtual_keyboard_v1* keyboard);
void on_new_keyboard_shortcuts_inhibitor(
  wlr_keyboard_shortcuts_inhibitor_v1* inhibitor
);
void on_pointer_constraints_new_constraint(
  wlr_pointer_constraint_v1* constraint
);
void on_new_virtual_pointer(wlr_virtual_pointer_v1_new_pointer_event* event);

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
  state.keyboard_shortcuts_inhibit_manager =
    wlr_keyboard_shortcuts_inhibit_v1_create(wayland->display);
  state.signals.connect<wlr_keyboard_shortcuts_inhibitor_v1>(
    &state.keyboard_shortcuts_inhibit_manager->events.new_inhibitor,
    [](wlr_keyboard_shortcuts_inhibitor_v1* inhibitor) {
      on_new_keyboard_shortcuts_inhibitor(inhibitor);
    }
  );

  state.relative_pointer_manager =
    wlr_relative_pointer_manager_v1_create(wayland->display);

  state.pointer_constraints =
    wlr_pointer_constraints_v1_create(wayland->display);
  state.signals.connect<wlr_pointer_constraint_v1>(
    &state.pointer_constraints->events.new_constraint,
    [](wlr_pointer_constraint_v1* constraint) {
      on_pointer_constraints_new_constraint(constraint);
    }
  );

  state.tablet_manager = wlr_tablet_v2_create(wayland->display);

  state.virtual_pointer_manager =
    wlr_virtual_pointer_manager_v1_create(wayland->display);
  state.signals.connect<wlr_virtual_pointer_v1_new_pointer_event>(
    &state.virtual_pointer_manager->events.new_virtual_pointer,
    [](wlr_virtual_pointer_v1_new_pointer_event* event) {
      on_new_virtual_pointer(event);
    }
  );

  state.text_input_manager = wlr_text_input_manager_v3_create(wayland->display);
  state.signals.connect(&state.text_input_manager->events.new_text_input, [] {
    on_new_text_input();
  });

  state.input_method_manager =
    wlr_input_method_manager_v2_create(wayland->display);
  state.signals.connect<wlr_input_method_v2>(
    &state.input_method_manager->events.new_input_method,
    [](wlr_input_method_v2* input_method) { on_new_input_method(input_method); }
  );

  state.virtual_keyboard_manager =
    wlr_virtual_keyboard_manager_v1_create(wayland->display);
  state.signals.connect<wlr_virtual_keyboard_v1>(
    &state.virtual_keyboard_manager->events.new_virtual_keyboard,
    [](wlr_virtual_keyboard_v1* keyboard) { on_new_virtual_keyboard(keyboard); }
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
    .named("input_protocols_shutdown")
    .before_system("wayland_destroy_backend");
  return hierro::Ok();
}

} // namespace ura
