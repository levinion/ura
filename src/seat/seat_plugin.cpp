#include "core/app.hpp"

#include "core/entity.hpp"
#include "view/protocols.hpp"
#include "core/app.hpp"
#include "core/wlr_headers.hpp"
#include "seat/cursor.hpp"
#include "seat/seat.hpp"
#include "seat/text_input.hpp"
#include "seat/keyboard.hpp"
#include "seat/pointer.hpp"
#include "seat/tablet.hpp"
#include "seat/seat.hpp"
#include "core/app.hpp"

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
  state.world = &app.world();
  app.world().ensure_resource<InputProtocolsState>();
  auto& cursor = app.world().ensure_resource<CursorState>();
  cursor.world = &app.world();
  auto& text_input = app.world().ensure_resource<TextInputState>();
  text_input.world = &app.world();
  state.init();

  app
    .add_system(
      hierro::Stage::Shutdown,
      [](hierro::World& world) -> hierro::Status {
        if (auto* seat = world.try_resource<SeatState>()) {
          seat->clear_idle_timeouts();
          seat->signals.clear();
          seat->idle_inhibitors.clear();
        }
        if (auto* text_input = world.try_resource<TextInputState>()) {
          text_input->signals.clear();
          text_input->text_input_signals.clear();
          text_input->input_method_signals.clear();
          text_input->keyboard_grabs.clear();
          for (auto* popup : text_input->popups) delete popup;
          text_input->popups.clear();
          text_input->text_inputs.clear();
          text_input->input_method = nullptr;
        }
        std::vector<entt::entity> devices;
        for (auto entity : world.registry().view<Keyboard>())
          devices.push_back(entity);
        for (auto entity : world.registry().view<Pointer>())
          devices.push_back(entity);
        for (auto entity : world.registry().view<Tablet>())
          devices.push_back(entity);
        for (auto entity : devices) {
          if (world.registry().valid(entity))
            world.despawn(entity);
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
