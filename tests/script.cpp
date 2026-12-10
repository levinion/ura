#include "script/engine.hpp"
#include "script/events.hpp"
#include "script/plugin.hpp"
#include "util/keybinding.hpp"
#include "script/init.hpp"
#include "cli/init.hpp"
#include "script/runtime.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <mutex>
#include <optional>
#include <poll.h>
#include <string>
#include <string_view>
#include <thread>
#include <unistd.h>

namespace {

using namespace std::chrono_literals;
using ura::CompositorCommand;
using ura::CompositorReload;
using ura::OutputSnapshot;
using ura::RegisterKeybindTable;
using ura::ScriptEngine;
using ura::SpawnProcess;
using ura::WindowClose;
using ura::WindowFocus;
using ura::CursorSetShape;
using ura::CursorSetTheme;
using ura::CursorSetVisible;
using ura::EnvSet;
using ura::EnvUnset;
using ura::IdleNotifyActivity;
using ura::IdleSetInhibitor;
using ura::InputSetKeyboard;
using ura::InputSetPointer;
using ura::InputSetTouchpad;
using ura::WindowBeginMove;
using ura::WindowBeginResize;
using ura::WindowSetBorderColor;
using ura::RegisterRuleTable;
using ura::WindowSetFloating;
using ura::WindowSetGeometry;
using ura::WindowSetOpacity;
using ura::WindowSetTags;
using ura::WindowSetZIndex;
using ura::OutputSelectTags;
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

std::optional<std::vector<CompositorCommand>>
drain_commands(ScriptEngine& engine, int timeout_ms = 1000) {
  pollfd pfd { engine.command_event_fd(), POLLIN, 0 };
  if (poll(&pfd, 1, timeout_ms) <= 0)
    return {};
  return engine.drain_commands();
}

std::string
run_command(ScriptEngine& engine, std::string name, glz::generic args = {}) {
  auto result = std::make_shared<EvalResult>();
  engine.run_command_async(
    std::move(name),
    std::move(args),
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
    }
  );
  std::unique_lock lock(result->mutex);
  result->cv.wait(lock, [&] { return result->done; });
  return result->ok ? result->value : result->error;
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
  };
  WindowSnapshot second {
    .id = 9,
    .app_id = "other",
    .title = "other",
    .output = 1,
    .mapped = true,
    .tags = {},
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

bool test_spawn_commands() {
  ScriptEngine engine;
  if (!expect(
        engine,
        R"JS(
import ura from 'ura';
ura.spawn(["foot", "-a", "term"]);
ura.spawn("foot");
globalThis.__ura_eval_result = 'spawned';
)JS",
        "spawned"
      ))
    return false;

  auto commands = drain_commands(engine);
  if (!commands || commands->size() != 2)
    return false;
  auto* list = std::get_if<SpawnProcess>(&commands->at(0));
  auto* single = std::get_if<SpawnProcess>(&commands->at(1));
  if (!list || !single)
    return false;
  return list->argv == std::vector<std::string> { "foot", "-a", "term" }
    && single->argv == std::vector<std::string> { "foot" };
}

bool test_easing_validation() {
  ScriptEngine engine;
  auto snapshot = std::make_shared<WorldSnapshot>();
  WindowSnapshot window {
    .id = 7,
    .app_id = "app",
    .title = "window",
    .output = 1,
    .width = 100,
    .height = 100,
    .focused = true,
    .mapped = true,
    .tags = {},
  };
  snapshot->windows = { window };
  snapshot->focused_window_id = 7;
  snapshot->focused_output_id = 1;
  engine.update_snapshot(snapshot);

  // NaN/Infinity/strings must fall back to a linear animation instead of
  // aborting the compositor in the native easing parser.
  if (!expect(
        engine,
        R"JS(
import ura from 'ura';
const win = ura.window.get(7);
win.setGeometry(1, 1, 50, 50, { duration: 10, easing: () => NaN });
win.setGeometry(1, 1, 50, 50, { duration: 10, easing: [Infinity, 0, 0, 1] });
win.setGeometry(1, 1, 50, 50, { duration: 10, easing: ["a", "b", "c", "d"] });
globalThis.__ura_raw.windowSetGeometry(7, 1, 1, 50, 50, 10, "[null]");
globalThis.__ura_raw.windowSetGeometry(7, 1, 1, 50, 50, 10, "[null,null,null,null]");
win.setGeometry(1, 1, 50, 50, { duration: 10, easing: [0.25, 0.1, 0.25, 1] });
globalThis.__ura_eval_result = "done";
)JS",
        "done"
      ))
    return false;

  auto commands = drain_commands(engine);
  if (!commands || commands->size() != 6)
    return false;
  for (std::size_t i = 0; i < 5; ++i) {
    auto* geometry = std::get_if<WindowSetGeometry>(&commands->at(i));
    if (!geometry || geometry->easing.index() != 0)
      return false;
  }
  auto* valid = std::get_if<WindowSetGeometry>(&commands->at(5));
  if (!valid)
    return false;
  auto* bezier = std::get_if<std::array<float, 4>>(&valid->easing);
  if (!bezier)
    return false;
  return (*bezier)[0] == 0.25f && (*bezier)[1] == 0.1f
    && (*bezier)[2] == 0.25f && (*bezier)[3] == 1.f;
}

bool test_eval_isolation() {
  ScriptEngine engine;

  // Top-level let/const must not leak into the global lexical environment.
  if (!expect(engine, "let x = 1; x + 1", "2"))
    return false;
  if (!expect(engine, "let x = 1; x + 1", "2"))
    return false;

  // A failing, memory hungry eval must not pin the runtime at its limit.
  auto error = evaluate(
    engine,
    "let balloon = [];"
    "for (let i = 0; i < 20000; i++) balloon.push('x'.repeat(10000));"
    "'done'",
    5000ms
  );
  if (error.find("out of memory") == std::string::npos)
    return false;
  auto status = engine.status();
  if (status.memory_usage > 16 * 1024 * 1024)
    return false;
  return expect(engine, "1 + 1", "2");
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
  ura.registerKeybind("super+g", () => "greet");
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

  // Deleting every extension makes the reload refuse rather than tear down to
  // a realm with zero keybindings. The previous extension keeps working.
  std::filesystem::remove(path);
  if (auto reload = engine.reload(); reload)
    return false;
  status = engine.status();
  if (status.last_error.empty() || status.active_extensions != 1)
    return false;
  if (
    std::find(status.commands.begin(), status.commands.end(), "greet")
    == status.commands.end()
  )
    return false;

  engine.drain_commands();
  engine.emit_event("window.open", glz::generic { { "id", 12 } });
  if (!engine.wait_until_idle(1000ms))
    return false;
  auto remaining = engine.drain_commands();
  return remaining.size() == 1
    && std::holds_alternative<ura::Notify>(remaining.front());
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

bool test_window_commands() {
  ScriptEngine engine;
  auto snapshot = std::make_shared<WorldSnapshot>();
  snapshot->windows = { WindowSnapshot {
    .id = 7,
    .app_id = "app",
    .title = "focused",
    .output = 1,
    .width = 100,
    .height = 50,
    .focused = true,
    .mapped = true,
    .tags = {},
  } };
  snapshot->focused_window_id = 7;
  snapshot->focused_output_id = 1;
  engine.update_snapshot(snapshot);

  if (!expect(
        engine,
        R"JS(import ura from 'ura';
ura.window.get(7).setGeometry(10, 20, 300, 400, {
  duration: 120,
  easing: (t) => t * t,
});
ura.window.get(7).setZIndex(42);
ura.reload();
globalThis.__ura_eval_result = 'ok';)JS",
        "ok"
      ))
    return false;

  auto commands = drain_commands(engine);
  if (!commands || commands->size() != 3)
    return false;
  auto* geometry = std::get_if<WindowSetGeometry>(&(*commands)[0]);
  if (
    !geometry || geometry->id != 7 || geometry->x != 10 || geometry->y != 20
    || geometry->width != 300 || geometry->height != 400
    || geometry->duration != 120
  )
    return false;
  auto* samples = std::get_if<std::vector<float>>(&geometry->easing);
  if (
    !samples || samples->size() != 65 || (*samples)[0] != 0.0f
    || (*samples)[32] != 0.25f || (*samples)[64] != 1.0f
  )
    return false;
  auto* z_index = std::get_if<WindowSetZIndex>(&(*commands)[1]);
  if (!z_index || z_index->id != 7 || z_index->z_index != 42)
    return false;
  if (!std::get_if<CompositorReload>(&(*commands)[2]))
    return false;

  if (!expect(
        engine,
        R"JS(import ura from 'ura';
ura.window.get(7).move(1, 2, {
  easing: [0.25, 0.1, 0.25, 1],
});
globalThis.__ura_eval_result = 'ok';)JS",
        "ok"
      ))
    return false;
  commands = drain_commands(engine);
  if (!commands || commands->size() != 1)
    return false;
  auto* move = std::get_if<ura::WindowMove>(&commands->front());
  if (!move)
    return false;
  auto* bezier = std::get_if<std::array<float, 4>>(&move->easing);
  return bezier && (*bezier)[0] == 0.25f && (*bezier)[3] == 1.0f;
}

