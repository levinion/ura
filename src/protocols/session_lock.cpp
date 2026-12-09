#include "core/wl_listeners.hpp"
#include "protocols/protocols.hpp"

#include "core/wayland_state.hpp"
#include "internal/wlr_headers.hpp"
#include "plugins/plugins.hpp"
#include "protocols/callbacks.hpp"
#include "seat/seat.hpp"

namespace ura {

std::string_view SessionLockPlugin::name() const {
  return "ura_protocol_session_lock";
}

std::vector<hierro::PluginId> SessionLockPlugin::requires_plugins() const {
  return {
    hierro::plugin_id<SeatPlugin>(),
    hierro::plugin_id<ScenePlugin>(),
  };
}

hierro::Status SessionLockPlugin::build(hierro::App& app) {
  auto* wayland = app.world().try_resource<WaylandState>();
  if (!wayland || !wayland->display)
    return hierro::FailedPrecondition("Wayland plugin must be built first");

  auto& state = app.world().ensure_resource<SessionLockProtocolState>();
  auto& listeners = wl_listeners();
  state.session_lock_manager =
    wlr_session_lock_manager_v1_create(wayland->display);
  listeners.register_callback(
    &state.session_lock_manager->events.new_lock,
    on_new_session_lock,
    nullptr
  );

  state.idle_notifier = wlr_idle_notifier_v1_create(wayland->display);
  state.idle_inhibit_manager = wlr_idle_inhibit_v1_create(wayland->display);
  listeners.register_callback(
    &state.idle_inhibit_manager->events.new_inhibitor,
    on_new_idle_inhibitor,
    nullptr
  );

  app
    .add_system(
      hierro::Stage::Shutdown,
      [](hierro::World& world) -> hierro::Status {
        if (auto* state = world.try_resource<SessionLockProtocolState>())
          *state = SessionLockProtocolState {};
        return hierro::Ok();
      }
    )
    .named("session_lock_protocol_shutdown");
  return hierro::Ok();
}

} // namespace ura
