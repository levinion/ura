#include "script/engine.hpp"
#include "script/runtime.hpp"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <mutex>
#include <poll.h>
#include <string>
#include <string_view>
#include <thread>
#include <unistd.h>

namespace {

using namespace std::chrono_literals;
using ura::CompositorCommand;
using ura::ScriptEngine;
using ura::WindowClose;
using ura::WindowSnapshot;
using ura::WorldSnapshot;

struct EvalResult {
  std::mutex mutex;
  std::condition_variable cv;
  bool done = false;
  bool ok = false;
  std::string value;
  std::string error;
};

std::string evaluate(
  ScriptEngine& engine,
  std::string code,
  std::chrono::milliseconds timeout = 2000ms
) {
  auto result = std::make_shared<EvalResult>();
  engine.eval_async(
    std::move(code),
    [result](hierro::StatusOr<std::string> value) {
      {
        std::scoped_lock lock(result->mutex);
        result->done = true;
        result->ok = value.has_value();
        if (value)
          result->value = *value;
        else
          result->error = value.error().message;
      }
      result->cv.notify_one();
    },
    timeout
  );
  std::unique_lock lock(result->mutex);
  result->cv.wait(lock, [&] { return result->done; });
  return result->ok ? result->value : result->error;
}

bool expect(ScriptEngine& engine, std::string code, std::string_view expected) {
  return evaluate(engine, std::move(code)) == expected;
}

bool test_eval() {
  ScriptEngine engine;
  return expect(engine, "1 + 2", "3") && expect(engine, "6 * 7", "42");
}

bool test_interrupt() {
  ScriptEngine engine;
  auto began = std::chrono::steady_clock::now();
  auto error = evaluate(engine, "while (true) {}", 50ms);
  auto elapsed = std::chrono::steady_clock::now() - began;
  if (elapsed >= 500ms)
    return false;
  if (
    error.find("interrupt") == std::string::npos
    && error.find("timeout") == std::string::npos
  )
    return false;
  return expect(engine, "40 + 2", "42");
}

bool test_snapshot_command() {
  ScriptEngine engine;
  auto snapshot = std::make_shared<WorldSnapshot>();
  WindowSnapshot first {
    .id = 7,
    .app_id = "app",
    .title = "focused",
    .output = 1,
    .width = 100,
    .height = 50,
    .focused = true,
    .mapped = true,
    .tags = {},
    .userdata = nullptr,
  };
  WindowSnapshot second {
    .id = 9,
    .app_id = "other",
    .title = "other",
    .output = 1,
    .mapped = true,
    .tags = {},
    .userdata = nullptr,
  };
  snapshot->windows = { first, second };
  snapshot->focused_window_id = 7;
  snapshot->focused_output_id = 1;
  engine.update_snapshot(snapshot);

  if (!expect(
        engine,
        "import ura from 'ura'; globalThis.__ura_eval_result = "
        "ura.window.all().length;",
        "2"
      ))
    return false;
  if (!expect(
        engine,
        "import ura from 'ura'; ura.window.focused().close(); "
        "globalThis.__ura_eval_result = 'closed';",
        "closed"
      ))
    return false;

  pollfd pfd { engine.command_event_fd(), POLLIN, 0 };
  if (poll(&pfd, 1, 1000) <= 0)
    return false;
  auto commands = engine.drain_commands();
  if (commands.size() != 1)
    return false;
  auto* close = std::get_if<WindowClose>(&commands.front());
  return close && close->id == 7;
}

std::string write_extension() {
  auto path = std::filesystem::temp_directory_path()
    / ("ura-script-extension-" + std::to_string(getpid()) + ".js");
  std::ofstream file(path);
  file << R"JS(
export default function (ura) {
  ura.on("window.open", (data) => {
    ura.notify("opened", String(data.id));
  });
  ura.registerCommand("greet", {
    description: "test command",
    handler: (args) => "hello " + args.name,
  });
}
)JS";
  return path.string();
}

