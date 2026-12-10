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
