#include "core/app.hpp"

#include "view/protocols.hpp"
#include "core/ipc.hpp"
#include "core/app.hpp"
#include "core/wlr.hpp"
#include "core/wlr_headers.hpp"
#include "core/app.hpp"

namespace ura {

std::string_view IpcPlugin::name() const {
  return "ura_ipc";
}

std::vector<hierro::PluginId> IpcPlugin::requires_plugins() const {
  return { hierro::plugin_id<WaylandPlugin>() };
}

hierro::Status IpcPlugin::build(hierro::App& app) {
  auto* wayland = app.world().try_resource<WaylandState>();
  auto* runtime = app.world().try_resource<RuntimeState>();
  if (!wayland || !wayland->display || !runtime)
    return hierro::FailedPrecondition("Wayland plugin must be built first");

  auto& state = app.world().ensure_resource<IpcState>();
  state.ipc = ura_ipc_create(wayland->display);
  if (!state.ipc)
    return hierro::ResourceExhausted("failed to create ura IPC global");
  state.signals.connect<ura_ipc_request_event>(
    &state.ipc->events.request,
    [&world = app.world()](ura_ipc_request_event* event) {
      on_ura_ipc_request(world, event);
    }
  );
  state.signals.connect(wayland->display, [&world = app.world()] {
    auto* state = world.try_resource<IpcState>();
    if (!state)
      return;
    ura_ipc_destroy(state->ipc);
    state->ipc = nullptr;
    state->signals.clear();
  });
  app
    .add_system(
      hierro::Stage::Shutdown,
      [](hierro::World& world) -> hierro::Status {
        if (auto* state = world.try_resource<IpcState>())
          state->ipc = nullptr;
        return hierro::Ok();
      }
    )
    .named("ipc_shutdown")
    .after_system("wayland_destroy_clients");

  return hierro::Ok();
}

} // namespace ura