bool test_keybind_chords() {
  ScriptEngine engine;
  if (!expect(
        engine,
        R"JS(import ura, { createExtensionApi } from 'ura';
globalThis.__api = createExtensionApi('test-keybind');
globalThis.__keybind = globalThis.__api.registerKeybind(
  ["super+Return", "super+shift+r", "ctrl+left"],
  () => {}
);
globalThis.__ura_eval_result = 'registered';)JS",
        "registered"
      ))
    return false;

  auto commands = drain_commands(engine);
  if (!commands || commands->size() != 1)
    return false;
  auto* table = std::get_if<RegisterKeybindTable>(&commands->front());
  if (!table || table->keybinds.size() != 3)
    return false;
  const auto& first = table->keybinds[0];
  const auto& second = table->keybinds[1];
  const auto& third = table->keybinds[2];
  if (
    first.mods != "super" || first.key != "Return"
    || second.mods != "super+shift" || second.key != "r" || third.mods != "ctrl"
    || third.key != "left"
    || first.repeat || first.locked || first.release
  )
    return false;

  if (!expect(
        engine,
        R"JS(import { createExtensionApi } from 'ura';
globalThis.__opts_api = createExtensionApi('test-keybind-options');
globalThis.__opts_api.registerKeybind(
  ["mod4+Return", "super+wheel_up", "super+mouse_left"],
  () => {},
  { repeat: true, locked: true, release: true }
);
globalThis.__ura_eval_result = 'options-registered';)JS",
        "options-registered"
      ))
    return false;

  auto opts_commands = drain_commands(engine);
  if (!opts_commands || opts_commands->size() != 1)
    return false;
  table = std::get_if<RegisterKeybindTable>(&opts_commands->front());
  if (!table || table->keybinds.size() != 6)
    return false;
  // The table holds every binding: the first scope's defaults, then the
  // options scope's three repeat/locked/release bindings.
  for (std::size_t i = 0; i < 3; ++i) {
    const auto& spec = table->keybinds[i];
    if (spec.repeat || spec.locked || spec.release)
      return false;
  }
  for (std::size_t i = 3; i < 6; ++i) {
    const auto& spec = table->keybinds[i];
    if (!spec.repeat || !spec.locked || !spec.release)
      return false;
  }
  if (table->keybinds[3].mods != "mod4" || table->keybinds[3].key != "Return")
    return false;
  if (table->keybinds[4].key != "wheel_up")
    return false;
  if (table->keybinds[5].key != "mouse_left")
    return false;

  // Invalid chords throw instead of being silently dropped.
  if (!expect(
        engine,
        R"JS(import { createExtensionApi } from 'ura';
globalThis.__bad_api = createExtensionApi('test-keybind-bad');
let message = "";
try {
  globalThis.__bad_api.registerKeybind("super++", () => {});
} catch (error) {
  message = error.message;
}
globalThis.__ura_eval_result = message.includes("invalid keybind chord");)JS",
        "true"
      ))
    return false;
  if (!expect(
        engine,
        R"JS(import { createExtensionApi } from 'ura';
let message = "";
try {
  globalThis.__bad_api.registerKeybind("super+notakey", () => {});
} catch (error) {
  message = error.message;
}
globalThis.__ura_eval_result = message.includes("invalid keybind chord");)JS",
        "true"
      ))
    return false;

  if (!expect(
        engine,
        R"JS(import ura from 'ura';
globalThis.__keybind.dispose();
globalThis.__api.dispose();
globalThis.__ura_eval_result = 'disposed';)JS",
        "disposed"
      ))
    return false;
  commands = drain_commands(engine);
  if (!commands || commands->size() != 1)
    return false;
  table = std::get_if<RegisterKeybindTable>(&commands->front());
  // Disposing the first scope leaves the options scope's bindings in place.
  return table && table->keybinds.size() == 3;
}

bool test_command_dispose() {
  ScriptEngine engine;
  if (!expect(
        engine,
        R"JS(import { createExtensionApi } from 'ura';
globalThis.__command_api = createExtensionApi('command-dispose');
globalThis.__command = globalThis.__command_api.registerCommand('temporary', {
  handler: () => "temporary",
});
globalThis.__ura_eval_result = 'registered';)JS",
        "registered"
      ))
    return false;

  auto status = engine.status();
  if (
    std::find(status.commands.begin(), status.commands.end(), "temporary")
    == status.commands.end()
  )
    return false;

  if (!expect(
        engine,
        R"JS(import ura from 'ura';
globalThis.__command.dispose();
globalThis.__command_api.dispose();
globalThis.__ura_eval_result = 'disposed';)JS",
        "disposed"
      ))
    return false;

  status = engine.status();
  return std::find(status.commands.begin(), status.commands.end(), "temporary")
    == status.commands.end();
}

bool test_use_scope() {
  ScriptEngine engine;
  if (!expect(
        engine,
        R"JS(import ura from 'ura';
globalThis.__dispose_count = 0;
globalThis.__child_dispose_count = 0;
globalThis.__use_option = 0;
globalThis.__outer = ura.use((u, options) => {
  globalThis.__use_option = options.value;
  u.registerCommand("scoped-outer", { handler: () => "outer" });
  u.on("window.open", () => u.notify("scoped", "outer"));
  u.registerRule({ app_id: "scoped" });
  u.use((child) => {
    child.registerCommand("scoped-nested", { handler: () => "nested" });
    child.registerKeybind("super+n", () => {});
    child.use(() => ({
      dispose() { globalThis.__child_dispose_count++; },
    }));
  });
  return {
    dispose() { globalThis.__dispose_count++; },
  };
}, { value: 7 });
globalThis.__ura_eval_result = 'used';)JS",
        "used"
      ))
    return false;

  if (run_command(engine, "scoped-outer") != "outer")
    return false;
  if (run_command(engine, "scoped-nested") != "nested")
    return false;

  engine.drain_commands();
  if (!expect(
        engine,
        R"JS(import ura from 'ura';
globalThis.__outer.dispose();
globalThis.__ura_eval_result = 'disposed';)JS",
        "disposed"
      ))
    return false;
  if (
    run_command(engine, "scoped-outer").find("unknown command")
    == std::string::npos
  )
    return false;
  if (
    run_command(engine, "scoped-nested").find("unknown command")
    == std::string::npos
  )
    return false;
  if (
    !expect(engine, "globalThis.__dispose_count", "1")
    || !expect(engine, "globalThis.__child_dispose_count", "1")
    || !expect(engine, "globalThis.__use_option", "7")
  )
    return false;

  engine.drain_commands();
  engine.emit_event("window.open", glz::generic { { "id", 11 } });
  if (!engine.wait_until_idle(1000ms))
    return false;
  return engine.drain_commands().empty();
}

bool test_reload_from_disk() {
  auto root = std::filesystem::temp_directory_path()
    / ("ura-reload-disk-" + std::to_string(getpid()));
  auto extension = root / "hot.js";
  auto helper = root / "hot-helper.js";
  auto write_extension = [&](std::string_view value) {
    write_text(
      helper,
      "export const value = \"" + std::string(value) + "\";\n"
    );
    write_text(
      extension,
      "import { value } from './hot-helper.js';\n"
      "export default function (ura) {\n"
      "  ura.registerCommand('hot', { handler: () => value });\n"
      "}\n"
    );
  };

  write_extension("one");
  ScriptEngine engine;
  if (auto status = engine.load_extension_file(extension.string()); !status) {
    std::filesystem::remove_all(root);
    return false;
  }
  if (run_command(engine, "hot") != "one") {
    std::filesystem::remove_all(root);
    return false;
  }

  write_extension("two");
  if (auto status = engine.reload(); !status) {
    std::filesystem::remove_all(root);
    return false;
  }
  auto info = engine.status();
  auto updated = run_command(engine, "hot");
  std::filesystem::remove_all(root);
  return info.active_extensions == 1 && updated == "two";
}

