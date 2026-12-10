#include "script/engine.hpp"
#include "cli/init.hpp"
#include "script/runtime.hpp"

#include <algorithm>
#include <array>
#include <chrono>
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
using ura::WindowSetGeometry;
using ura::WindowSetOpacity;
using ura::WindowSetZIndex;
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
  )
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
  return table && table->keybinds.empty();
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

bool test_builtin_animations() {
  ScriptEngine engine;
  auto snapshot = std::make_shared<WorldSnapshot>();
  snapshot->windows = { WindowSnapshot {
    .id = 7,
    .app_id = "app",
    .title = "animated",
    .output = 1,
    .width = 200,
    .height = 100,
    .mapped = true,
    .opacity = 1.0,
    .tags = { "1" },
  } };
  snapshot->focused_window_id = 7;
  snapshot->focused_output_id = 1;
  engine.update_snapshot(snapshot);

  if (!expect(
        engine,
        R"JS(import ura from 'ura';
import animations, { easings } from 'ura/animations';
const spring = easings.spring();
globalThis.__easing_check = [
  easings.easeOutCubic.join(","),
  spring(0).toFixed(6),
  spring(1).toFixed(6),
].join("|");
globalThis.__animation_api = ura.use(animations, {
  duration: 80,
  easing: easings.easeOutCubic,
});
globalThis.__ura_eval_result = 'ok';)JS",
        "ok"
      ))
    return false;
  if (!expect(
        engine,
        "globalThis.__easing_check",
        "0.33,1,0.68,1|0.000000|1.000000"
      ))
    return false;

  engine.drain_commands();
  engine.emit_event("window.map", glz::generic { { "id", 7 } });
  if (!engine.wait_until_idle(1000ms))
    return false;
  auto commands = drain_commands(engine);
  if (!commands || commands->size() != 2)
    return false;
  auto* hide = std::get_if<WindowSetOpacity>(&(*commands)[0]);
  auto* show = std::get_if<WindowSetOpacity>(&(*commands)[1]);
  if (
    !hide || hide->id != 7 || hide->opacity != 0.0 || !show || show->id != 7
    || show->opacity != 1.0 || show->duration != 80
  )
    return false;
  auto* easing = std::get_if<std::array<float, 4>>(&show->easing);
  if (!easing || (*easing)[0] != 0.33f || (*easing)[3] != 1.0f)
    return false;

  engine.drain_commands();
  engine.emit_event("window.map", glz::generic { { "id", 7 } });
  if (!engine.wait_until_idle(1000ms))
    return false;
  if (!engine.drain_commands().empty())
    return false;

  snapshot->windows[0].mapped = true;
  snapshot->windows[0].opacity = 1.0;
  engine.update_snapshot(snapshot);
  engine.drain_commands();
  engine.emit_event("window.pre_unmap", glz::generic { { "id", 7 } });
  if (!engine.wait_until_idle(1000ms))
    return false;
  commands = drain_commands(engine);
  if (!commands || commands->size() != 1)
    return false;
  hide = std::get_if<WindowSetOpacity>(&commands->front());
  return hide && hide->id == 7 && hide->opacity == 0.0 && hide->duration == 80;
}

