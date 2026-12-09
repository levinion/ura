#include "plugins/plugins.hpp"

#include <cstdlib>

#include "core/log.hpp"
#include "core/runtime_state.hpp"
#include "ext_workspace.hpp"
#include "internal/wlr_headers.hpp"
#include "view/scene_state.hpp"
#include "wayland_state.hpp"

namespace ura {

std::string_view WaylandPlugin::name() const {
  return "ura_wayland";
}

std::vector<hierro::PluginId> WaylandPlugin::requires_plugins() const {
  return { hierro::plugin_id<CorePlugin>() };
}

hierro::Status WaylandPlugin::build(hierro::App& app) {
  auto& runtime = app.world().resource<RuntimeState>();
  if (!runtime.runtime)
    return hierro::FailedPrecondition("core plugin must be built first");

  auto& state = app.world().ensure_resource<WaylandState>();
  state.display = wl_display_create();
  if (!state.display)
    return hierro::ResourceExhausted("failed to create Wayland display");

  state.ext_workspace = UraExtWorkspace::create(state.display);
  auto* loop = wl_display_get_event_loop(state.display);
  state.backend = wlr_backend_autocreate(loop, &state.session);
  if (!state.backend)
    return hierro::DeviceError("failed to create wlroots backend");

  state.output_layout = wlr_output_layout_create(state.display);

  app.configure_set<UraStartupSet::StartBackend>(hierro::Stage::Startup)
    .after<UraStartupSet::PrepareLua>()
    .before<UraStartupSet::ReadyLua>();

  app
    .add_system(
      hierro::Stage::Startup,
      [](hierro::World& world) -> hierro::Status {
        auto* wayland = world.try_resource<WaylandState>();
        auto* runtime = world.try_resource<RuntimeState>();
        auto* scene = world.try_resource<SceneState>();
        if (
          !wayland || !wayland->display || !wayland->backend || !runtime
          || !runtime->dispatcher || !scene
        )
          return hierro::NotInitialized("Wayland plugin is not initialized");

        auto* socket = wl_display_add_socket_auto(wayland->display);
        if (!socket)
          return hierro::IoError("failed to create Wayland socket");
        if (!wlr_backend_start(wayland->backend))
          return hierro::DeviceError("failed to start wlroots backend");

        setenv("WAYLAND_DISPLAY", socket, true);
        log::info("Running Wayland compositor on WAYLAND_DISPLAY={}", socket);

        auto* loop = wl_display_get_event_loop(wayland->display);
        auto* dispatch_state = wayland;
        auto* dispatch_scene = scene;
        RETURN_IF_ERROR(to_hierro_status(runtime->dispatcher->add_task(
          wl_event_loop_get_fd(loop),
          [dispatch_state, dispatch_scene, loop]() {
            if (!dispatch_scene->view)
              return false;
            dispatch_scene->view->advance_frame_epoch();
            if (wl_event_loop_dispatch(loop, 0) == -1)
              return false;
            wl_display_flush_clients(dispatch_state->display);
            return true;
          }
        )));
        return hierro::Ok();
      }
    )
    .in_set<UraStartupSet::StartBackend>();

  app.add_system(
    hierro::Stage::Update,
    [](hierro::World& world) -> hierro::Status {
      auto* runtime = world.try_resource<RuntimeState>();
      if (!runtime || !runtime->dispatcher)
        return hierro::NotInitialized("Wayland plugin is not initialized");

      if (runtime->quit) {
        world.send_event(hierro::AppExit {});
        return hierro::Ok();
      }
      RETURN_IF_ERROR(to_hierro_status(runtime->dispatcher->dispatch()));
      if (runtime->quit)
        world.send_event(hierro::AppExit {});
      return hierro::Ok();
    }
  );

  return hierro::Ok();
}

} // namespace ura