bool test_module_errors() {
  ScriptEngine engine;

  // Module evaluation errors (a top-level throw rejects the module promise)
  // must be reported, not silently turned into an empty success.
  auto error = evaluate(
    engine,
    "import ura from 'ura';\nthrow new Error('boom');\n"
  );
  if (error.find("boom") == std::string::npos)
    return false;

  auto path = std::filesystem::temp_directory_path()
    / ("ura-script-module-throw-" + std::to_string(getpid()) + ".js");
  write_text(path, "throw new Error('ext-boom');\n");
  auto status = engine.load_extension_file(path.string());
  std::filesystem::remove(path);
  if (status)
    return false;
  return status.error().message.find("ext-boom") != std::string::npos;
}

bool test_init_script() {
  auto path = std::filesystem::temp_directory_path()
    / ("ura-init-script-" + std::to_string(getpid()) + ".js");
  write_text(path, ura::cli::init_js());
  ScriptEngine engine;
  auto status = engine.load_extension_file(path.string());
  std::filesystem::remove(path);
  if (!status)
    return false;
  auto info = engine.status();
  return info.active_extensions == 1 && info.last_error.empty();
}

bool test_init_lookup() {
  auto root = std::filesystem::temp_directory_path()
    / ("ura-init-lookup-" + std::to_string(getpid()));
  auto config = root / "config";
  auto system = root / "etc" / "init.js";
  std::filesystem::create_directories(config);

  auto missing = ura::find_init_script(config, system);
  if (
    missing
    || missing.error().message.find("ura init") == std::string::npos
  )
    return false;

  auto user = config / "init.js";
  write_text(user, "export default function () {}\n");
  auto found = ura::find_init_script(config, system);
  if (!found || *found != user)
    return false;

  std::filesystem::remove(user);
  write_text(system, "export default function () {}\n");
  auto fallback = ura::find_init_script(config, system);
  bool ok = fallback && *fallback == system;
  std::filesystem::remove_all(root);
  return ok;
}

bool test_init_errors() {
  auto root = std::filesystem::temp_directory_path()
    / ("ura-init-errors-" + std::to_string(getpid()));
  auto missing_import = root / "missing-import.js";
  auto top_level_throw = root / "top-level-throw.js";
  write_text(
    missing_import,
    "import nothing from './does-not-exist.js';\n"
    "export default function () {}\n"
  );
  write_text(top_level_throw, "throw new Error('init exploded');\n");

  ScriptEngine engine;
  auto first = engine.load_extension_file(missing_import.string());
  auto second = engine.load_extension_file(top_level_throw.string());
  auto info = engine.status();
  std::filesystem::remove_all(root);
  if (first || second || info.last_error.empty())
    return false;
  return first.error().message.find("does-not-exist") != std::string::npos
    && second.error().message.find("init exploded") != std::string::npos;
}

bool test_reload_validation() {
  auto root = std::filesystem::temp_directory_path()
    / ("ura-reload-validation-" + std::to_string(getpid()));
  auto init = root / "init.js";
  write_text(
    init,
    "export default function (ura) {\n"
    "  ura.registerCommand('probe', { handler: () => 'ok' });\n"
    "  ura.registerKeybind('super+shift+r', () => {});\n"
    "}\n"
  );

  ScriptEngine engine;
  if (auto status = engine.load_extension_file(init.string()); !status) {
    std::filesystem::remove_all(root);
    return false;
  }
  if (run_command(engine, "probe") != "ok") {
    std::filesystem::remove_all(root);
    return false;
  }

  // Missing import: the reload must fail without touching the live realm.
  write_text(
    init,
    "import broken from './missing-module.js';\n"
    "export default function () {}\n"
  );
  auto missing = engine.reload();
  auto after_missing = engine.status();
  auto missing_command = run_command(engine, "probe");
  if (
    missing || after_missing.last_error.empty()
    || after_missing.active_extensions != 1 || missing_command != "ok"
  ) {
    std::filesystem::remove_all(root);
    return false;
  }

  // Syntax error: the same guarantee.
  write_text(init, "export default function ( {\n");
  auto syntax = engine.reload();
  auto after_syntax = engine.status();
  auto syntax_command = run_command(engine, "probe");
  if (
    syntax || after_syntax.last_error.empty()
    || after_syntax.active_extensions != 1 || syntax_command != "ok"
  ) {
    std::filesystem::remove_all(root);
    return false;
  }

  // A valid edit still reloads normally.
  write_text(
    init,
    "export default function (ura) {\n"
    "  ura.registerCommand('probe', { handler: () => 'updated' });\n"
    "}\n"
  );
  auto reloaded = engine.reload();
  auto value = run_command(engine, "probe");
  std::filesystem::remove_all(root);
  return reloaded && value == "updated";
}

bool test_listener_options() {
  ScriptEngine engine;
  return expect(
    engine,
    R"JS(import ura, { createExtensionApi } from 'ura';
globalThis.__once_api = createExtensionApi('listener-once');
globalThis.__count = 0;
globalThis.__once_api.on(
  "custom.ping",
  () => { globalThis.__count += 1; },
  { once: true }
);
globalThis.__emit_api = createExtensionApi('listener-emit');
globalThis.__hits = [];
globalThis.__emit_api.on("custom.ping", (data) => {
  globalThis.__hits.push("exact:" + data.value);
});
globalThis.__emit_api.on("*", (data) => {
  globalThis.__hits.push("all:" + data.value);
});
globalThis.__once_type = typeof globalThis.__once_api.once;
ura.emit("custom.ping", { value: 7 });
ura.emit("custom.ping", { value: 8 });
globalThis.__ura_eval_result = [
  globalThis.__count,
  globalThis.__once_type,
  globalThis.__hits.join(","),
].join("|");
)JS",
    "1|undefined|exact:7,all:7,exact:8,all:8"
  );
}

bool test_lifecycle_events() {
  ScriptEngine engine;
  if (!expect(
        engine,
        R"JS(import { createExtensionApi } from 'ura';
globalThis.__lifecycle = [];
const api = createExtensionApi('lifecycle');
api.on("compositor.ready", (data) => {
  globalThis.__lifecycle.push("ready:" + (data === null));
});
api.on("compositor.shutdown", (data) => {
  globalThis.__lifecycle.push("shutdown:" + (data === null));
});
globalThis.__ura_eval_result = "listening";
)JS",
        "listening"
      ))
    return false;

  engine.emit_event("compositor.ready", glz::generic {});
  engine.emit_event("compositor.shutdown", glz::generic {});
  if (!engine.wait_until_idle(1000ms))
    return false;
  return evaluate(engine, "globalThis.__lifecycle.join(',')")
    == "ready:true,shutdown:true";
}

