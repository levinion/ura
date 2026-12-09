#include "ura/plugins/plugins.hpp"

#include <cstdlib>

#include "ura/core/server.hpp"
#include "ura/core/log.hpp"
#include "ura/ext_workspace.hpp"
#include "ura/view/view.hpp"
#include "src/internal/wlr_headers.hpp"

namespace ura {
namespace {

  UraServer* server_from(const hierro::World& world) {
    const auto* state = world.try_resource<ServerState>();
    return state ? state->server : nullptr;
  }

} // namespace

std::string_view WaylandPlugin::name() const {
  return "ura_wayland";
}

std::vector<hierro::PluginId> WaylandPlugin::requires_plugins() const {
  return { hierro::plugin_id<CorePlugin>() };
}

hierro::Status WaylandPlugin::build(hierro::App& app) {
  auto* server = UraServer::get_instance();
  if (!server->runtime)
    return hierro::FailedPrecondition("core plugin must be built first");

  server->display = wl_display_create();
  if (!server->display)
    return hierro::ResourceExhausted("failed to create Wayland display");

  server->ext_workspace = UraExtWorkspace::create(server->display);
  auto* loop = wl_display_get_event_loop(server->display);
  server->backend = wlr_backend_autocreate(loop, &server->session);
  if (!server->backend)
    return hierro::DeviceError("failed to create wlroots backend");

  server->output_layout = wlr_output_layout_create(server->display);

  app.configure_set<UraStartupSet::StartBackend>(hierro::Stage::Startup)
    .after<UraStartupSet::PrepareLua>()
    .before<UraStartupSet::ReadyLua>();

  app.add_system(
       hierro::Stage::Startup,
       [](hierro::World& world) -> hierro::Status {
         auto* server = server_from(world);
         if (!server || !server->display || !server->backend)
           return hierro::NotInitialized("Wayland plugin is not initialized");

         auto* socket = wl_display_add_socket_auto(server->display);
         if (!socket)
           return hierro::IoError("failed to create Wayland socket");
         if (!wlr_backend_start(server->backend))
           return hierro::DeviceError("failed to start wlroots backend");

         setenv("WAYLAND_DISPLAY", socket, true);
         log::info(
           "Running Wayland compositor on WAYLAND_DISPLAY={}",
           socket
         );

         auto* loop = wl_display_get_event_loop(server->display);
         RETURN_IF_ERROR(to_hierro_status(
           server->dispatcher->add_task(
             wl_event_loop_get_fd(loop),
             [server, loop]() {
               if (!server->view)
                 return false;
               server->view->advance_frame_epoch();
               if (wl_event_loop_dispatch(loop, 0) == -1)
                 return false;
               wl_display_flush_clients(server->display);
               return true;
             }
           )
         ));
         return hierro::Ok();
       }
     )
    .in_set<UraStartupSet::StartBackend>();

  app.add_system(
    hierro::Stage::Update,
    [](hierro::World& world) -> hierro::Status {
      auto* server = server_from(world);
      if (!server || !server->dispatcher)
        return hierro::NotInitialized("Wayland plugin is not initialized");

      if (server->quit) {
        world.send_event(hierro::AppExit {});
        return hierro::Ok();
      }
      RETURN_IF_ERROR(to_hierro_status(server->dispatcher->dispatch()));
      if (server->quit)
        world.send_event(hierro::AppExit {});
      return hierro::Ok();
    }
  );

  return hierro::Ok();
}

} // namespace ura
