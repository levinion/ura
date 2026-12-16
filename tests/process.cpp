#include "core/process.hpp"

#include <cerrno>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <signal.h>
#include <string>
#include <string_view>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <vector>

namespace {

std::filesystem::path make_temp_dir(std::string_view suffix) {
  std::error_code ec;
  auto base = std::filesystem::temp_directory_path(ec);
  if (ec)
    return {};
  auto path = base
    / ("ura-process-test-" + std::to_string(getpid()) + "-"
       + std::string(suffix));
  std::filesystem::remove_all(path, ec);
  ec.clear();
  if (!std::filesystem::create_directories(path, ec) || ec)
    return {};
  return path;
}

class TempDir {
public:
  explicit TempDir(std::string_view suffix) : path_(make_temp_dir(suffix)) {}

  ~TempDir() {
    if (this->path_.empty())
      return;
    std::error_code ec;
    std::filesystem::remove_all(this->path_, ec);
  }

  TempDir(const TempDir&) = delete;
  TempDir& operator=(const TempDir&) = delete;

  bool valid() const {
    return !this->path_.empty();
  }

  const std::filesystem::path& path() const {
    return this->path_;
  }

private:
  std::filesystem::path path_;
};

class FakeUserManager {
public:
  ~FakeUserManager() {
    if (this->fd_ >= 0)
      close(this->fd_);
  }

  bool setup(const std::filesystem::path& runtime_dir) {
    auto systemd_dir = runtime_dir / "systemd";
    std::error_code ec;
    std::filesystem::create_directories(systemd_dir, ec);
    if (ec)
      return false;
    auto socket_path = systemd_dir / "private";
    this->fd_ = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (this->fd_ < 0)
      return false;
    sockaddr_un address {};
    address.sun_family = AF_UNIX;
    auto name = socket_path.string();
    if (name.size() >= sizeof(address.sun_path))
      return false;
    std::memcpy(address.sun_path, name.c_str(), name.size() + 1);
    if (
      bind(this->fd_, reinterpret_cast<sockaddr*>(&address), sizeof(address))
      != 0
    )
      return false;
    return listen(this->fd_, 4) == 0;
  }

private:
  int fd_ = -1;
};

bool write_script(const std::filesystem::path& path, std::string_view content) {
  std::ofstream file(path, std::ios::binary | std::ios::trunc);
  if (!file)
    return false;
  file.write(content.data(), static_cast<std::streamsize>(content.size()));
  file.close();
  if (!file)
    return false;
  return chmod(path.c_str(), 0755) == 0;
}

bool configure_fake_systemd(
  const TempDir& temp,
  FakeUserManager& manager,
  std::string_view fake_systemd_run
) {
  if (!manager.setup(temp.path() / "runtime"))
    return false;
  auto bin = temp.path() / "bin";
  std::error_code ec;
  std::filesystem::create_directories(bin, ec);
  if (ec)
    return false;
  if (!write_script(bin / "systemd-run", fake_systemd_run))
    return false;

  const auto* current_path = std::getenv("PATH");
  std::string path = bin.string();
  if (current_path && *current_path) {
    path += ":";
    path += current_path;
  }
  if (setenv("PATH", path.c_str(), 1) != 0)
    return false;
  auto runtime = temp.path() / "runtime";
  return setenv("XDG_RUNTIME_DIR", runtime.string().c_str(), 1) == 0;
}

size_t marker_count(const std::filesystem::path& marker) {
  std::ifstream file(marker, std::ios::binary);
  size_t count = 0;
  char value = 0;
  while (file.get(value)) {
    if (value == 'x')
      ++count;
  }
  return count;
}

bool wait_for_marker(const std::filesystem::path& marker, size_t minimum) {
  for (int attempt = 0; attempt < 400; ++attempt) {
    if (marker_count(marker) >= minimum)
      return true;
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  return false;
}

constexpr std::string_view fake_systemd_run_script = R"SH(#!/bin/sh
while [ "$#" -gt 0 ]; do
  if [ "$1" = "--" ]; then
    shift
    break
  fi
  shift
done
exec "$@"
)SH";

bool test_spawn_fast_nonzero_once() {
  TempDir temp("fast-nonzero");
  if (!temp.valid())
    return false;
  FakeUserManager manager;
  if (!configure_fake_systemd(temp, manager, fake_systemd_run_script))
    return false;

  auto marker = temp.path() / "marker";
  auto command = temp.path() / "fail-fast.sh";
  if (!write_script(
        command,
        "#!/bin/sh\n"
        "printf 'x\\n' >> \"$1\"\n"
        "exit 7\n"
      ))
    return false;

  if (ura::spawn_detached({ command.string(), marker.string() }) != 0)
    return false;
  if (!wait_for_marker(marker, 1))
    return false;
  // Give an erroneous fallback spawn time to run the command a second time.
  std::this_thread::sleep_for(std::chrono::milliseconds(150));
  return marker_count(marker) == 1;
}

bool test_spawn_probe_failure_fallback() {
  TempDir temp("probe-failure");
  if (!temp.valid())
    return false;
  FakeUserManager manager;
  if (!configure_fake_systemd(temp, manager, "#!/bin/sh\nexit 1\n"))
    return false;

  auto marker = temp.path() / "marker";
  auto command = temp.path() / "fallback.sh";
  if (!write_script(
        command,
        "#!/bin/sh\n"
        "printf 'x\\n' >> \"$1\"\n"
        "exit 0\n"
      ))
    return false;

  if (ura::spawn_detached({ command.string(), marker.string() }) != 0)
    return false;
  if (!wait_for_marker(marker, 1))
    return false;
  std::this_thread::sleep_for(std::chrono::milliseconds(100));
  return marker_count(marker) == 1;
}

bool test_spawn_probe_cached() {
  TempDir temp("probe-cached");
  if (!temp.valid())
    return false;
  auto log = temp.path() / "invocations";
  std::string script = "#!/bin/sh\nprintf 'x\\n' >> '";
  script += log.string();
  script += "'\n";
  script += R"SH(while [ "$#" -gt 0 ]; do
  if [ "$1" = "--" ]; then
    shift
    break
  fi
  shift
done
exec "$@"
)SH";
  FakeUserManager manager;
  if (!configure_fake_systemd(temp, manager, script))
    return false;