bool test_input_namespaces() {
  ScriptEngine engine;
  bool ok = expect(
    engine,
    R"JS(import { createExtensionApi } from 'ura';
const api = createExtensionApi('input-test');
api.input.setKeyboard({ repeat_rate: 30, repeat_delay: 250, layout: "us", variant: "altgr-intl", options: "" });
api.input.setPointer({ accel_speed: 0.5, accel_profile: "flat", natural_scroll: false });
api.input.setTouchpad({ tap_to_click: true, natural_scroll: true, disable_while_typing: true, accel_speed: 0.2 });
api.cursor.setTheme("default", 24);
api.cursor.setShape("pointer");
api.cursor.setVisible(true);
api.idle.setInhibitor(true);
api.idle.notifyActivity();
globalThis.__ura_eval_result = "done";
)JS",
    "done"
  );
  if (!ok)
    return false;
  auto commands = drain_commands(engine, 500);
  if (!commands || commands->size() != 8)
    return false;
  auto* kb = std::get_if<InputSetKeyboard>(&commands->at(0));
  auto* ptr = std::get_if<InputSetPointer>(&commands->at(1));
  auto* pad = std::get_if<InputSetTouchpad>(&commands->at(2));
  auto* theme = std::get_if<CursorSetTheme>(&commands->at(3));
  auto* shape = std::get_if<CursorSetShape>(&commands->at(4));
  auto* visible = std::get_if<CursorSetVisible>(&commands->at(5));
  auto* inhibitor = std::get_if<IdleSetInhibitor>(&commands->at(6));
  auto* notify = std::get_if<IdleNotifyActivity>(&commands->at(7));
  if (!kb || !ptr || !pad || !theme || !shape || !visible || !inhibitor)
    return false;
  if (!kb->repeat_rate || *kb->repeat_rate != 30)
    return false;
  if (!kb->repeat_delay || *kb->repeat_delay != 250)
    return false;
  if (kb->layout != "us" || kb->variant != "altgr-intl")
    return false;
  if (!ptr->accel_speed || *ptr->accel_speed != 0.5)
    return false;
  if (ptr->accel_profile != "flat" || !ptr->natural_scroll.has_value()
      || *ptr->natural_scroll)
    return false;
  if (!pad->tap_to_click || !*pad->tap_to_click)
    return false;
  if (!pad->natural_scroll || !*pad->natural_scroll)
    return false;
  if (!pad->disable_while_typing || !*pad->disable_while_typing)
    return false;
  if (theme->name != "default" || theme->size != 24.0)
    return false;
  if (shape->name != "pointer")
    return false;
  if (!visible->visible || !inhibitor->enabled || !notify)
    return false;
  return true;
}

bool test_env_namespace() {
  setenv("URA_TEST_INHERITED", "base", 1);
  ScriptEngine engine;
  bool ok = expect(
    engine,
    R"JS(import { createExtensionApi } from 'ura';
const api = createExtensionApi('env-test');
const before = api.env.get("URA_TEST_SINGLE");
api.env.set("URA_TEST_SINGLE", "one");
const single = api.env.get("URA_TEST_SINGLE");
api.env.set({ URA_TEST_A: "a", URA_TEST_B: "b" });
const batch = api.env.get("URA_TEST_A") + api.env.get("URA_TEST_B");
api.env.unset("URA_TEST_SINGLE");
const after = api.env.get("URA_TEST_SINGLE");
const inherited = api.env.get("URA_TEST_INHERITED");
api.env.unset("URA_TEST_INHERITED");
const shadowed = api.env.get("URA_TEST_INHERITED");
api.env.set("URA_TEST_INHERITED", "again");
const restored = api.env.get("URA_TEST_INHERITED");
globalThis.__ura_eval_result = [
  before === null ? "null" : "set",
  single, batch, after === null ? "null" : "set",
  inherited, shadowed === null ? "null" : "set", restored,
].join("|");
)JS",
    "null|one|ab|null|base|null|again"
  );
  // The worker-side overlay must not mutate the process environment.
  bool process_untouched = std::getenv("URA_TEST_SINGLE") == nullptr
    && std::getenv("URA_TEST_INHERITED")
    && std::string(std::getenv("URA_TEST_INHERITED")) == "base";
  auto commands = drain_commands(engine, 500);
  if (!ok || !process_untouched || !commands || commands->size() != 6)
    return false;
  auto* single = std::get_if<EnvSet>(&commands->at(0));
  auto* a = std::get_if<EnvSet>(&commands->at(1));
  auto* b = std::get_if<EnvSet>(&commands->at(2));
  auto* unset = std::get_if<EnvUnset>(&commands->at(3));
  auto* unset_inherited = std::get_if<EnvUnset>(&commands->at(4));
  auto* reset_inherited = std::get_if<EnvSet>(&commands->at(5));
  if (
    !unset_inherited || unset_inherited->name != "URA_TEST_INHERITED"
    || !reset_inherited || reset_inherited->name != "URA_TEST_INHERITED"
    || reset_inherited->value != "again"
  )
    return false;
  return single && single->name == "URA_TEST_SINGLE" && single->value == "one"
    && a && a->name == "URA_TEST_A" && a->value == "a" && b
    && b->name == "URA_TEST_B" && b->value == "b" && unset
    && unset->name == "URA_TEST_SINGLE";
}

bool test_window_capabilities() {
  ScriptEngine engine;
  engine.update_snapshot(std::make_shared<const WorldSnapshot>(WorldSnapshot {
    .windows = {
      WindowSnapshot {
        .id = 1, .app_id = "a", .title = "t", .output = 1,
        .x = 100, .y = 100, .width = 400, .height = 300,
        .mapped = true, .opacity = 1.0, .border_color = "#00000000",
        .z_index = 1, .tags = { ":1" },
      },
      WindowSnapshot {
        .id = 2, .app_id = "a", .title = "t", .output = 1,
        .x = 200, .y = 200, .width = 400, .height = 300,
        .mapped = true, .opacity = 1.0, .border_color = "#00000000",
        .z_index = 9, .tags = { ":1" },
      },
    },
    .outputs = {
      OutputSnapshot {
        .id = 1, .name = "OUT", .width = 1000, .height = 600,
        .usable_x = 0, .usable_y = 0, .usable_width = 1000,
        .usable_height = 600, .focused = true, .tags = { ":1" },
      },
    },
    .focused_window_id = 1,
    .focused_output_id = 1,
    .cursor_x = 300,
    .cursor_y = 300,
  }));

  bool ok = expect(
    engine,
    R"JS(import { createExtensionApi } from 'ura';
const api = createExtensionApi('window-capabilities');
const win = api.window.get(1);
const at = api.window.atCursor();
const pos = api.cursor.pos();
win.setBorderColor("#ff0000");
win.center();
win.beginMove();
win.beginResize();
const outside = (() => {
  return "ok";
})();
globalThis.__ura_eval_result = [
  at ? String(at.id) : "none", pos.x, pos.y, outside, win.border_color,
].join("|");
)JS",
    "2|300|300|ok|#00000000"
  );
  if (!ok)
    return false;

  auto commands = drain_commands(engine, 500);
  if (!commands || commands->size() != 4)
    return false;
  auto* border = std::get_if<WindowSetBorderColor>(&commands->at(0));
  auto* geometry = std::get_if<WindowSetGeometry>(&commands->at(1));
  auto* move = std::get_if<WindowBeginMove>(&commands->at(2));
  auto* resize = std::get_if<WindowBeginResize>(&commands->at(3));
  if (!border || !geometry || !move || !resize)
    return false;
  if (border->id != 1 || border->color != "#ff0000")
    return false;
  // 400x300 inside 1000x600 usable area centers at (300, 150).
  if (geometry->x != 300 || geometry->y != 150 || geometry->width != 400
      || geometry->height != 300)
    return false;
  return move->id == 1 && resize->id == 1;
}

bool test_regex_rules() {
  ScriptEngine engine;
  engine.update_snapshot(std::make_shared<const WorldSnapshot>(WorldSnapshot {
    .windows = {
      WindowSnapshot {
        .id = 5, .app_id = "firefox", .title = "Mozilla Firefox",
        .output = 1, .x = 0, .y = 0, .width = 100, .height = 100,
        .mapped = true, .opacity = 1.0, .border_color = "",
        .z_index = 0, .tags = { ":1" },
      },
    },
    .outputs = {
      OutputSnapshot {
        .id = 1, .name = "eDP-1", .width = 1000, .height = 600,
        .usable_width = 1000, .usable_height = 600, .focused = true,
        .tags = { ":1" },
      },
    },
    .focused_window_id = 5,
    .focused_output_id = 1,
  }));

  if (!expect(
        engine,
        R"JS(import { createExtensionApi } from 'ura';
const api = createExtensionApi('regex-rules');
api.registerRule({ app_id: /^fire/, title: /Mozilla/, floating: true, opacity: 0.75, border_color: "#112233" });
api.registerRule({ app_id: "other", floating: true });
globalThis.__ura_eval_result = "rules";
)JS",
        "rules"
      ))
    return false;

  // Native rules table must carry only the string rule.
  auto commands = drain_commands(engine, 500);
  if (!commands || commands->size() != 2)
    return false;
  // Each registerRule call replaces the whole native table. The first call
  // ships an empty table (the RegExp rule is JS-side only); the second ships
  // its string rule.
  auto* first = std::get_if<RegisterRuleTable>(&commands->at(0));
  auto* table = std::get_if<RegisterRuleTable>(&commands->at(1));
  if (!first || !first->rules.empty())
    return false;
  if (!table || table->rules.size() != 1 || table->rules[0].app_id != "other")
    return false;
  if (table->rules[0].opacity || table->rules[0].border_color)
    return false;

  engine.emit_event("window.pre_map", glz::generic { { "id", 5 } });
  if (!engine.wait_until_idle(1000ms))
    return false;
  auto applied = drain_commands(engine, 500);
  if (!applied || applied->size() != 3)
    return false;
  bool saw_floating = false;
  bool saw_opacity = false;
  bool saw_border = false;
  for (auto& command : *applied) {
    if (auto* floating = std::get_if<WindowSetFloating>(&command)) {
      saw_floating = floating->floating && floating->id == 5;
    } else if (auto* opacity = std::get_if<WindowSetOpacity>(&command)) {
      saw_opacity = opacity->opacity == 0.75 && opacity->id == 5;
    } else if (auto* border = std::get_if<WindowSetBorderColor>(&command)) {
      saw_border = border->color == "#112233" && border->id == 5;
    }
  }
  return saw_floating && saw_opacity && saw_border;
}

