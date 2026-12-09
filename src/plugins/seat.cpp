#include "plugins/plugins.hpp"

#include "core/entity.hpp"
#include "core/wl_callbacks.hpp"
#include "core/runtime_state.hpp"
#include "core/wl_listeners.hpp"
#include "internal/wlr_headers.hpp"
#include "seat/cursor.hpp"
#include "seat/seat.hpp"
#include "seat/text_input.hpp"
#include "seat/keyboard.hpp"
#include "seat/pointer.hpp"
#include "seat/tablet.hpp"
#include "seat/seat_state.hpp"
#include "core/wayland_state.hpp"

namespace ura {

std::string_view SeatPlugin::name() const {
  return "ura_seat";
}

std::vector<hierro::PluginId> SeatPlugin::requires_plugins() const {
  return {
    hierro::plugin_id<WaylandPlugin>(),
    hierro::plugin_id<ScenePlugin>(),
  };
}

hierro::Status SeatPlugin::build(hierro::App& app) {
  auto* wayland = app.world().try_resource<WaylandState>();
  auto* runtime = app.world().try_resource<RuntimeState>();
  if (!wayland || !wayland->display || !wayland->backend || !runtime)
    return hierro::FailedPrecondition("Wayland plugin must be built first");

  auto& state = app.world().ensure_resource<SeatState>();
  app.world().ensure_resource<CursorState>();
  app.world().ensure_resource<TextInputState>();
  state.init();
  auto& callbacks = wl_listeners();

  state.keyboard_shortcuts_inhibit_manager =
    wlr_keyboard_shortcuts_inhibit_v1_create(wayland->display);
  callbacks.register_callback(
    &state.keyboard_shortcuts_inhibit_manager->events.new_inhibitor,
    on_new_keyboard_shortcuts_inhibitor,
    nullptr
  );

  state.relative_pointer_manager =
    wlr_relative_pointer_manager_v1_create(wayland->display);

  state.pointer_constraints =
    wlr_pointer_constraints_v1_create(wayland->display);
  callbacks.register_callback(
    &state.pointer_constraints->events.new_constraint,
    on_pointer_constraints_new_constraint,
    nullptr
  );

  state.tablet_manager = wlr_tablet_v2_create(wayland->display);

  state.virtual_pointer_manager =
    wlr_virtual_pointer_manager_v1_create(wayland->display);
  callbacks.register_callback(
    &state.virtual_pointer_manager->events.new_virtual_pointer,
    on_new_virtual_pointer,
    nullptr
  );

  state.text_input_manager = wlr_text_input_manager_v3_create(wayland->display);
  callbacks.register_callback(
    &state.text_input_manager->events.new_text_input,
    on_new_text_input,
    nullptr
  );

  state.input_method_manager =
    wlr_input_method_manager_v2_create(wayland->display);
  callbacks.register_callback(
    &state.input_method_manager->events.new_input_method,
    on_new_input_method,
    nullptr
  );

  state.virtual_keyboard_manager =
    wlr_virtual_keyboard_manager_v1_create(wayland->display);
  callbacks.register_callback(
    &state.virtual_keyboard_manager->events.new_virtual_keyboard,
    on_new_virtual_keyboard,
    nullptr
  );

  app
    .add_system(
      hierro::Stage::Shutdown,
      [](hierro::World& world) -> hierro::Status {
        if (auto* seat = world.try_resource<SeatState>())
          seat->clear_idle_timeouts();

        std::vector<entt::entity> devices;
        for (auto entity : world.registry().view<Keyboard>())
          devices.push_back(entity);
        for (auto entity : world.registry().view<Pointer>())
          devices.push_back(entity);
        for (auto entity : world.registry().view<Tablet>())
          devices.push_back(entity);
        for (auto entity : devices) {
          wl_listeners().remove(entity_to_userdata(entity));
          if (world.registry().valid(entity))
            world.registry().destroy(entity);
        }

        if (auto* cursor = world.try_resource<CursorState>())
          cursor->destroy();
        if (auto* seat = world.try_resource<SeatState>())
          seat->seat = nullptr;
        return hierro::Ok();
      }
    )
    .named("seat_shutdown")
    .after_system("wayland_destroy_clients");

  return hierro::Ok();
}

} // namespace ura
