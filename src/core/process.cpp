#include "core/process.hpp"

#include <cerrno>
#include <cstdlib>
#include <filesystem>
#include <spawn.h>
#include <string>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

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
    posix_spawnattr_t attributes;
    posix_spawnattr_init(&attributes);
    if (flags)
      posix_spawnattr_setflags(&attributes, flags);
    pid_t pid = 0;
    auto result =
      posix_spawnp(&pid, argv[0], nullptr, &attributes, argv.data(), environ);
    posix_spawnattr_destroy(&attributes);
    if (result != 0)
      return 1;
    if (!(flags & POSIX_SPAWN_SETSID)) {
      int status = 0;
      while (waitpid(pid, &status, 0) == -1 && errno == EINTR) {}
      return WIFEXITED(status) ? WEXITSTATUS(status) : 1;
    }
    return 0;
  }

} // namespace

bool systemd_user_active() {
  if (
    const auto* invocation = std::getenv("INVOCATION_ID");
    invocation && *invocation
  )
    return true;
  if (
    const auto* runtime = std::getenv("XDG_RUNTIME_DIR"); runtime && *runtime
  ) {
    std::error_code ec;
    return std::filesystem::exists(
      std::filesystem::path(runtime) / "systemd/private",
      ec
    );
  }
  return false;
}

int spawn_process_sync(const std::vector<std::string>& argv) {
  return spawn_and_wait(argv, 0);
}

int spawn_detached(const std::vector<std::string>& argv) {
  if (argv.empty())
    return 1;
  if (systemd_user_active()) {
    std::vector<std::string> command {
      "systemd-run", "--user", "--scope", "--collect", "--quiet", "--",
    };
    command.insert(command.end(), argv.begin(), argv.end());
    return spawn_and_wait(command, POSIX_SPAWN_SETSID);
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