bool test_extension_lifecycle() {
  auto path = write_extension();
  ScriptEngine engine;
  if (auto load_status = engine.load_extension_file(path); !load_status)
    return false;

  auto status = engine.status();
  if (status.active_extensions != 1)
    return false;
  if (
    std::find(status.commands.begin(), status.commands.end(), "greet")
    == status.commands.end()
  )
    return false;

  auto command = std::make_shared<EvalResult>();
  engine.run_command_async(
    "greet",
    glz::generic { { "name", "ura" } },
    [command](hierro::StatusOr<std::string> value) {
      {
        std::scoped_lock lock(command->mutex);
        command->done = true;
        command->ok = value.has_value();
        if (value)
          command->value = *value;
        else
          command->error = value.error().message;
      }
      command->cv.notify_one();
    }
  );
  {
    std::unique_lock lock(command->mutex);
    command->cv.wait(lock, [&] { return command->done; });
  }
  if (!command->ok || command->value != "hello ura")
    return false;

  engine.drain_commands();
  engine.emit_event("window.open", glz::generic { { "id", 11 } });
  if (!engine.wait_until_idle(1000ms))
    return false;
  auto events = engine.drain_commands();
  if (events.empty())
    return false;
  auto* notify = std::get_if<ura::Notify>(&events.front());
  if (!notify || notify->summary != "opened" || notify->body != "11")
    return false;

  std::filesystem::remove(path);
  if (auto reload = engine.reload(); !reload)
    return false;
  status = engine.status();
  if (status.active_extensions != 0)
    return false;
  if (
    std::find(status.commands.begin(), status.commands.end(), "greet")
    != status.commands.end()
  )
    return false;

  engine.drain_commands();
  engine.emit_event("window.open", glz::generic { { "id", 12 } });
  if (!engine.wait_until_idle(1000ms))
    return false;
  return engine.drain_commands().empty();
}

void write_text(const std::filesystem::path& path, std::string_view text) {
  std::filesystem::create_directories(path.parent_path());
  std::ofstream file(path);
  file << text;
}

bool test_module_loading() {
  auto root = std::filesystem::temp_directory_path()
    / ("ura-script-modules-" + std::to_string(getpid()));
  auto extension = root / "extensions";
  auto packages = root / "packages" / "demo";
  write_text(extension / "helper.js", "export const answer = 7;\n");
  write_text(
    extension / "relative.js",
    "import { answer } from './helper.js';\n"
    "globalThis.__ura_relative = answer;\n"
  );
  write_text(
    packages / "package.json",
    R"JSON({"name":"demo","ura":"index.js"})JSON"
  );
  write_text(packages / "index.js", "export const answer = 9;\n");
  write_text(
    extension / "package.js",
    "import { answer } from 'demo';\n"
    "globalThis.__ura_package = answer;\n"
  );

  ura::ScriptOptions options;
  options.package_dirs = { (root / "packages").string() };
  ScriptEngine engine(options);
  if (
    auto status =
      engine.load_extension_file((extension / "relative.js").string());
    !status
  )
    return false;
  if (
    auto status =
      engine.load_extension_file((extension / "package.js").string());
    !status
  )
    return false;
  bool relative = expect(engine, "globalThis.__ura_relative", "7");
  bool package = expect(engine, "globalThis.__ura_package", "9");
  std::filesystem::remove_all(root);
  return relative && package;
}

bool test_types() {
  auto types = ura::script::builtin_ura_dts();
  return !types.empty()
    && types.find("declare module \"ura\"") != std::string_view::npos
    && types.find("interface ExtensionAPI") != std::string_view::npos;
}

} // namespace

int main(int argc, char** argv) {
  if (argc != 2) {
    std::cerr << "Expected one test case name\n";
    return 2;
  }

  std::string_view name { argv[1] };
  bool passed = false;
  if (name == "eval")
    passed = test_eval();
  else if (name == "interrupt")
    passed = test_interrupt();
  else if (name == "snapshot-command")
    passed = test_snapshot_command();
  else if (name == "extension")
    passed = test_extension_lifecycle();
  else if (name == "modules")
    passed = test_module_loading();
  else if (name == "types")
    passed = test_types();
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