bool test_keybind_dispatch() {
  ScriptEngine engine;
  if (!expect(
        engine,
        R"JS(import { createExtensionApi } from 'ura';
const api = createExtensionApi('dispatch-test');
globalThis.__hits = [];
api.registerCommand('hit.press', { handler: () => { globalThis.__hits.push('press'); } });
api.registerCommand('hit.release', { handler: () => { globalThis.__hits.push('release'); } });
api.registerCommand('hit.locked_press', { handler: () => { globalThis.__hits.push('locked_press'); } });
api.registerCommand('hit.locked_release', { handler: () => { globalThis.__hits.push('locked_release'); } });
api.registerKeybind('super+a', () => globalThis.__hits.push('press'));
api.registerKeybind('super+b', () => globalThis.__hits.push('release'), { release: true });
api.registerKeybind('super+c', () => globalThis.__hits.push('locked_press'), { locked: true });
api.registerKeybind('super+d', () => globalThis.__hits.push('locked_release'), { locked: true, release: true });
globalThis.__ura_eval_result = 'bound';
)JS",
        "bound"
      ))
    return false;

  (void)drain_commands(engine, 500);

  hierro::World world;
  auto& state = world.ensure_resource<ura::ScriptState>();
  state.engine_alias = &engine;
  auto bind = [&](const char* chord, const char* command, bool locked, bool release) {
    auto id = ura::util::get_keybinding_id(chord);
    if (!id)
      return false;
    state.keybinds[*id] = ura::ScriptState::KeybindBinding {
      .command = command,
      .repeat = false,
      .locked = locked,
      .release = release,
    };
    return true;
  };
  auto press = ura::util::get_keybinding_id("super+a");
  auto release = ura::util::get_keybinding_id("super+b");
  auto locked_press = ura::util::get_keybinding_id("super+c");
  auto locked_release = ura::util::get_keybinding_id("super+d");
  if (!press || !release || !locked_press || !locked_release)
    return false;
  if (
    !bind("super+a", "__ura_dispatch_probe_press", false, false)
    || !bind("super+b", "__ura_dispatch_probe_release", false, true)
  )
    return false;

  // Fresh names per binding so the handler bodies stay observable in JS.
  state.keybinds.clear();
  if (
    !bind("super+a", "hit.press", false, false)
    || !bind("super+b", "hit.release", false, true)
    || !bind("super+c", "hit.locked_press", true, false)
    || !bind("super+d", "hit.locked_release", true, true)
  )
    return false;

  auto dispatch = [&](uint64_t id, bool locked_only, bool release_only) {
    return ura::dispatch_script_keybinding(world, id, locked_only, release_only);
  };

  // Unlocked press/release paths.
  if (!dispatch(*press, false, false))
    return false;
  if (dispatch(*press, false, true))
    return false;
  if (dispatch(*release, false, false))
    return false;
  if (!dispatch(*release, false, true))
    return false;

  // Locked press/release paths require locked bindings.
  if (dispatch(*press, true, false))
    return false;
  if (!dispatch(*locked_press, true, false))
    return false;
  if (dispatch(*locked_release, true, false))
    return false;
  if (!dispatch(*locked_release, true, true))
    return false;
  if (dispatch(*locked_press, true, true))
    return false;

  return evaluate(engine, "globalThis.__hits.join(',')")
    == "press,release,locked_press,locked_release";
}

bool test_types() {
  auto types = ura::script::builtin_ura_dts();
  return !types.empty()
    && types.find("declare module \"ura\"") != std::string_view::npos
    && types.find("interface ExtensionAPI extends UraApi")
    != std::string_view::npos
    && types.find("interface Disposable") != std::string_view::npos
    && types.find("setGeometry") != std::string_view::npos
    && types.find("setZIndex") != std::string_view::npos
    && types.find("reload(): void") != std::string_view::npos
    && types.find("use<Options = undefined>") != std::string_view::npos
    && types.find("interface TagApi") != std::string_view::npos
    && types.find("registerTransition") != std::string_view::npos
    && types.find("declare module \"ura/layouts\"") == std::string_view::npos;
}

} // namespace

std::shared_ptr<WorldSnapshot> tag_snapshot() {
  auto snapshot = std::make_shared<WorldSnapshot>();
  snapshot->outputs = { OutputSnapshot {
    .id = 1,
    .name = "OUT-1",
    .width = 1000,
    .height = 600,
    .usable_width = 1000,
    .usable_height = 600,
    .scale = 1.0,
    .focused = true,
    .tags = { ":1" },
  } };
  snapshot->windows = {
    WindowSnapshot {
      .id = 7,
      .app_id = "one",
      .title = "one",
      .output = 1,
      .width = 100,
      .height = 100,
      .mapped = true,
      .tags = { ":1" },
    },
    WindowSnapshot {
      .id = 9,
      .app_id = "two",
      .title = "two",
      .output = 1,
      .width = 100,
      .height = 100,
      .mapped = true,
      .tags = { "web:1", "web:2" },
    },
  };
  snapshot->focused_window_id = 7;
  snapshot->focused_output_id = 1;
  return snapshot;
}

bool test_tag_api() {
  ScriptEngine engine;
  engine.update_snapshot(tag_snapshot());

  if (!expect(
        engine,
        R"JS(import ura from 'ura';
const parsed = [ura.tag.parse("1"), ura.tag.parse("web"), ura.tag.parse("web:2")];
globalThis.__ura_eval_result = JSON.stringify({
  names: parsed.map((tag) => tag && tag.name),
  namespaces: parsed.map((tag) => tag && tag.namespace),
  empty: ura.tag.parse(""),
  formatted: [ura.tag.format("", 1), ura.tag.format("web", 2), ura.tag.format("web", 0)],
  all: ura.tag.all(),
  spaces: ura.tag.namespaces(),
  web: ura.tag.byNamespace("web"),
  windows: ura.tag.windows("web:2").map((win) => win.id),
});
)JS",
        R"({"names":[":1","web:1","web:2"],"namespaces":["","web","web"],"empty":null,"formatted":[":1","web:2","web:1"],"all":[":1","web:1","web:2"],"spaces":["","web"],"web":["web:1","web:2"],"windows":[9]})"
      ))
    return false;
  return true;
}

