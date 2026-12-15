#include "core/app.hpp"

#include <cerrno>
#include <sys/eventfd.h>
#include <unistd.h>
#include <signal.h>
#include <sys/wait.h>
#include "core/entity.hpp"
#include "core/wlr.hpp"
#include "core/log.hpp"

namespace ura {

RuntimeState::~RuntimeState() {
  this->wakeup_source.reset();
  if (this->wakeup_fd != -1) {
    close(this->wakeup_fd);
    this->wakeup_fd = -1;
  }
}

void RuntimeState::wakeup() {
  if (this->wakeup_fd == -1)
    return;
  uint64_t value = 1;
  (void)write(this->wakeup_fd, &value, sizeof(value));
}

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

  app.world().ensure_resource<RuntimeState>();

  // Fetch the reference only after all Core resources have been inserted; the
  // World resource map may relocate its storage during insertion.
  auto& state = app.world().resource<RuntimeState>();
  state.wakeup_fd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
  if (state.wakeup_fd == -1)
    return hierro::IoError("failed to create runtime wakeup eventfd");

  app.configure_set<ShutdownSet::CoreReset>(hierro::Stage::Shutdown)
    .before<ShutdownSet::WaylandClients>();
  app.configure_set<ShutdownSet::WaylandClients>(hierro::Stage::Shutdown)
    .before<ShutdownSet::Protocols>();
  app.configure_set<ShutdownSet::Protocols>(hierro::Stage::Shutdown)
    .before<ShutdownSet::SurfaceExtensions>();
  app.configure_set<ShutdownSet::SurfaceExtensions>(hierro::Stage::Shutdown)
    .before<ShutdownSet::Seat>();
  app.configure_set<ShutdownSet::Seat>(hierro::Stage::Shutdown)
    .before<ShutdownSet::Ipc>();
  app.configure_set<ShutdownSet::Ipc>(hierro::Stage::Shutdown)
    .before<ShutdownSet::Outputs>();
  app.configure_set<ShutdownSet::Outputs>(hierro::Stage::Shutdown)
    .before<ShutdownSet::Script>();
  app.configure_set<ShutdownSet::Script>(hierro::Stage::Shutdown)
    .before<ShutdownSet::Scene>();
  app.configure_set<ShutdownSet::Scene>(hierro::Stage::Shutdown)
    .before<ShutdownSet::Core>();
  app.configure_set<ShutdownSet::Core>(hierro::Stage::Shutdown)
    .before<ShutdownSet::Render>();
  app.configure_set<ShutdownSet::Render>(hierro::Stage::Shutdown)
    .before<ShutdownSet::WaylandBackend>();
  app.configure_set<ShutdownSet::WaylandBackend>(hierro::Stage::Shutdown)
    .before<ShutdownSet::WaylandDisplay>();

  app
    .add_system(
      hierro::Stage::Shutdown,
      [](hierro::World& world) -> hierro::Status { return hierro::Ok(); }
    )
    .named("core_clear_state")
    .in_set<ShutdownSet::Core>();

  app
    .add_system(
      hierro::Stage::Shutdown,
      [](hierro::World& world) -> hierro::Status {
        if (auto* runtime = world.try_resource<RuntimeState>()) {
          runtime->wakeup_source.reset();
          if (runtime->wakeup_fd != -1) {
            close(runtime->wakeup_fd);
            runtime->wakeup_fd = -1;
          }
        }
        return hierro::Ok();
      }
    )
    .named("core_reset_wakeup")
    .in_set<ShutdownSet::CoreReset>();

  log::info("Ura core plugin initialized");
  return hierro::Ok();
}

} // namespace ura
