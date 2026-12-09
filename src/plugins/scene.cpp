#include "plugins/plugins.hpp"

#include "core/server.hpp"
#include "view/view.hpp"

namespace ura {

std::string_view ScenePlugin::name() const {
  return "ura_scene";
}

std::vector<hierro::PluginId> ScenePlugin::requires_plugins() const {
  return { hierro::plugin_id<CorePlugin>() };
}

hierro::Status ScenePlugin::build(hierro::App& app) {
  (void)app;
  auto* server = UraServer::get_instance();
  if (!server->entities)
    return hierro::FailedPrecondition("core plugin must be built first");
  server->view = UraView::init(*server->entities);
  if (!server->view)
    return hierro::ResourceExhausted("failed to initialize view");
  return hierro::Ok();
}

} // namespace ura
