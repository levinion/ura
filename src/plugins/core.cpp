#include "plugins/plugins.hpp"

#include <signal.h>
#include <sys/wait.h>

#include "core/entity.hpp"
#include "core/wl_listeners.hpp"
#include "core/log.hpp"
#include "core/runtime_state.hpp"
#include "render/effect_registry.hpp"

namespace ura {
namespace {

  void setup_signal() {
    struct sigaction action {};
    action.sa_handler = [](int) {
      while (waitpid(-1, nullptr, WNOHANG) > 0) {}
    };
    sigemptyset(&action.sa_mask);
    action.sa_flags = SA_RESTART | SA_NOCLDSTOP;
    sigaction(SIGCHLD, &action, nullptr);
  }

} // namespace

CorePlugin::~CorePlugin() = default;

std::string_view CorePlugin::name() const {
  return "ura_core";
}

hierro::Status CorePlugin::build(hierro::App& app) {
  setup_signal();

  app.world().ensure_resource<RuntimeState>();
  app.world().ensure_resource<WlListeners>();
  app.world().ensure_resource<EntityRegistry>(app.world());
  app.world().ensure_resource<EffectRegistry>();

  // Fetch the reference only after all Core resources have been inserted; the
  // World resource map may relocate its storage during insertion.
  auto& state = app.world().resource<RuntimeState>();
  auto dispatcher = Dispatcher<128>::init();
  if (!dispatcher)
    return std::unexpected(dispatcher.error());
  state.dispatcher = std::move(*dispatcher);
  HIERRO_RETURN_IF_ERROR((state.dispatcher->init_wakeup()));

  // Keep the C-callback world binding alive for the full App lifetime. The
  // scope is released with the plugin, after every Shutdown system has run.
  this->scope = std::make_unique<WorldScope>(app.world());

  app
    .add_system(
      hierro::Stage::Shutdown,
      [](hierro::World& world) -> hierro::Status {
        if (auto* effects = world.try_resource<EffectRegistry>())
          effects->clear();
        if (auto* entities = world.try_resource<EntityRegistry>())
          entities->clear();
        wl_listeners().remove(nullptr);
        return hierro::Ok();
      }
    )
    .named("core_clear_state")
    .after_system("scene_shutdown")
    .after_system("wayland_reset_workspace");

  app
    .add_system(
      hierro::Stage::Shutdown,
      [](hierro::World& world) -> hierro::Status {
        if (auto* runtime = world.try_resource<RuntimeState>())
          runtime->dispatcher.reset();
        return hierro::Ok();
      }
    )
    .named("core_reset_dispatcher")
    .after_system("wayland_destroy_display");

  log::info("Ura core plugin initialized");
  return hierro::Ok();
}

} // namespace ura
