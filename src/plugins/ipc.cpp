#include "plugins/plugins.hpp"

#include "core/callback.hpp"
#include "core/runtime.hpp"
#include "core/server.hpp"
#include "internal/wlr_headers.hpp"

namespace ura {

std::string_view IpcPlugin::name() const {
  return "ura_ipc";
}

std::vector<hierro::PluginId> IpcPlugin::requires_plugins() const {
  return { hierro::plugin_id<WaylandPlugin>() };
}

hierro::Status IpcPlugin::build(hierro::App& app) {
  (void)app;
  auto* server = UraServer::get_instance();
  if (!server->display || !server->runtime)
    return hierro::FailedPrecondition("Wayland plugin must be built first");

  server->ipc = ura_ipc_create(server->display);
  if (!server->ipc)
    return hierro::ResourceExhausted("failed to create ura IPC global");
  server->runtime->register_callback(
    &server->ipc->events.request,
    on_ura_ipc_request,
    nullptr
  );
  return hierro::Ok();
}

} // namespace ura
