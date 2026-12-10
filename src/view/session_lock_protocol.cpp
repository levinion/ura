#include "core/wlr.hpp"
#include "view/protocols.hpp"

#include "core/app.hpp"
#include "core/wlr_headers.hpp"
#include "core/app.hpp"
#include "view/protocols.hpp"
#include "seat/seat.hpp"

namespace ura {

void on_new_session_lock(hierro::World& world, wlr_session_lock_v1* lock);
void on_new_idle_inhibitor(
  hierro::World& world,
  wlr_idle_inhibitor_v1* inhibitor
);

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
  state.world = &app.world();
  state.session_lock_manager =
    wlr_session_lock_manager_v1_create(wayland->display);
  state.signals.connect<wlr_session_lock_v1>(
    &state.session_lock_manager->events.new_lock,
    [&world = app.world()](wlr_session_lock_v1* lock) {
      on_new_session_lock(world, lock);
    }
  );

  state.idle_notifier = wlr_idle_notifier_v1_create(wayland->display);
  state.idle_inhibit_manager = wlr_idle_inhibit_v1_create(wayland->display);
  state.signals.connect<wlr_idle_inhibitor_v1>(
    &state.idle_inhibit_manager->events.new_inhibitor,
    [&world = app.world()](wlr_idle_inhibitor_v1* inhibitor) {
      on_new_idle_inhibitor(world, inhibitor);
    }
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
    .named("session_lock_protocol_shutdown")
    .before_system("wayland_destroy_backend");
  return hierro::Ok();
}

} // namespace ura
