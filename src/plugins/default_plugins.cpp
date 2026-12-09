#include "plugins/plugins.hpp"

#include <cstdlib>
#include <string_view>

#include <hierro/core/log.hpp>

#include "frame/plugin.hpp"

namespace ura {

std::string_view DefaultPlugins::name() const {
  return "ura_default_plugins";
}

hierro::PluginGroupBuilder DefaultPlugins::build() const {
  hierro::LogConfig log_config;
  if (auto* env = std::getenv("URA_LOG")) {
    std::string_view level = env;
    if (level == "trace")
      log_config.default_level = hierro::LogLevel::Trace;
    else if (level == "debug")
      log_config.default_level = hierro::LogLevel::Debug;
    else if (level == "warn")
      log_config.default_level = hierro::LogLevel::Warn;
    else if (level == "error")
      log_config.default_level = hierro::LogLevel::Error;
    else if (level == "silent" || level == "off")
      log_config.default_level = hierro::LogLevel::Off;
    else
      log_config.default_level = hierro::LogLevel::Info;
  }

  hierro::PluginGroupBuilder builder;
  builder.add<hierro::LogPlugin>(log_config)
    .add<CorePlugin>()
    .add<WaylandPlugin>()
    .add<HierroRenderPlugin>()
    .add<ScenePlugin>()
    .add<FramePlugin>()
    .add<SeatPlugin>();
  WaylandProtocolsPluginGroup {}.append_to(builder);
  builder.add<IpcPlugin>().add<LuaPlugin>();
  return builder;
}

} // namespace ura