bool test_builtin_layouts() {
  ScriptEngine engine;
  auto snapshot = std::make_shared<WorldSnapshot>();
  snapshot->outputs = { OutputSnapshot {
    .id = 1,
    .name = "test-output",
    .width = 1000,
    .height = 600,
    .usable_width = 1000,
    .usable_height = 600,
    .scale = 1.0,
    .focused = true,
    .tags = { "1" },
  } };
  snapshot->windows = {
    WindowSnapshot {
      .id = 7,
      .app_id = "left",
      .title = "left",
      .output = 1,
      .x = 10,
      .y = 10,
      .width = 485,
      .height = 580,
      .mapped = true,
      .tags = { "1" },
    },
    WindowSnapshot {
      .id = 8,
      .app_id = "right",
      .title = "right",
      .output = 1,
      .x = 505,
      .y = 10,
      .width = 485,
      .height = 580,
      .mapped = true,
      .tags = { "1" },
    },
  };
  snapshot->focused_window_id = 7;
  snapshot->focused_output_id = 1;
  engine.update_snapshot(snapshot);

  if (!expect(
        engine,
        R"JS(import ura from 'ura';
import tiling, { monocle, floating } from 'ura/layouts';
globalThis.__layout_exports = [
  typeof tiling,
  typeof monocle,
  typeof floating,
].join(",");
globalThis.__layout_api = ura.use(tiling, {
  inner: 10,
  outer: 10,
  animation: { duration: 0 },
});
globalThis.__ura_eval_result = 'ok';)JS",
        "ok"
      ))
    return false;
  if (!expect(
        engine,
        "globalThis.__layout_exports",
        "function,function,function"
      ))
    return false;

  auto commands = drain_commands(engine);
  if (!commands || commands->size() != 2)
    return false;
  auto* left = std::get_if<WindowSetGeometry>(&(*commands)[0]);
  auto* right = std::get_if<WindowSetGeometry>(&(*commands)[1]);
  if (
    !left || left->id != 7 || left->x != 10 || left->y != 10
    || left->width != 485 || left->height != 580 || !right || right->id != 8
    || right->x != 505 || right->y != 10 || right->width != 485
    || right->height != 580
  )
    return false;

  run_command(engine, "layout.expand", glz::generic { { "ratio", 0.1 } });
  commands = drain_commands(engine);
  if (!commands || commands->size() != 2)
    return false;
  left = std::get_if<WindowSetGeometry>(&(*commands)[0]);
  right = std::get_if<WindowSetGeometry>(&(*commands)[1]);
  if (
    !left || left->width != 508 || !right || right->width != 462
    || right->x != 528
  )
    return false;

  run_command(engine, "layout.shrink", glz::generic { { "ratio", 0.1 } });
  commands = drain_commands(engine);
  if (!commands || commands->size() != 2)
    return false;
  left = std::get_if<WindowSetGeometry>(&(*commands)[0]);
  right = std::get_if<WindowSetGeometry>(&(*commands)[1]);
  if (!left || left->width != 485 || !right || right->width != 485)
    return false;

  run_command(engine, "layout.toggle-monocle");
  commands = drain_commands(engine);
  if (!commands || commands->size() != 2)
    return false;
  auto* raised = std::get_if<WindowSetZIndex>(&(*commands)[0]);
  auto* full = std::get_if<WindowSetGeometry>(&(*commands)[1]);
  if (
    !raised || raised->id != 7 || raised->z_index != 1 || !full || full->id != 7
    || full->x != 0 || full->y != 0 || full->width != 1000
    || full->height != 600
  )
    return false;

  run_command(engine, "layout.toggle-monocle");
  commands = drain_commands(engine);
  if (!commands || commands->size() != 3)
    return false;
  raised = std::get_if<WindowSetZIndex>(&(*commands)[0]);
  left = std::get_if<WindowSetGeometry>(&(*commands)[1]);
  right = std::get_if<WindowSetGeometry>(&(*commands)[2]);
  if (
    !raised || raised->z_index != 0 || !left || left->width != 485 || !right
    || right->width != 485
  )
    return false;

  if (!expect(
        engine,
        R"JS(import ura from 'ura';
ura.runCommand("layout.focus-right");
globalThis.__ura_eval_result = 'focused';)JS",
        "focused"
      ))
    return false;
  commands = drain_commands(engine);
  if (!commands || commands->size() != 1)
    return false;
  auto* focus = std::get_if<WindowFocus>(&commands->front());
  if (!focus || focus->id != 8)
    return false;

  if (!expect(
        engine,
        R"JS(import ura from 'ura';
globalThis.__layout_api.dispose();
globalThis.__ura_eval_result = 'disposed';)JS",
        "disposed"
      ))
    return false;
  auto status = engine.status();
  for (const auto& name : status.commands)
    if (name.starts_with("layout."))
      return false;

  engine.drain_commands();
  engine.emit_event("window.map", glz::generic { { "id", 7 } });
  if (!engine.wait_until_idle(1000ms))
    return false;
  return engine.drain_commands().empty();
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
  return info.active_extensions == 1
    && std::find(
         info.commands.begin(),
         info.commands.end(),
         "layout.toggle-monocle"
       )
    != info.commands.end();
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
    && types.find("declare module \"ura/layouts\"") != std::string_view::npos
    && types.find("declare module \"ura/animations\"")
    != std::string_view::npos;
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
  else if (name == "builtin-animations")
    passed = test_builtin_animations();
  else if (name == "builtin-layouts")
    passed = test_builtin_layouts();
  else if (name == "init-script")
    passed = test_init_script();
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