bool test_tag_marks() {
  ScriptEngine engine;
  engine.update_snapshot(tag_snapshot());

  if (!expect(
        engine,
        R"JS(import ura from 'ura';
const win = ura.window.get(7);
win.removeTag("1");
globalThis.__ura_eval_result = "ok";
)JS",
        "ok"
      ))
    return false;
  if (drain_commands(engine, 100))
    return false;

  if (!expect(
        engine,
        R"JS(import ura from 'ura';
const win = ura.window.get(7);
win.addTag("2");
globalThis.__ura_eval_result = "ok";
)JS",
        "ok"
      ))
    return false;
  auto added = drain_commands(engine);
  if (!added || added->size() != 1)
    return false;
  auto* add = std::get_if<WindowSetTags>(&added->front());
  if (!add || add->tags != std::vector<std::string> { ":1", ":2" })
    return false;

  auto toggled_snapshot = tag_snapshot();
  toggled_snapshot->windows[0].tags = { ":1", ":2" };
  engine.update_snapshot(toggled_snapshot);
  if (!expect(
        engine,
        R"JS(import ura from 'ura';
const win = ura.window.get(7);
win.toggleTag("1");
globalThis.__ura_eval_result = "ok";
)JS",
        "ok"
      ))
    return false;
  auto removed = drain_commands(engine);
  if (!removed || removed->empty())
    return false;
  auto* remove = std::get_if<WindowSetTags>(&removed->front());
  return remove && remove->tags == std::vector<std::string> { ":2" };
}

std::shared_ptr<WorldSnapshot>
tags_snapshot(std::vector<std::string> output_tags) {
  auto snapshot = tag_snapshot();
  snapshot->outputs[0].tags = std::move(output_tags);
  return snapshot;
}

bool test_output_tags() {
  ScriptEngine engine;

  engine.update_snapshot(tags_snapshot({ ":1" }));
  if (!expect(
        engine,
        R"JS(import ura from 'ura';
const output = ura.output.get(1);
output.toggleTag("web:1");
globalThis.__ura_eval_result = "ok";
)JS",
        "ok"
      ))
    return false;
  auto toggled = drain_commands(engine);
  if (!toggled || toggled->size() != 1)
    return false;
  auto* select = std::get_if<OutputSelectTags>(&toggled->front());
  if (!select || select->tags != std::vector<std::string> { ":1", "web:1" })
    return false;

  engine.update_snapshot(tags_snapshot({ ":1", "web:1" }));
  if (!expect(
        engine,
        R"JS(import ura from 'ura';
const output = ura.output.get(1);
output.selectPrevious();
globalThis.__ura_eval_result = "ok";
)JS",
        "ok"
      ))
    return false;
  auto previous = drain_commands(engine);
  if (!previous || previous->size() != 1)
    return false;
  auto* back = std::get_if<OutputSelectTags>(&previous->front());
  if (!back || back->tags != std::vector<std::string> { ":1" })
    return false;

  engine.update_snapshot(tags_snapshot({ "web:1" }));
  if (!expect(
        engine,
        R"JS(import ura from 'ura';
ura.output.get(1).nextIndex();
globalThis.__ura_eval_result = "ok";
)JS",
        "ok"
      ))
    return false;
  auto stepped = drain_commands(engine);
  if (!stepped || stepped->size() != 1)
    return false;
  auto* next = std::get_if<OutputSelectTags>(&stepped->front());
  if (!next || next->tags != std::vector<std::string> { "web:2" })
    return false;

  engine.update_snapshot(tags_snapshot({ "web:2" }));
  if (!expect(
        engine,
        R"JS(import ura from 'ura';
ura.output.get(1).prevIndex();
globalThis.__ura_eval_result = "ok";
)JS",
        "ok"
      ))
    return false;
  auto reversed = drain_commands(engine);
  if (!reversed || reversed->size() != 1)
    return false;
  auto* prev = std::get_if<OutputSelectTags>(&reversed->front());
  if (!prev || prev->tags != std::vector<std::string> { "web:1" })
    return false;

  engine.update_snapshot(tags_snapshot({ "web:1" }));
  if (!expect(
        engine,
        R"JS(import ura from 'ura';
ura.output.get(1).nextNamespace();
globalThis.__ura_eval_result = "ok";
)JS",
        "ok"
      ))
    return false;
  auto namespaces = drain_commands(engine);
  if (!namespaces || namespaces->size() != 1)
    return false;
  auto* wrapped = std::get_if<OutputSelectTags>(&namespaces->front());
  if (!wrapped || wrapped->tags != std::vector<std::string> { ":1" })
    return false;

  engine.update_snapshot(tags_snapshot({ ":1" }));
  if (!expect(
        engine,
        R"JS(import ura from 'ura';
ura.output.get(1).prevNamespace();
globalThis.__ura_eval_result = "ok";
)JS",
        "ok"
      ))
    return false;
  auto wrapped_back = drain_commands(engine);
  if (!wrapped_back || wrapped_back->size() != 1)
    return false;
  auto* previous_namespace =
    std::get_if<OutputSelectTags>(&wrapped_back->front());
  if (!previous_namespace
      || previous_namespace->tags != std::vector<std::string> { "web:1" })
    return false;

  engine.update_snapshot(tags_snapshot({ ":1" }));
  if (!expect(
        engine,
        R"JS(import ura from 'ura';
const output = ura.output.get(1);
globalThis.__ura_eval_result = JSON.stringify({
  windows: output.windows().map((win) => win.id),
});
)JS",
        R"({"windows":[7]})"
      ))
    return false;
  return true;
}

bool test_animation_fields() {
  ScriptEngine engine;
  engine.update_snapshot(tag_snapshot());

  if (!expect(
        engine,
        R"JS(import ura from 'ura';
const win = ura.window.get(7);
win.setGeometry(10, 20, 300, 200, {
  duration: 120,
  from: { x: 1, y: 2, width: 30, height: 40 },
  from_opacity: 0,
  opacity: 1,
  rotation: 0.5,
});
globalThis.__ura_eval_result = "ok";
)JS",
        "ok"
      ))
    return false;
  auto commands = drain_commands(engine);
  if (!commands || commands->size() != 1)
    return false;
  auto* geometry = std::get_if<WindowSetGeometry>(&commands->front());
  if (
    !geometry || !geometry->from || geometry->from->x != 1
    || geometry->from->y != 2 || geometry->from->width != 30
    || geometry->from->height != 40 || !geometry->from_opacity
    || *geometry->from_opacity != 0.0 || !geometry->opacity
    || *geometry->opacity != 1.0 || !geometry->rotation
    || *geometry->rotation != 0.5
  )
    return false;

  if (!expect(
        engine,
        R"JS(import ura from 'ura';
const win = ura.window.get(7);
win.setGeometry(10, 20, 300, 200, {
  from: { x: NaN, y: 0, width: 10, height: 10 },
  from_opacity: Infinity,
  opacity: "nope",
  rotation: NaN,
});
globalThis.__ura_eval_result = "ok";
)JS",
        "ok"
      ))
    return false;
  auto invalid = drain_commands(engine);
  if (!invalid || invalid->size() != 1)
    return false;
  auto* fallback = std::get_if<WindowSetGeometry>(&invalid->front());
  return fallback && !fallback->from && !fallback->from_opacity
    && !fallback->opacity && !fallback->rotation;
}

bool test_transition_hook() {
  ScriptEngine engine;
  engine.update_snapshot(tag_snapshot());

  if (!expect(
        engine,
        R"JS(import ura from 'ura';
globalThis.__scope = ura.use((child) => {
  child.registerTransition((context) => {
    if (context.kind !== "geometry") return undefined;
    return { duration: 42, from: { x: 1, y: 2, width: 3, height: 4 } };
  });
});
ura.window.get(7).setGeometry(10, 20, 300, 200);
globalThis.__ura_eval_result = "ok";
)JS",
        "ok"
      ))
    return false;
  auto defaults = drain_commands(engine);
  if (!defaults || defaults->size() != 1)
    return false;
  auto* resolved = std::get_if<WindowSetGeometry>(&defaults->front());
  if (!resolved || resolved->duration != 42.0 || !resolved->from)
    return false;

  if (!expect(
        engine,
        R"JS(import ura from 'ura';
ura.window.get(7).setGeometry(10, 20, 300, 200, { duration: 5 });
globalThis.__ura_eval_result = "ok";
)JS",
        "ok"
      ))
    return false;
  auto explicit_options = drain_commands(engine);
  if (!explicit_options || explicit_options->size() != 1)
    return false;
  auto* value = std::get_if<WindowSetGeometry>(&explicit_options->front());
  if (!value || value->duration != 5.0 || value->from)
    return false;

  if (!expect(
        engine,
        R"JS(import ura from 'ura';
globalThis.__scope.dispose();
ura.window.get(7).setGeometry(10, 20, 300, 200);
globalThis.__ura_eval_result = "ok";
)JS",
        "ok"
      ))
    return false;
  auto disposed = drain_commands(engine);
  if (!disposed || disposed->size() != 1)
    return false;
  auto* fallback = std::get_if<WindowSetGeometry>(&disposed->front());
  return fallback && fallback->duration == 0.0 && !fallback->from;
}