  if (ura::spawn_detached({ "/bin/true" }) != 0)
    return false;
  if (ura::spawn_detached({ "/bin/true" }) != 0)
    return false;
  if (!wait_for_marker(log, 3))
    return false;
  std::this_thread::sleep_for(std::chrono::milliseconds(100));
  // One availability probe plus one systemd-run invocation per command.
  return marker_count(log) == 3;
}

bool test_spawn_sync_sigchld() {
  struct sigaction action {};
  action.sa_handler = [](int) {
    while (waitpid(-1, nullptr, WNOHANG) > 0) {}
  };
  sigemptyset(&action.sa_mask);
  action.sa_flags = SA_RESTART | SA_NOCLDSTOP;
  if (sigaction(SIGCHLD, &action, nullptr) != 0)
    return false;

  for (int attempt = 0; attempt < 20; ++attempt) {
    if (ura::spawn_process_sync({ "false" }) == 0)
      return false;
    if (ura::spawn_process_sync({ "true" }) != 0)
      return false;
  }
  return true;
}

} // namespace

int main(int argc, char** argv) {
  if (argc != 2) {
    std::cerr << "Expected one test case name\n";
    return 2;
  }

  const std::string_view name { argv[1] };
  bool passed = false;
  if (name == "spawn-fast-nonzero")
    passed = test_spawn_fast_nonzero_once();
  else if (name == "spawn-probe-fallback")
    passed = test_spawn_probe_failure_fallback();
  else if (name == "spawn-probe-cached")
    passed = test_spawn_probe_cached();
  else if (name == "spawn-sync-sigchld")
    passed = test_spawn_sync_sigchld();
  else {
    std::cerr << "Unknown test case: " << name << '\n';
    return 2;
  }

  if (!passed) {
    std::cerr << "Test failed: " << name << '\n';
    return 1;
  }
  return 0;
}
