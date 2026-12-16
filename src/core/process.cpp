#include "core/process.hpp"

#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <signal.h>
#include <spawn.h>
#include <string>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

#include "core/log.hpp"

extern char** environ;

namespace ura {

namespace {

  std::vector<char*> argv_pointers(std::vector<std::string>& storage) {
    std::vector<char*> result;
    result.reserve(storage.size() + 1);
    for (auto& value : storage) result.push_back(value.data());
    result.push_back(nullptr);
    return result;
  }

  int spawn_and_wait(const std::vector<std::string>& arguments, short flags) {
    if (arguments.empty())
      return 1;
    auto storage = arguments;
    auto argv = argv_pointers(storage);

    const bool serialize_sigchld = !(flags & POSIX_SPAWN_SETSID);
    sigset_t previous_mask {};
    if (serialize_sigchld) {
      sigset_t mask;
      sigemptyset(&mask);
      sigaddset(&mask, SIGCHLD);
      if (sigprocmask(SIG_BLOCK, &mask, &previous_mask) != 0)
        return 1;
    }

    posix_spawnattr_t attributes;
    if (posix_spawnattr_init(&attributes) != 0) {
      if (serialize_sigchld)
        sigprocmask(SIG_SETMASK, &previous_mask, nullptr);
      return 1;
    }

    short spawn_flags = flags;
    if (serialize_sigchld) {
      sigset_t child_mask;
      sigemptyset(&child_mask);
      posix_spawnattr_setsigmask(&attributes, &child_mask);
      spawn_flags |= POSIX_SPAWN_SETSIGMASK;
    }
    if (spawn_flags)
      posix_spawnattr_setflags(&attributes, spawn_flags);

    pid_t pid = 0;
    auto result =
      posix_spawnp(&pid, argv[0], nullptr, &attributes, argv.data(), environ);
    posix_spawnattr_destroy(&attributes);
    if (result != 0) {
      if (serialize_sigchld)
        sigprocmask(SIG_SETMASK, &previous_mask, nullptr);
      return 1;
    }
    if (serialize_sigchld) {
      int status = 0;
      pid_t waited = -1;
      do {
        waited = waitpid(pid, &status, 0);
      } while (waited == -1 && errno == EINTR);
      sigprocmask(SIG_SETMASK, &previous_mask, nullptr);
      if (waited != pid)
        return 1;
      return WIFEXITED(status) ? WEXITSTATUS(status) : 1;
    }
    return 0;
  }

  // A user-level manager is only usable when its private socket accepts
  // connections; INVOCATION_ID alone does not mean anything here because
  // system-level services carry it too.
  bool user_manager_reachable() {
    const auto* runtime = std::getenv("XDG_RUNTIME_DIR");
    if (!runtime || !*runtime)
      return false;
    std::error_code ec;
    auto path = std::filesystem::path(runtime) / "systemd/private";
    if (!std::filesystem::exists(path, ec))
      return false;

    sockaddr_un address {};
    address.sun_family = AF_UNIX;
    auto name = path.string();
    if (name.size() >= sizeof(address.sun_path))
      return false;
    std::memcpy(address.sun_path, name.c_str(), name.size() + 1);

    auto fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    if (fd < 0)
      return false;
    auto result = connect(
      fd,
      reinterpret_cast<sockaddr*>(&address),
      sizeof(address)
    );
    auto reachable = result == 0 || errno == EINPROGRESS || errno == EAGAIN;
    close(fd);
    return reachable;
  }

  bool probe_systemd_run() {
    return spawn_and_wait(
             { "systemd-run",
               "--user",
               "--scope",
               "--collect",
               "--quiet",
               "--",
               "true" },
             0
           )
      == 0;
  }

  // Probe the user manager once; a failing systemd-run may be broken or
  // missing and should be detected before launching user commands through it.
  bool systemd_run_available() {
    static const bool available =
      user_manager_reachable() && probe_systemd_run();
    return available;
  }

} // namespace

bool systemd_user_active() {
  return user_manager_reachable();
}

int spawn_process_sync(const std::vector<std::string>& argv) {
  return spawn_and_wait(argv, 0);
}

int spawn_detached(const std::vector<std::string>& argv) {
  if (argv.empty())
    return 1;
  if (systemd_run_available()) {
    std::vector<std::string> command {
      "systemd-run", "--user", "--scope", "--collect", "--quiet", "--",
    };
    command.insert(command.end(), argv.begin(), argv.end());
    if (spawn_and_wait(command, POSIX_SPAWN_SETSID) == 0)
      return 0;
    log::warn(
      "failed to launch systemd-run --user while spawning '{}'; "
      "falling back to a direct spawn",
      argv.front()
    );
  }
  return spawn_and_wait(argv, POSIX_SPAWN_SETSID);
}

void sync_systemd_environment(
  std::string_view wayland_display,
  std::string_view ura_socket,
  bool remove
) {
  if (!systemd_user_active())
    return;
  if (!wayland_display.empty())
    setenv("WAYLAND_DISPLAY", std::string(wayland_display).c_str(), 1);
  if (!ura_socket.empty())
    setenv("URA_SOCKET", std::string(ura_socket).c_str(), 1);
  if (remove) {
    (void)spawn_process_sync(
      { "systemctl",
        "--user",
        "unset-environment",
        "WAYLAND_DISPLAY",
        "URA_SOCKET" }
    );
    return;
  }
  (void)spawn_process_sync(
    { "systemctl",
      "--user",
      "import-environment",
      "WAYLAND_DISPLAY",
      "URA_SOCKET" }
  );
}

} // namespace ura