std::shared_ptr<WorldSnapshot>
layout_snapshot(const std::vector<uint64_t>& ids) {
  auto snapshot = std::make_shared<WorldSnapshot>();
  snapshot->outputs = { OutputSnapshot {
    .id = 1,
    .name = "OUT-1",
    .width = 1000,
    .height = 600,
    .usable_width = 1000,
    .usable_height = 600,
    .scale = 1.0,
    .focused = true,
    .tags = { ":1" },
  } };
  for (auto id : ids) {
    snapshot->windows.push_back(WindowSnapshot {
      .id = id,
      .app_id = "app",
      .title = "app",
      .output = 1,
      .width = 100,
      .height = 100,
      .mapped = true,
      .tags = { ":1" },
    });
  }
  snapshot->focused_window_id = ids.empty()
    ? std::nullopt
    : std::optional<uint64_t>(ids.front());
  snapshot->focused_output_id = 1;
  return snapshot;
}

std::optional<WindowSetGeometry> geometry_for(
  const std::vector<CompositorCommand>& commands,
  uint64_t id
) {
  std::optional<WindowSetGeometry> result;
  for (const auto& command : commands) {
    auto* geometry = std::get_if<WindowSetGeometry>(&command);
    if (geometry && geometry->id == id)
      result = *geometry;
  }
  return result;
}

std::vector<WindowSetGeometry> geometries_for(
  const std::vector<CompositorCommand>& commands,
  uint64_t id
) {
  std::vector<WindowSetGeometry> result;
  for (const auto& command : commands) {
    auto* geometry = std::get_if<WindowSetGeometry>(&command);
    if (geometry && geometry->id == id)
      result.push_back(*geometry);
  }
  return result;
}

bool test_layout_change_event() {
  ScriptEngine engine;
  engine.update_snapshot(layout_snapshot({ 7 }));
  auto plugin = std::string(URA_PLUGIN_DIR) + "/ura-layouts/index.js";
  if (auto status = engine.load_extension_file(plugin); !status)
    return false;
  if (!expect(
        engine,
        R"JS(import { createExtensionApi } from 'ura';
globalThis.__layout_api = createExtensionApi('layout-change-test');
globalThis.__layout_changes = [];
globalThis.__layout_api.on("layout.change", (event) => {
  globalThis.__layout_changes.push(
    event.previous + ">" + event.layout + "@" + event.scope
  );
});
globalThis.__ura_eval_result = "listening";
)JS",
        "listening"
      ))
    return false;
  (void)run_command(engine, "layout.set", glz::generic { { "name", "master_stack" } });
  (void)run_command(engine, "layout.next");
  (void)run_command(engine, "layout.toggle", glz::generic { { "name", "monocle" } });
  (void)run_command(engine, "layout.prev");
  return evaluate(engine, "globalThis.__layout_changes.join('|')")
    == "tiling>master_stack@tag:1::1|"
       "master_stack>monocle@tag:1::1|"
       "monocle>master_stack@tag:1::1|"
       "master_stack>tiling@tag:1::1";
}

bool test_official_layouts() {
  ScriptEngine engine;
  engine.update_snapshot(layout_snapshot({ 7, 8 }));
  auto plugin = std::string(URA_PLUGIN_DIR) + "/ura-layouts/index.js";
  if (auto status = engine.load_extension_file(plugin); !status)
    return false;

  auto first = drain_commands(engine, 500);
  if (!first)
    return false;
  auto win7 = geometry_for(*first, 7);
  auto win8 = geometry_for(*first, 8);
  if (
    !win7 || !win8 || win7->x != 10 || win7->y != 10 || win7->width != 485
    || win7->height != 580 || win8->x != 505 || win8->width != 485
  )
    return false;

  (void)run_command(engine, "layout.expand", glz::generic { { "step", 0.05 } });
  auto expanded = drain_commands(engine, 500);
  if (!expanded)
    return false;
  auto expanded7 = geometry_for(*expanded, 7);
  if (!expanded7 || expanded7->width != 534)
    return false;

  engine.update_snapshot(layout_snapshot({ 7, 8, 9, 10 }));
  engine.emit_event("window.map", glz::generic { { "id", 9 } });
  engine.emit_event("window.map", glz::generic { { "id", 10 } });
  if (!engine.wait_until_idle(1000ms))
    return false;
  auto four = drain_commands(engine, 500);
  if (!four)
    return false;
  auto four7 = geometry_for(*four, 7);
  if (!four7 || four7->width <= 0)
    return false;
  const auto four_before = four7->width;

  (void)run_command(engine, "layout.expand", glz::generic { { "step", 0.05 } });
  auto four_expanded = drain_commands(engine, 500);
  if (!four_expanded)
    return false;
  auto four_expanded7 = geometry_for(*four_expanded, 7);
  if (
    !four_expanded7
    || std::abs(four_expanded7->width - four_before - 48) > 1
  )
    return false;

  (void)run_command(
    engine,
    "layout.set",
    glz::generic { { "name", "master_stack" } }
  );
  auto master = drain_commands(engine, 500);
  if (!master)
    return false;
  auto master7 = geometry_for(*master, 7);
  auto master8 = geometry_for(*master, 8);
  if (
    !master7 || !master8 || master7->width != 534 || master8->x != 554
    || master8->width != 437 || master8->height != 187
  )
    return false;

  (void)run_command(engine, "layout.expand");
  auto master_expanded = drain_commands(engine, 500);
  if (!master_expanded)
    return false;
  auto master_expanded7 = geometry_for(*master_expanded, 7);
  if (!master_expanded7 || master_expanded7->width != 582)
    return false;

  (void)run_command(engine, "layout.set", glz::generic { { "name", "monocle" } });
  auto monocle = drain_commands(engine, 500);
  if (!monocle)
    return false;
  auto monocle7 = geometry_for(*monocle, 7);
  if (
    !monocle7 || monocle7->x != 10 || monocle7->y != 10
    || monocle7->width != 980 || monocle7->height != 580
  )
    return false;

  if (!expect(
        engine,
        R"JS(import ura from 'ura';
ura.runCommand("layout.next");
const next = ura.runCommand("layout.current").layout;
ura.runCommand("layout.prev");
const previous = ura.runCommand("layout.current").layout;
ura.runCommand("layout.set", { name: "tiling" });
ura.runCommand("layout.toggle", { name: "monocle" });
const toggled = ura.runCommand("layout.current").layout;
ura.runCommand("layout.toggle", { name: "monocle" });
const restored = ura.runCommand("layout.current").layout;
globalThis.__ura_eval_result = [next, previous, toggled, restored].join("|");
)JS",
        R"JS(floating|monocle|monocle|tiling)JS"
      ))
    return false;

  auto toggled = drain_commands(engine, 500);
  if (!toggled)
    return false;

  auto floating_snapshot = layout_snapshot({ 7, 8, 9, 10, 11 });
  floating_snapshot->windows.back().width = 200;
  floating_snapshot->windows.back().height = 100;
  engine.update_snapshot(floating_snapshot);
  (void)run_command(engine, "layout.set", glz::generic { { "name", "floating" } });
  drain_commands(engine, 200);
  engine.emit_event("window.map", glz::generic { { "id", 11 } });
  if (!engine.wait_until_idle(1000ms))
    return false;
  auto centered = drain_commands(engine, 500);
  if (!centered)
    return false;
  auto centered11 = geometry_for(*centered, 11);
  if (
    !centered11 || centered11->x != 400 || centered11->y != 250
    || centered11->width != 200 || centered11->height != 100
  )
    return false;

  auto focus_snapshot = layout_snapshot({ 7, 8 });
  focus_snapshot->windows[0].x = 10;
  focus_snapshot->windows[0].width = 485;
  focus_snapshot->windows[1].x = 505;
  focus_snapshot->windows[1].width = 485;
  engine.update_snapshot(focus_snapshot);
  (void)run_command(engine, "layout.set", glz::generic { { "name", "tiling" } });
  drain_commands(engine, 200);
  (void)run_command(engine, "layout.focus_right");
  auto focused = drain_commands(engine, 500);
  if (!focused)
    return false;
  for (const auto& command : *focused) {
    if (auto* focus = std::get_if<WindowFocus>(&command))
      return focus->id == 8;
  }
  return false;
}

