#include "core/wlr.hpp"
#include "view/protocols.hpp"
#include "core/app.hpp"
#include "core/wlr_headers.hpp"
#include "seat/keyboard.hpp"
#include "seat/pointer.hpp"
#include "seat/text_input.hpp"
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

  auto& world = app.world();
  auto& state = world.ensure_resource<InputProtocolsState>();
  state.world = &world;
  state.keyboard_shortcuts_inhibit_manager =
    wlr_keyboard_shortcuts_inhibit_v1_create(wayland->display);
  state.relative_pointer_manager =
    wlr_relative_pointer_manager_v1_create(wayland->display);

  state.pointer_constraints =
    wlr_pointer_constraints_v1_create(wayland->display);
  state.tablet_manager = wlr_tablet_v2_create(wayland->display);

  state.virtual_pointer_manager =
    wlr_virtual_pointer_manager_v1_create(wayland->display);
  pointer::install_protocols(world, state);

  state.text_input_manager = wlr_text_input_manager_v3_create(wayland->display);

  state.input_method_manager =
    wlr_input_method_manager_v2_create(wayland->display);
  text_input::install_protocols(world, state);

  state.virtual_keyboard_manager =
    wlr_virtual_keyboard_manager_v1_create(wayland->display);
  keyboard::install_protocols(world, state);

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
