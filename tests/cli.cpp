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

using namespace ura::cli;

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

std::string read_text(const std::filesystem::path& path) {
  std::ifstream file(path);
  return std::string(
    std::istreambuf_iterator<char>(file),
    std::istreambuf_iterator<char>()
  );
}

bool test_types() {
  auto output = std::filesystem::path(temp_dir("types")) / "ura.d.ts";
  Invocation invocation;
  invocation.command = TypesCmd { output.string() };
  if (run(invocation) != 0)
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
    return ura::IpcJson {
      { "pong", true },
      { "version", "test" },
    };
  });
  server.register_method("script.eval", [](const ura::IpcJson& params) {
    std::string output;
    if (auto* object = params.get_if<ura::IpcJson::object_t>()) {
      if (auto it = object->find("code"); it != object->end())
        output = it->second.get<std::string>() == "1 + 2" ? "3" : "";
    }
    return ura::IpcJson { { "output", output } };
  });
  server.register_method("script.status", [](const ura::IpcJson&) {
    return ura::IpcJson {
      { "running", true },
      { "active_extensions", 0 },
      { "commands", ura::IpcJson::array_t {} },
      { "last_error", "" },
      { "memory_usage", 0 },
    };
  });
  Driver driver(server);

  Invocation ping;
  ping.socket = path;
  ping.command = CmdCmd { "ping", {}, false };
  if (run(ping) != 0)
    return false;

  Invocation eval;
  eval.socket = path;
  eval.command = EvalCmd { "1 + 2", {} };
  if (run(eval) != 0)
    return false;

  Invocation status;
  status.socket = path;
  status.command = StatusCmd {};
  return run(status) == 0;
}

bool test_plugin_safety() {
  auto home = temp_dir("home");
  setenv("HOME", home.c_str(), 1);
  auto packages = std::filesystem::path(home) / ".local/share/ura/packages";
  std::error_code ec;
  std::filesystem::create_directories(packages / "demo", ec);

  Invocation list;
  list.command = PluginCmd { "list", "" };
  Invocation remove;
  remove.command = PluginCmd { "remove", "../escape" };
  return run(list) == 0 && run(remove) != 0;
}

bool test_completions_and_init() {
  auto zsh = zsh_completion_text();
  auto bash = bash_completion_text();
  auto fish = fish_completion_text();
  if (
    zsh.find("#compdef ura") == std::string_view::npos
    || zsh.find("init") == std::string_view::npos
    || zsh.find("status") == std::string_view::npos
    || bash.find("_ura_complete") == std::string_view::npos
    || fish.find("complete -c ura") == std::string_view::npos
  )
    return false;

  for (const auto* shell : { "zsh", "bash", "fish" }) {
    Invocation completion;
    completion.command = CompletionsCmd { shell };
    if (run(completion) != 0)
      return false;
  }

  auto dir = std::filesystem::path(temp_dir("init"));
  Invocation init;
  init.command = InitCmd { dir.string(), false };
  if (run(init) != 0)
    return false;
  auto jsconfig = read_text(dir / "jsconfig.json");
  return std::filesystem::exists(dir / "init.js")
    && std::filesystem::exists(dir / "ura.d.ts")
    && jsconfig.find("\"ura/layouts\"") != std::string::npos
    && jsconfig.find("\"ura/animations\"") != std::string::npos;
}

bool test_jsconfig_packages() {
  auto home = temp_dir("jsconfig-home");
  auto data = temp_dir("jsconfig-data");
  auto config = temp_dir("jsconfig-config");
  setenv("HOME", home.c_str(), 1);
  setenv("XDG_DATA_HOME", data.c_str(), 1);
  setenv("XDG_CONFIG_HOME", config.c_str(), 1);

  auto package = std::filesystem::path(data) / "ura" / "packages" / "demo";
  std::error_code ec;
  std::filesystem::create_directories(package, ec);
  std::filesystem::create_directories(
    std::filesystem::path(config) / "ura",
    ec
  );

  Invocation types;
  types.command = TypesCmd {};
  if (run(types) != 0)
    return false;

  auto jsconfig_path = std::filesystem::path(config) / "ura" / "jsconfig.json";
  auto jsconfig = read_text(jsconfig_path);
  if (
    jsconfig.find("\"ura\"") == std::string::npos
    || jsconfig.find("\"ura/layouts\"") == std::string::npos
    || jsconfig.find("\"ura/animations\"") == std::string::npos
    || jsconfig.find("\"demo\"") == std::string::npos
    || jsconfig.find(package.string()) == std::string::npos
  )
    return false;

  Invocation remove;
  remove.command = PluginCmd { "remove", "demo" };
  if (run(remove) != 0)
    return false;
  jsconfig = read_text(jsconfig_path);
  return jsconfig.find("\"demo\"") == std::string::npos
    && jsconfig.find("\"ura/layouts\"") != std::string::npos
    && jsconfig.find("\"ura/animations\"") != std::string::npos;
}

bool test_errors() {
  Invocation missing;
  if (run(missing) == 0)
    return false;
  char arg0[] = "ura";
  char arg1[] = "--bogus";
  char* argv[] = { arg0, arg1 };
  auto parsed = parse(2, argv);
  return !parsed.error.empty();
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
  else if (name == "completions-init")
    passed = test_completions_and_init();
  else if (name == "jsconfig-packages")
    passed = test_jsconfig_packages();
  else if (name == "errors")
    passed = test_errors();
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
