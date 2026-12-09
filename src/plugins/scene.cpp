#include "plugins/plugins.hpp"

#include "core/entity.hpp"
#include "view/scene_state.hpp"
#include "view/view.hpp"

namespace ura {

std::string_view ScenePlugin::name() const {
  return "ura_scene";
}

std::vector<hierro::PluginId> ScenePlugin::requires_plugins() const {
  return { hierro::plugin_id<CorePlugin>() };
}

hierro::Status ScenePlugin::build(hierro::App& app) {
  auto* entities = app.world().try_resource<UraEntityRegistry>();
  if (!entities)
    return hierro::FailedPrecondition("core plugin must be built first");

  auto& state = app.world().ensure_resource<SceneState>();
  state.view = UraView::init(*entities);
  if (!state.view)
    return hierro::ResourceExhausted("failed to initialize view");
  return hierro::Ok();
}

} // namespace ura