bool test_official_animations() {
  auto plugin = std::string(URA_PLUGIN_DIR) + "/ura-animations/index.js";
  auto layouts = std::string(URA_PLUGIN_DIR) + "/ura-layouts/index.js";

  {
    ScriptEngine engine;
    auto code = "import { easings } from \"" + plugin
      + "\";\n"
        "const spring = easings.spring();\n"
        "globalThis.__ura_eval_result = [spring(0), spring(1), "
        "easings.easeOutCubic.join(',')].join('|');";
    if (!expect(engine, code, "0|1|0.33,1,0.68,1"))
      return false;
  }

  {
    ScriptEngine engine;
    engine.update_snapshot(layout_snapshot({ 7, 8 }));
    if (auto status = engine.load_extension_file(plugin); !status)
      return false;
    drain_commands(engine, 100);

    engine.update_snapshot(layout_snapshot({ 7, 8, 11 }));
    if (!expect(
          engine,
          R"JS(import ura from 'ura';
ura.window.get(11).setGeometry(10, 10, 100, 100);
globalThis.__ura_eval_result = "ok";
)JS",
          "ok"
        ))
      return false;
    auto opened = drain_commands(engine, 500);
    if (!opened)
      return false;
    auto open11 = geometry_for(*opened, 11);
    if (
      !open11 || !open11->from || !open11->from_opacity || !open11->opacity
      || *open11->from_opacity != 0.0 || *open11->opacity != 1.0
      || open11->from->x != 16 || open11->from->y != 16
      || open11->from->width != 88 || open11->from->height != 88
      || open11->duration != 200.0
    )
      return false;

    if (!expect(
          engine,
          R"JS(import ura from 'ura';
ura.window.get(11).setGeometry(20, 20, 100, 100);
globalThis.__ura_eval_result = "ok";
)JS",
          "ok"
        ))
      return false;
    auto moved = drain_commands(engine, 500);
    if (!moved)
      return false;
    auto move11 = geometry_for(*moved, 11);
    if (
      !move11 || move11->from || move11->from_opacity || move11->opacity
      || move11->duration != 200.0 || move11->easing.index() != 1
    )
      return false;

    engine.emit_event("window.pre_unmap", glz::generic { { "id", 11 } });
    if (!engine.wait_until_idle(1000ms))
      return false;
    auto closed = drain_commands(engine, 500);
    if (!closed)
      return false;
    auto close11 = geometry_for(*closed, 11);
    if (
      !close11 || !close11->opacity || *close11->opacity != 0.0
      || close11->x != 0 || close11->y != 0 || close11->width != 100
      || close11->duration != 200.0
    )
      return false;
  }

  {
    ScriptEngine engine;
    engine.update_snapshot(layout_snapshot({ 7 }));
    auto code = "import ura from 'ura';\n"
        "import animations from \"" + plugin
      + "\";\n"
        "globalThis.__anim = ura.use(animations, { slowdown: 2, "
        "window_open: { style: \"fade\" } });\n"
        "globalThis.__ura_eval_result = \"ok\";";
    if (!expect(engine, code, "ok"))
      return false;

    engine.update_snapshot(layout_snapshot({ 7, 8 }));
    if (!expect(
          engine,
          R"JS(import ura from 'ura';
ura.window.get(8).setGeometry(0, 0, 100, 100);
globalThis.__ura_eval_result = "ok";
)JS",
          "ok"
        ))
      return false;
    auto slow = drain_commands(engine, 500);
    if (!slow)
      return false;
    auto slow8 = geometry_for(*slow, 8);
    if (!slow8 || slow8->duration != 400.0 || !slow8->from)
      return false;

    if (!expect(
          engine,
          R"JS(import ura from 'ura';
globalThis.__anim.dispose();
globalThis.__ura_eval_result = "ok";
)JS",
          "ok"
        ))
      return false;

    engine.update_snapshot(layout_snapshot({ 7, 8, 9 }));
    if (!expect(
          engine,
          R"JS(import ura from 'ura';
ura.window.get(9).setGeometry(0, 0, 100, 100);
globalThis.__ura_eval_result = "ok";
)JS",
          "ok"
        ))
      return false;
    auto plain = drain_commands(engine, 500);
    if (!plain)
      return false;
    auto plain9 = geometry_for(*plain, 9);
    if (!plain9 || plain9->duration != 0.0 || plain9->from)
      return false;
  }

  {
    ScriptEngine engine;
    engine.update_snapshot(layout_snapshot({ 7 }));
    auto code = "import ura from 'ura';\n"
        "import animations from \"" + plugin
      + "\";\n"
        "ura.use(animations, { enabled: false });\n"
        "globalThis.__ura_eval_result = \"ok\";";
    if (!expect(engine, code, "ok"))
      return false;
    engine.update_snapshot(layout_snapshot({ 7, 8 }));
    if (!expect(
          engine,
          R"JS(import ura from 'ura';
ura.window.get(8).setGeometry(0, 0, 100, 100);
globalThis.__ura_eval_result = "ok";
)JS",
          "ok"
        ))
      return false;
    auto disabled = drain_commands(engine, 500);
    if (!disabled)
      return false;
    auto disabled8 = geometry_for(*disabled, 8);
    if (!disabled8 || disabled8->duration != 0.0 || disabled8->from)
      return false;
  }

  {
    ScriptEngine engine;
    engine.update_snapshot(layout_snapshot({ 7, 8 }));
    if (auto status = engine.load_extension_file(layouts); !status)
      return false;
    drain_commands(engine, 200);
    if (auto status = engine.load_extension_file(plugin); !status)
      return false;

    engine.update_snapshot(layout_snapshot({ 7, 8, 12 }));
    engine.emit_event("window.map", glz::generic { { "id", 12 } });
    if (!engine.wait_until_idle(1000ms))
      return false;
    auto combined = drain_commands(engine, 500);
    if (!combined)
      return false;
    auto all12 = geometries_for(*combined, 12);
    if (all12.empty())
      return false;
    bool animated_open = false;
    for (const auto& geometry : all12)
      if (geometry.from && geometry.from_opacity)
        animated_open = true;
    return animated_open;
  }
}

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
  else if (name == "tag-api")
    passed = test_tag_api();
  else if (name == "tag-marks")
    passed = test_tag_marks();
  else if (name == "output-tags")
    passed = test_output_tags();
  else if (name == "animation-fields")
    passed = test_animation_fields();
  else if (name == "transition-hook")
    passed = test_transition_hook();
  else if (name == "official-layouts")
    passed = test_official_layouts();
  else if (name == "official-animations")
    passed = test_official_animations();
  else if (name == "module-errors")
    passed = test_module_errors();
  else if (name == "easing-validation")
    passed = test_easing_validation();
  else if (name == "eval-isolation")
    passed = test_eval_isolation();
  else if (name == "spawn-commands")
    passed = test_spawn_commands();
  else if (name == "window-commands")
    passed = test_window_commands();
  else if (name == "keybind-chords")
    passed = test_keybind_chords();
  else if (name == "command-dispose")
    passed = test_command_dispose();
  else if (name == "use-scope")
    passed = test_use_scope();
  else if (name == "reload-from-disk")
    passed = test_reload_from_disk();
  else if (name == "init-script")
    passed = test_init_script();
  else if (name == "init-lookup")
    passed = test_init_lookup();
  else if (name == "init-errors")
    passed = test_init_errors();
  else if (name == "reload-validation")
    passed = test_reload_validation();
  else if (name == "listener-options")
    passed = test_listener_options();
  else if (name == "lifecycle-events")
    passed = test_lifecycle_events();
  else if (name == "layout-change-event")
    passed = test_layout_change_event();
  else if (name == "input-namespaces")
    passed = test_input_namespaces();
  else if (name == "env-namespace")
    passed = test_env_namespace();
  else if (name == "window-capabilities")
    passed = test_window_capabilities();
  else if (name == "regex-rules")
    passed = test_regex_rules();
  else if (name == "keybind-dispatch")
    passed = test_keybind_dispatch();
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
