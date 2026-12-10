#include "cli/cli.hpp"

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <string_view>
#include <thread>
#include <unistd.h>
#include <vector>

#include <glaze/json/generic.hpp>

#include "core/ipc.hpp"

namespace {

class Driver {
public:
  explicit Driver(ura::IpcServer& server) :
    thread_([this, &server] {
      while (!this->stop_.load()) {
        server.poll_once(5);
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
      }
    }) {}

  ~Driver() {
    this->stop_.store(true);
    this->thread_.join();
  }

private:
  std::atomic<bool> stop_ { false };
  std::thread thread_;
};

std::string temp_dir(std::string_view suffix) {
  auto path = std::filesystem::temp_directory_path()
    / ("ura-cli-test-" + std::to_string(getpid()) + "-" + std::string(suffix));
  std::error_code ec;
  std::filesystem::create_directories(path, ec);
  return path.string();
}

bool test_types() {
  auto dir = temp_dir("types");
  auto output = std::filesystem::path(dir) / "ura.d.ts";
  if (ura::cli::run("types", { output.string() }) != 0)
    return false;
  std::ifstream file(output);
  std::string text { std::istreambuf_iterator<char>(file),
                     std::istreambuf_iterator<char>() };
  return text.find("declare module \"ura\"") != std::string::npos
    && text.find("interface ExtensionAPI") != std::string::npos;
}

bool test_eval_cmd() {
  auto path = "/tmp/ura-cli-" + std::to_string(getpid()) + ".sock";
  ura::IpcServer server;
  if (!server.listen(path))
    return false;
  server.register_method("ping", [](const ura::IpcJson&) {
    return ura::IpcJson { { "pong", true } };
  });
  server.register_method("script.eval", [](const ura::IpcJson& params) {
    std::string output;
    if (auto* object = params.get_if<ura::IpcJson::object_t>()) {
      if (auto it = object->find("code"); it != object->end())
        output = it->second.get<std::string>() == "1 + 2" ? "3" : "";
    }
    return ura::IpcJson { { "output", output } };
  });
  Driver driver(server);
  setenv("URA_SOCKET", path.c_str(), 1);

  bool ping = ura::cli::run("cmd", { "ping" }) == 0;
  bool eval = ura::cli::run("eval", { "-c", "1 + 2" }) == 0;
  unsetenv("URA_SOCKET");
  return ping && eval;
}

bool test_completions_and_errors() {
  auto completion = ura::cli::zsh_completion_text();
  bool completion_ok = completion.find("#compdef ura") != std::string_view::npos
    && completion.find("completions") != std::string_view::npos
    && completion.find("eval") != std::string_view::npos;
  if (!completion_ok)
    return false;
  if (ura::cli::run("completions", { "fish" }) == 0)
    return false;
  if (ura::cli::run("not-a-command", {}) == 0)
    return false;

  char arg0[] = "ura";
  char arg1[] = "--bogus";
  char* argv[] = { arg0, arg1 };
  auto parsed = ura::cli::parse(2, argv);
  return !parsed.error.empty();
}

bool test_plugin_safety() {
  auto home = temp_dir("home");
  setenv("HOME", home.c_str(), 1);
  auto packages = std::filesystem::path(home) / ".local/share/ura/packages";
  std::error_code ec;
  std::filesystem::create_directories(packages / "demo", ec);

  bool listed = ura::cli::run("plugin", { "list" }) == 0;
  bool traversal = ura::cli::run("plugin", { "remove", "../escape" }) != 0;
  return listed && traversal;
}

} // namespace

int main(int argc, char** argv) {
  if (argc != 2) {
    std::cerr << "Expected one test case name\n";
    return 2;
  }

  std::string_view name { argv[1] };
  bool passed = false;
  if (name == "types")
    passed = test_types();
  else if (name == "eval-cmd")
    passed = test_eval_cmd();
  else if (name == "plugin-safety")
    passed = test_plugin_safety();
  else if (name == "completions-errors")
    passed = test_completions_and_errors();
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
