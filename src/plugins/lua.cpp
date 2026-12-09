#include "plugins/plugins.hpp"

#include "core/lua.hpp"
#include "core/lua_state.hpp"
#include "hierro/core/schedule.hpp"

namespace ura {

std::string_view LuaPlugin::name() const {
  return "ura_lua";
}

std::vector<hierro::PluginId> LuaPlugin::requires_plugins() const {
  return {
    hierro::plugin_id<CorePlugin>(),         hierro::plugin_id<WaylandPlugin>(),
    hierro::plugin_id<HierroRenderPlugin>(), hierro::plugin_id<ScenePlugin>(),
    hierro::plugin_id<ShellPlugin>(),        hierro::plugin_id<SeatPlugin>(),
    hierro::plugin_id<IpcPlugin>(),
  };
}

hierro::Status LuaPlugin::build(hierro::App& app) {
  auto& state = app.world().ensure_resource<LuaState>();
  state.lua = Lua::init();
  if (!state.lua)
    return hierro::ResourceExhausted("failed to initialize Lua");

  app.configure_set<UraStartupSet::PrepareLua>(hierro::Stage::Startup);
  app.configure_set<UraStartupSet::ReadyLua>(hierro::Stage::Startup);

  app
    .add_system(
      hierro::Stage::Startup,
      [](hierro::World& world) -> hierro::Status {
        auto* state = world.try_resource<LuaState>();
        if (!state || !state->lua)
          return hierro::NotInitialized("Lua plugin is not initialized");
        RETURN_IF_ERROR(to_hierro_status(state->lua->load_runtime()));
        state->lua->emit_hook("prepare", {});
        return hierro::Ok();
      }
    )
    .in_set<UraStartupSet::PrepareLua>();

  app
    .add_system(
      hierro::Stage::Startup,
      [](hierro::World& world) -> hierro::Status {
        auto* state = world.try_resource<LuaState>();
        if (!state || !state->lua)
          return hierro::NotInitialized("Lua plugin is not initialized");
        state->lua->emit_hook("ready", {});
        return hierro::Ok();
      }
    )
    .in_set<UraStartupSet::ReadyLua>();

  return hierro::Ok();
}

} // namespace ura
