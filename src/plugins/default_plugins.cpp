#include "ura/plugins/plugins.hpp"

namespace ura {

std::string_view UraDefaultPlugins::name() const {
  return "ura_default_plugins";
}

hierro::PluginGroupBuilder UraDefaultPlugins::build() const {
  hierro::PluginGroupBuilder builder;
  builder.add<CorePlugin>()
    .add<WaylandPlugin>()
    .add<HierroRenderPlugin>()
    .add<ScenePlugin>()
    .add<ShellPlugin>()
    .add<SeatPlugin>()
    .add<IpcPlugin>()
    .add<LuaPlugin>();
  return builder;
}

} // namespace ura
