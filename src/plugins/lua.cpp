#include "ura/plugins/plugins.hpp"

#include "hierro/core/schedule.hpp"
#include "ura/core/lua.hpp"
#include "ura/core/server.hpp"

namespace ura {
namespace {

  UraServer* server_from(const hierro::World& world) {
    const auto* state = world.try_resource<ServerState>();
    return state ? state->server : nullptr;
  }

} // namespace

std::string_view LuaPlugin::name() const {
  return "ura_lua";
}

std::vector<hierro::PluginId> LuaPlugin::requires_plugins() const {
  return {
    hierro::plugin_id<CorePlugin>(),
    hierro::plugin_id<WaylandPlugin>(),
    hierro::plugin_id<HierroRenderPlugin>(),
    hierro::plugin_id<ScenePlugin>(),
    hierro::plugin_id<ShellPlugin>(),
    hierro::plugin_id<SeatPlugin>(),
    hierro::plugin_id<IpcPlugin>(),
  };
}

hierro::Status LuaPlugin::build(hierro::App& app) {
  auto* server = UraServer::get_instance();
  if (!server->runtime)
    return hierro::FailedPrecondition("core plugin must be built first");

  server->lua = Lua::init();
  if (!server->lua)
    return hierro::ResourceExhausted("failed to initialize Lua");

  app.configure_set<UraStartupSet::PrepareLua>(hierro::Stage::Startup);
  app.configure_set<UraStartupSet::ReadyLua>(hierro::Stage::Startup);

  app.add_system(
       hierro::Stage::Startup,
       [](hierro::World& world) -> hierro::Status {
         auto* server = server_from(world);
         if (!server || !server->lua)
           return hierro::NotInitialized("Lua plugin is not initialized");
         RETURN_IF_ERROR(to_hierro_status(server->lua->load_runtime()));
         server->lua->emit_hook("prepare", {});
         return hierro::Ok();
       }
     )
    .in_set<UraStartupSet::PrepareLua>();

  app.add_system(
       hierro::Stage::Startup,
       [](hierro::World& world) -> hierro::Status {
         auto* server = server_from(world);
         if (!server || !server->lua)
           return hierro::NotInitialized("Lua plugin is not initialized");
         server->lua->emit_hook("ready", {});
         return hierro::Ok();
       }
     )
    .in_set<UraStartupSet::ReadyLua>();

  return hierro::Ok();
}

} // namespace ura
