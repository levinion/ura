#include <cstdio>
#include <cstdlib>
#include <string>
#include <sys/stat.h>

#include "ura/plugins/plugins.hpp"
#include "ura/core/server.hpp"

#include <hierro/core/app.hpp>

namespace {

class StopPlugin final: public hierro::Plugin {
public:
  std::string_view name() const override {
    return "ura_test_stop";
  }

  std::vector<hierro::PluginId> requires_plugins() const override {
    return { hierro::plugin_id<ura::LuaPlugin>() };
  }

  hierro::Status build(hierro::App& app) override {
    app
      .add_system(
        hierro::Stage::Startup,
        [](hierro::World& world) -> hierro::Status {
          auto* state = world.try_resource<ura::ServerState>();
          if (state && state->server)
            state->server->quit = true;
          return hierro::Ok();
        }
      )
      .after<ura::UraStartupSet::ReadyLua>();
    return hierro::Ok();
  }
};

} // namespace

int main() {
  char home_template[] = "/tmp/ura-plugin-home-XXXXXX";
  if (!mkdtemp(home_template)) {
    fprintf(stderr, "failed to create temporary HOME\n");
    return 1;
  }
  setenv("HOME", home_template, 1);
  std::string config_home = std::string(home_template) + "/.config";
  std::string config_dir = config_home + "/ura";
  (void)mkdir(config_home.c_str(), 0700);
  (void)mkdir(config_dir.c_str(), 0700);
  auto config_file = config_dir + "/init.lua";
  if (FILE* file = fopen(config_file.c_str(), "w")) {
    fputs("return\n", file);
    fclose(file);
  }
  setenv("XDG_CONFIG_HOME", config_home.c_str(), 1);
  setenv("WLR_BACKENDS", "headless", 1);
  setenv("WLR_HEADLESS_OUTPUTS", "1", 1);
  setenv("WLR_LIBINPUT_NO_DEVICES", "1", 1);

  hierro::App app;
  app.add_plugins(ura::UraDefaultPlugins {});
  app.add_plugin<StopPlugin>();

  auto finish_status = app.finish();
  if (!finish_status) {
    fprintf(
      stderr,
      "plugin graph failed: %s: %s\n",
      hierro::to_string(finish_status.error().code),
      finish_status.error().message.c_str()
    );
    ura::UraServer::get_instance()->destroy();
    if (
      finish_status.error().code == hierro::Code::Unsupported
      || finish_status.error().code == hierro::Code::DeviceError
      || finish_status.error().code == hierro::Code::NotFound
    ) {
      return 77;
    }
    return 1;
  }

  auto status = app.run();
  if (!status) {
    fprintf(
      stderr,
      "plugin run failed: %s: %s\n",
      hierro::to_string(status.error().code),
      status.error().message.c_str()
    );
    ura::UraServer::get_instance()->destroy();
    return 1;
  }

  bool ok = app.has_plugin<ura::CorePlugin>()
    && app.has_plugin<ura::WaylandPlugin>()
    && app.has_plugin<ura::HierroRenderPlugin>()
    && app.has_plugin<ura::ScenePlugin>() && app.has_plugin<ura::ShellPlugin>()
    && app.has_plugin<ura::SeatPlugin>() && app.has_plugin<ura::IpcPlugin>()
    && app.has_plugin<ura::LuaPlugin>() && app.has_plugin<StopPlugin>();
  if (!ok) {
    fprintf(stderr, "default plugin set is incomplete\n");
    ura::UraServer::get_instance()->destroy();
    return 1;
  }

  ura::UraServer::get_instance()->destroy();
  return 0;
}
