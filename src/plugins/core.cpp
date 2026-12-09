#include "plugins/plugins.hpp"

#include <signal.h>
#include <sys/wait.h>

#include "core/entity.hpp"
#include "core/log.hpp"
#include "core/runtime.hpp"
#include "core/runtime_state.hpp"
#include "core/teardown.hpp"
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

CorePlugin::~CorePlugin() {
  // App destroys plugins before World. Removing the teardown resource here
  // runs the reverse dependency order while every domain resource is alive.
  if (WorldContext::bound()) {
    auto& world = ura::world();
    if (auto* teardown = world.try_resource<UraTeardown>()) {
      teardown->shutdown();
      world.remove_resource<UraTeardown>();
    }
  }
}

std::string_view CorePlugin::name() const {
  return "ura_core";
}

hierro::Status CorePlugin::build(hierro::App& app) {
  setup_signal();

  app.world().ensure_resource<RuntimeState>();
  app.world().ensure_resource<UraEntityRegistry>(app.world());
  app.world().ensure_resource<EffectRegistry>();

  // Fetch the reference only after all Core resources have been inserted; the
  // World resource map may relocate its storage during insertion.
  auto& state = app.world().resource<RuntimeState>();
  state.logger = UraLogger::init();
  if (!state.logger)
    return hierro::ResourceExhausted("failed to initialize logger");

  state.runtime = UraRuntime::init();

  auto dispatcher = UraDispatcher<128>::init();
  if (!dispatcher)
    return to_hierro_status(dispatcher.error());
  state.dispatcher = std::move(*dispatcher);
  RETURN_IF_ERROR(to_hierro_status(state.dispatcher->init_wakeup()));

  app.world().ensure_resource<UraTeardown>(app.world());
  log::info("Ura core plugin initialized");
  return hierro::Ok();
}

} // namespace ura
