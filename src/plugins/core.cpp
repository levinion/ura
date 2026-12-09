#include "ura/plugins/plugins.hpp"

#include <signal.h>
#include <sys/wait.h>

#include "ura/core/log.hpp"
#include "ura/core/runtime.hpp"
#include "ura/core/server.hpp"
#include "ura/render/effect_registry.hpp"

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

std::string_view CorePlugin::name() const {
  return "ura_core";
}

hierro::Status CorePlugin::build(hierro::App& app) {
  setup_signal();

  auto* server = UraServer::get_instance();
  server->logger = UraLogger::init();
  if (!server->logger)
    return hierro::ResourceExhausted("failed to initialize logger");

  server->runtime = UraRuntime::init();
  server->entities = std::make_unique<UraEntityRegistry>();
  server->effects = std::make_unique<EffectRegistry>();

  auto dispatcher = UraDispatcher<128>::init();
  if (!dispatcher)
    return to_hierro_status(dispatcher.error());
  server->dispatcher = std::move(*dispatcher);
  RETURN_IF_ERROR(to_hierro_status(server->dispatcher->init_wakeup()));

  app.insert_resource<ServerState>(ServerState { .server = server });
  app.insert_resource<UraShutdown>(UraShutdown {});
  app.insert_resource<DispatcherResource>(DispatcherResource {
    .dispatcher = server->dispatcher.get() });
  log::info("Ura core plugin initialized");
  return hierro::Ok();
}

UraShutdown::~UraShutdown() {
  if (this->active)
    UraServer::get_instance()->destroy();
}

} // namespace ura
