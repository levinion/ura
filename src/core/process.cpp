#include "core/process.hpp"

#include <cerrno>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <optional>
#include <spawn.h>
#include <string>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <thread>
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

  // `systemd-run --scope` stays in the foreground for the whole lifetime of
  // the command it starts, so a broken user manager only shows up as an early
  // exit. Watch it for a moment and report the exit status instead of letting
  // a detached failure disappear.
  std::optional<int> spawn_probe(
    const std::vector<std::string>& arguments,
    std::chrono::milliseconds grace
  ) {
    auto storage = arguments;
    auto argv = argv_pointers(storage);
    posix_spawnattr_t attributes;
    posix_spawnattr_init(&attributes);
    posix_spawnattr_setflags(&attributes, POSIX_SPAWN_SETSID);
    pid_t pid = 0;
    auto result =
      posix_spawnp(&pid, argv[0], nullptr, &attributes, argv.data(), environ);
    posix_spawnattr_destroy(&attributes);
    if (result != 0)
      return { result };
    const auto deadline = std::chrono::steady_clock::now() + grace;
    while (true) {
      int status = 0;
      auto waited = waitpid(pid, &status, WNOHANG);
      if (waited == pid)
        return { WIFEXITED(status) ? WEXITSTATUS(status) : 1 };
      if (waited < 0 && errno == ECHILD)
        return { 0 };
      if (waited < 0 && errno != EINTR)
        return { 1 };
      if (std::chrono::steady_clock::now() >= deadline)
        return std::nullopt;
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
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
  if (systemd_user_active()) {
    std::vector<std::string> command {
      "systemd-run", "--user", "--scope", "--collect", "--quiet", "--",
    };
    command.insert(command.end(), argv.begin(), argv.end());
    auto status = spawn_probe(command, std::chrono::milliseconds(30));
    if (!status)
      return 0;
    if (*status == 0)
      return 0;
    log::warn(
      "systemd-run --user exited with status {} while spawning '{}'; "
      "falling back to a direct spawn",
      *status,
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
