#include "frame/plugin.hpp"
#include "plugins/plugins.hpp"

#include "core/lua.hpp"
#include "core/lua.hpp"
#include "hierro/core/schedule.hpp"

namespace ura {

std::string_view LuaPlugin::name() const {
  return "ura_lua";
}

std::vector<hierro::PluginId> LuaPlugin::requires_plugins() const {
  return {
    hierro::plugin_id<CorePlugin>(),
    hierro::plugin_id<WaylandPlugin>(),
    hierro::plugin_id<HierroRenderPlugin>(),
    hierro::plugin_id<ScenePlugin>(),
    hierro::plugin_id<FramePlugin>(),
    hierro::plugin_id<SeatPlugin>(),
    hierro::plugin_id<OutputProtocolPlugin>(),
    hierro::plugin_id<XdgShellPlugin>(),
    hierro::plugin_id<LayerShellPlugin>(),
    hierro::plugin_id<SessionLockPlugin>(),
    hierro::plugin_id<InputProtocolsPlugin>(),
    hierro::plugin_id<SurfaceExtensionsPlugin>(),
    hierro::plugin_id<IpcPlugin>(),
  };
}

hierro::Status LuaPlugin::build(hierro::App& app) {
  auto& state = app.world().ensure_resource<LuaState>();
  state.lua = Lua::init();
  if (!state.lua)
    return hierro::ResourceExhausted("failed to initialize Lua");

  app.configure_set<StartupSet::PrepareLua>(hierro::Stage::Startup);
  app.configure_set<StartupSet::ReadyLua>(hierro::Stage::Startup);

  app
    .add_system(
      hierro::Stage::Startup,
      [](hierro::World& world) -> hierro::Status {
        auto* state = world.try_resource<LuaState>();
        if (!state || !state->lua)
          return hierro::NotInitialized("Lua plugin is not initialized");
        HIERRO_RETURN_IF_ERROR((state->lua->load_runtime()));
        state->lua->emit_hook("prepare", {});
        return hierro::Ok();
      }
    )
    .in_set<StartupSet::PrepareLua>();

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
    .in_set<StartupSet::ReadyLua>();

  app
    .add_system(
      hierro::Stage::Shutdown,
      [](hierro::World& world) -> hierro::Status {
        if (auto* state = world.try_resource<LuaState>())
          state->lua.reset();
        return hierro::Ok();
      }
    )
    .named("lua_shutdown")
    .after_system("scene_shutdown");

  return hierro::Ok();
}

} // namespace ura
