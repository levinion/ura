#include "script/engine.hpp"
#include "test_script_host.hpp"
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
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <mutex>
#include <optional>
#include <sys/stat.h>
#include <string>
#include <string_view>
#include <thread>
#include <unistd.h>

namespace {

using namespace std::chrono_literals;
using ura::test::RecordedAction;
using ura::test::CompositorReload;
using ura::OutputInfo;
using ura::test::RegisterKeybindTable;
using ura::test::TestEngine;
using ura::test::SpawnProcess;
using ura::test::WindowClose;
using ura::test::WindowFocus;
using ura::test::CursorSetShape;
using ura::test::CursorSetTheme;
using ura::test::CursorSetVisible;
using ura::test::EnvSet;
using ura::test::EnvUnset;
using ura::test::IdleAddTimeout;
using ura::test::IdleClearTimeouts;
using ura::test::IdleNotifyActivity;
using ura::test::IdleRemoveTimeout;
using ura::test::IdleSetInhibitor;
using ura::test::InputSetKeyboard;
using ura::test::InputSetPointer;
using ura::test::InputSetTouchpad;
using ura::test::WindowBeginMove;
using ura::test::WindowBeginResize;
using ura::test::WindowSetBorderColor;
using ura::test::WindowSetFullscreen;
using ura::test::WindowSetGeometry;
using ura::test::WindowSwapOrder;
using ura::test::WindowMoveBefore;
using ura::test::WindowSetCornerRadius;
using ura::test::WindowSetOpacity;
using ura::test::WindowSetRotation;
using ura::test::WindowSetTags;
using ura::test::WindowSetZIndex;
using ura::test::OutputSelectTags;
using ura::test::OutputSetDpms;
using ura::WindowInfo;
using ura::test::WorldState;

std::string evaluate(
  TestEngine& engine,
  std::string code,
  std::chrono::milliseconds timeout = 2000ms
) {
  auto result = engine.eval(code, timeout);
  return result ? *result : result.error().message;
}

bool expect(TestEngine& engine, std::string code, std::string_view expected) {
  return evaluate(engine, std::move(code)) == expected;
}

std::optional<std::vector<RecordedAction>>
take_actions(TestEngine& engine, int = 0) {
  return engine.take_actions();
}

std::optional<WindowSetGeometry> geometry_for_opt(
  const std::vector<RecordedAction>& commands,
  uint64_t id
) {
  for (const auto& command : commands)
    if (auto* geom = std::get_if<WindowSetGeometry>(&command);
        geom && geom->id == id)
      return *geom;
  return {};
}

std::string
run_command(TestEngine& engine, std::string name, glz::generic args = {}) {
  auto result = engine.run_command(name, args);
  if (!result)
    return result.error().message;
  std::string text;
  if (glz::write_json(*result, text))
    return {};
  return text;
}
void write_text(const std::filesystem::path& path, std::string_view text) {
  std::filesystem::create_directories(path.parent_path());
  std::ofstream file(path);
  file << text;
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
bool test_eval_isolation() {
  TestEngine engine;
  if (!expect(engine, "1 + 2", "3") || !expect(engine, "6 * 7", "42"))
    return false;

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

bool test_interrupt() {
  TestEngine engine;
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
bool test_direct_queries() {
  TestEngine engine;
  auto state = std::make_shared<WorldState>();
  WindowInfo first {
    .id = 7,
    .app_id = "app",
    .title = "focused",
    .output = 1,
    .x = 10,
    .y = 20,
    .width = 100,
    .height = 50,
    .focused = true,
    .mapped = true,
    .tags = { ":1" },
  };
  WindowInfo second {
    .id = 9,
    .app_id = "other",
    .title = "other",
    .output = 1,
    .x = 200,
    .y = 30,
    .width = 120,
    .height = 60,
    .mapped = true,
    .tags = { ":1" },
  };
  OutputInfo output {
    .id = 1,
    .name = "DP-1",
    .x = 0,
    .y = 0,
    .width = 1920,
    .height = 1080,
    .usable_width = 1920,
    .usable_height = 1080,
    .scale = 1.0,
    .focused = true,
    .dpms = true,
    .tags = { ":1" },
  };
  state->windows = { first, second };
  state->outputs = { output };
  state->focused_window_id = 7;
  state->focused_output_id = 1;
  state->cursor_x = 150.5;
  state->cursor_y = 225.25;
  state->cursor_visible = true;
  state->idle = false;
  engine.set_state(state);

  if (!expect(
        engine,
        R"JS(import ura from 'ura';
const pos = ura.cursor.pos();
globalThis.__ura_eval_result = [
  ura.window.all().length,
  ura.window.get(9)?.app_id,
  ura.window.get(999) === null,
  ura.window.focused()?.id,
  ura.output.all().length,
  ura.output.get(1)?.name,
  ura.output.focused()?.name,
  pos.x,
  pos.y,
  ura.cursor.isVisible(),
  ura.idle.isIdle(),
].join('|');
)JS",
        "2|other|true|7|1|DP-1|DP-1|150.5|225.25|true|false"
      ))
    return false;

  // Live host changes are visible immediately on the next JS query without
  // rebuilding or publishing any snapshot.
  engine.host.state.cursor_visible = false;
  engine.host.state.idle = true;
  engine.host.state.focused_window_id = 9;
  if (!expect(
        engine,
        R"JS(import ura from 'ura';
globalThis.__ura_eval_result = [
  ura.window.focused()?.id,
  ura.cursor.isVisible(),
  ura.idle.isIdle(),
].join('|');
)JS",
        "9|false|true"
      ))
    return false;

  if (!expect(
        engine,
        "import ura from 'ura'; ura.window.focused().close(); "
        "globalThis.__ura_eval_result = 'closed';",
        "closed"
      ))
    return false;

  auto actions = engine.take_actions();
  if (!actions || actions->size() != 1)
    return false;
  auto* close = std::get_if<WindowClose>(&actions->front());
  return close && close->id == 9;
}
bool test_spawn_commands() {
  TestEngine engine;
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

  auto commands = take_actions(engine);
  if (!commands || commands->size() != 2)
    return false;
  auto* list = std::get_if<SpawnProcess>(&commands->at(0));
  auto* single = std::get_if<SpawnProcess>(&commands->at(1));
  if (!list || !single)
    return false;
  return list->argv == std::vector<std::string> { "foot", "-a", "term" }
    && single->argv == std::vector<std::string> { "foot" };
}
bool test_scoped_shell_api() {
  TestEngine engine;
  if (!expect(
        engine,
        R"JS(import ura, { createExtensionApi } from 'ura';
const scoped = createExtensionApi('scoped-shell');
globalThis.__scoped_shell_type = typeof scoped.shell;
globalThis.__use_handle = ura.use((ura) => {
  globalThis.__use_shell_type = typeof ura.shell;
  ura.registerKeybinds({
    "super+s": () => ura.shell("echo hi"),
  });
});
globalThis.__ura_eval_result = 'ok';
)JS",
        "ok"
      ))
    return false;
  if (!expect(
        engine,
        "globalThis.__scoped_shell_type + '/' + globalThis.__use_shell_type",
        "function/function"
      ))
    return false;

  auto actions = take_actions(engine, 500);
  if (!actions)
    return false;
  std::string keybind_command;
  for (const auto& action : *actions) {
    if (auto* table = std::get_if<RegisterKeybindTable>(&action)) {
      for (const auto& spec : table->keybinds) {
        if (spec.mods == "super" && spec.key == "s")
          keybind_command = spec.command;
      }
    }
  }
  if (keybind_command.empty())
    return false;

  // Dispatch the keybind through the script keybind path; the callback's
  // ura.shell must emit ["sh", "-c", "echo hi"].
  hierro::World world;
  auto& state = world.ensure_resource<ura::ScriptState>();
  state.engine_alias = engine.raw();
  auto id = ura::util::get_keybinding_id("super+s");
  if (!id)
    return false;
  state.keybinds.clear();
  state.keybinds[*id] = ura::ScriptState::KeybindBinding {
    .command = keybind_command,
  };
  if (!ura::dispatch_script_keybinding(world, *id))
    return false;
  auto dispatched = take_actions(engine);
  if (!dispatched || dispatched->size() != 1)
    return false;
  auto* spawn = std::get_if<SpawnProcess>(&dispatched->front());
  return spawn
    && spawn->argv == std::vector<std::string> { "sh", "-c", "echo hi" };
}
bool test_easing_validation() {
  TestEngine engine;
  auto snapshot = std::make_shared<WorldState>();
  WindowInfo window {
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
  engine.set_state(snapshot);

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

  auto commands = take_actions(engine);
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
bool test_extension_lifecycle() {
  auto path = write_extension();
  TestEngine engine;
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

  auto command = engine.run_command("greet", glz::generic { { "name", "ura" } });
  if (!command || !command->is_string() || command->get<std::string>() != "hello ura")
    return false;

  engine.host.take_actions();
  engine.emit_event("window.open", glz::generic { { "id", 11 } });
  if (!engine.wait_until_idle(1000ms))
    return false;
  auto events = engine.host.take_actions();
  if (events.empty())
    return false;
  auto* notify = std::get_if<ura::test::Notify>(&events.front());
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

  engine.host.take_actions();
  engine.emit_event("window.open", glz::generic { { "id", 12 } });
  if (!engine.wait_until_idle(1000ms))
    return false;
  auto remaining = engine.host.take_actions();
  return remaining.size() == 1
    && std::holds_alternative<ura::test::Notify>(remaining.front());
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
  TestEngine engine(options);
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
bool test_module_errors() {
  TestEngine engine;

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
bool test_window_commands() {
  TestEngine engine;
  auto snapshot = std::make_shared<WorldState>();
  snapshot->windows = { WindowInfo {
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
  engine.set_state(snapshot);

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

  auto commands = take_actions(engine);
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
  commands = take_actions(engine);
  if (!commands || commands->size() != 1)
    return false;
  auto* move = std::get_if<ura::test::WindowMove>(&commands->front());
  if (!move)
    return false;
  auto* bezier = std::get_if<std::array<float, 4>>(&move->easing);
  return bezier && (*bezier)[0] == 0.25f && (*bezier)[3] == 1.0f;
}
bool test_keybind_chords() {
  TestEngine engine;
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

  auto commands = take_actions(engine);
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

  auto opts_commands = take_actions(engine);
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
  commands = take_actions(engine);
  if (!commands || commands->size() != 1)
    return false;
  table = std::get_if<RegisterKeybindTable>(&commands->front());
  // Disposing the first scope leaves the options scope's bindings in place.
  return table && table->keybinds.size() == 3;
}
bool test_keybind_dispatch() {
  TestEngine engine;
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

  (void)take_actions(engine, 500);

  hierro::World world;
  auto& state = world.ensure_resource<ura::ScriptState>();
  state.engine_alias = engine.raw();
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
bool test_layout_standalone() {
  TestEngine engine;
  engine.set_state(std::shared_ptr<const WorldState>([] {
    auto snapshot = std::make_shared<WorldState>();
    snapshot->outputs = { OutputInfo {
      .id = 1,
      .name = "OUT-1",
      .width = 1000,
      .height = 600,
      .usable_width = 1000,
      .usable_height = 600,
      .focused = true,
      .tags = { ":1" },
    } };
    auto window = [](uint64_t id, int x) {
      return WindowInfo {
        .id = id,
        .app_id = "app",
        .title = "app",
        .output = 1,
        .x = static_cast<double>(x),
        .y = 0,
        .width = 200,
        .height = 100,
        .mapped = true,
        .tags = { ":1" },
      };
    };
    snapshot->windows = { window(7, 0), window(8, 300), window(9, 600) };
    snapshot->focused_window_id = 7;
    snapshot->focused_output_id = 1;
    return snapshot;
  }()));

  // No strategies registered: list is empty, retile is a no-op, and
  // directional focus still works geometrically.
  if (!expect(
        engine,
        "import ura from 'ura';"
        " globalThis.__ura_eval_result = JSON.stringify(ura.layout.list());",
        "[]"
      ))
    return false;
  if (!expect(
        engine,
        "import ura from 'ura';"
        " ura.layout.retile();"
        " ura.layout.focus('right');"
        " globalThis.__ura_eval_result = 'ok';",
        "ok"
      ))
    return false;
  auto focused = take_actions(engine, 500);
  if (!focused)
    return false;
  bool saw_focus_right = false;
  for (auto& command : *focused)
    if (auto* focus = std::get_if<WindowFocus>(&command))
      saw_focus_right = focus->id == 8;
  if (!saw_focus_right)
    return false;

  // A custom strategy registers, tiles, and unregisters cleanly.
  if (!expect(
        engine,
        R"JS(import ura from 'ura';
globalThis.__solo = ura.layout.register({
  name: 'solo',
  arrange(ctx) {
    const rects = new Map();
    for (const window of ctx.windows)
      rects.set(window.id, { x: 5, y: 5, width: 50, height: 50 });
    return rects;
  },
  actions: {
    ping2() { return true; },
  },
});
ura.layout.set('solo');
globalThis.__ura_eval_result = ura.layout.list().join(',');
)JS",
        "solo"
      ))
    return false;
  auto tiled = take_actions(engine, 500);
  if (!tiled)
    return false;
  if (
    engine.host.layout_batch_calls != 1
    || engine.host.layout_batch_sizes.back() != 3
  )
    return false;
  auto geom7 = geometry_for_opt(*tiled, 7);
  if (!geom7 || geom7->x != 5 || geom7->width != 50)
    return false;
  auto status = engine.status();
  if (std::find(status.commands.begin(), status.commands.end(), "layout.ping2")
      == status.commands.end())
    return false;
  if (!expect(
        engine,
        "globalThis.__solo.dispose();"
        " globalThis.__ura_eval_result = 'ok';",
        "ok"
      ))
    return false;
  (void)take_actions(engine, 500);
  status = engine.status();
  if (std::find(status.commands.begin(), status.commands.end(), "layout.ping2")
      != status.commands.end())
    return false;

  // Scoped registration is torn down with the scope.
  if (!expect(
        engine,
        R"JS(import { createExtensionApi } from 'ura';
const api = createExtensionApi('layout-scope-test');
globalThis.__scoped = api.use((u) => {
  u.layout.register({
    name: 'temp',
    arrange: () => new Map(),
    actions: { zap: () => true },
  });
  return {};
});
import ura from 'ura';
ura.layout.set('temp');
globalThis.__ura_eval_result = ura.layout.list().join(',');
)JS",
        "temp"
      ))
    return false;
  (void)take_actions(engine, 500);
  status = engine.status();
  if (std::find(status.commands.begin(), status.commands.end(), "layout.zap")
      == status.commands.end())
    return false;
  if (!expect(
        engine,
        "globalThis.__scoped.dispose();"
        " globalThis.__ura_eval_result = 'ok';",
        "ok"
      ))
    return false;
  (void)take_actions(engine, 500);
  status = engine.status();
  return std::find(status.commands.begin(), status.commands.end(), "layout.zap")
    == status.commands.end();
}

bool test_animation_standalone() {
  TestEngine engine;
  engine.set_state(std::shared_ptr<const WorldState>([] {
    auto snapshot = std::make_shared<WorldState>();
    snapshot->outputs = { OutputInfo {
      .id = 1,
      .name = "OUT-1",
      .width = 1000,
      .height = 600,
      .usable_width = 1000,
      .usable_height = 600,
      .focused = true,
      .tags = { ":1" },
    } };
    snapshot->windows = { WindowInfo {
      .id = 7,
      .app_id = "app",
      .title = "app",
      .output = 1,
      .width = 100,
      .height = 100,
      .mapped = true,
      .tags = { ":1" },
    } };
    snapshot->focused_window_id = 7;
    snapshot->focused_output_id = 1;
    return snapshot;
  }()));

  // Disabled out of the box; easings are built in.
  if (!expect(
        engine,
        "import ura from 'ura';"
        " globalThis.__ura_eval_result = String(ura.animation.isEnabled())"
        " + '/' + ura.animation.easings.easeOutCubic.join(',');",
        "false/0.33,1,0.68,1"
      ))
    return false;
  if (!expect(
        engine,
        R"JS(import ura from 'ura';
ura.animation.registerStyle('mine', {
  open(to, settings, base) {
    return { ...base, from: { ...to, width: 33 } };
  },
  close(from, settings, base) {
    return { ...base, from: { ...from, width: 33 } };
  },
});
ura.animation.configure({ window_open: { style: 'mine' } });
globalThis.__ura_eval_result = [
  String(ura.animation.isEnabled()),
  ura.animation.listStyles().join(','),
].join('/');
)JS",
        "true/mine"
      ))
    return false;

  // Runtime animation commands report structured status.
  auto status_json = run_command(engine, "animation.status");
  if (status_json.find("\"enabled\":true") == std::string::npos
      || status_json.find("\"mine\"") == std::string::npos)
    return false;
  if (run_command(engine, "animation.list_styles") != "[\"mine\"]")
    return false;
  if (run_command(engine, "animation.toggle") != "{\"enabled\":false}")
    return false;
  if (run_command(engine, "animation.enable") != "{\"enabled\":true}")
    return false;

  // The custom style drives the open animation for a new window.
  engine.set_state(std::shared_ptr<const WorldState>([] {
    auto snapshot = std::make_shared<WorldState>();
    snapshot->outputs = { OutputInfo {
      .id = 1,
      .name = "OUT-1",
      .width = 1000,
      .height = 600,
      .usable_width = 1000,
      .usable_height = 600,
      .focused = true,
      .tags = { ":1" },
    } };
    snapshot->windows = {
      WindowInfo {
        .id = 7, .app_id = "app", .title = "app", .output = 1,
        .width = 100, .height = 100, .mapped = true, .tags = { ":1" },
      },
      WindowInfo {
        .id = 11, .app_id = "app", .title = "app", .output = 1,
        .x = 10, .y = 10, .width = 100, .height = 100,
        .mapped = true, .tags = { ":1" },
      },
    };
    snapshot->focused_window_id = 7;
    snapshot->focused_output_id = 1;
    return snapshot;
  }()));
  engine.emit_event("window.map", glz::generic { { "id", 11 }, { "initial", true } });
  if (!engine.wait_until_idle(1000ms))
    return false;
  auto opened = take_actions(engine, 500);
  if (!opened)
    return false;
  auto geom11 = geometry_for_opt(*opened, 11);
  return geom11 && geom11->from && geom11->from->width == 33;
}

bool test_runtime_commands() {
  TestEngine engine;
  engine.set_state(std::shared_ptr<const WorldState>([] {
    auto snapshot = std::make_shared<WorldState>();
    snapshot->windows = {
      WindowInfo {
        .id = 5,
        .app_id = "app",
        .title = "t",
        .output = 1,
        .x = 10,
        .y = 20,
        .width = 300,
        .height = 200,
        .focused = true,
        .mapped = true,
        .opacity = 1.0,
        .corner_radius = 4.f,
        .tags = { ":1" },
      },
    };
    snapshot->outputs = {
      OutputInfo {
        .id = 1,
        .name = "eDP-1",
        .width = 1000,
        .height = 600,
        .usable_width = 1000,
        .usable_height = 562,
        .focused = true,
        .tags = { ":1" },
      },
    };
    snapshot->focused_window_id = 5;
    snapshot->focused_output_id = 1;
    return snapshot;
  }()));

  // All default runtime commands are registered out of the box.
  auto status = engine.status();
  for (const auto* name : {
         "window.list", "window.focused", "window.focus", "window.close",
         "window.toggle_fullscreen", "window.toggle_floating",
         "window.set_tags", "output.list", "output.focused",
         "output.set_tags", "output.restore_tags", "compositor.quit",
         "compositor.reload", "compositor.keybinds",
       }) {
    if (std::find(status.commands.begin(), status.commands.end(), name)
        == status.commands.end())
      return false;
  }

  // Structured returns through the IPC wrapper: objects/arrays are
  // real JSON, void handlers yield {"ok":true}, strings stay quoted
  // at the engine boundary (the IPC layer unquotes them).
  if (!expect(
        engine,
        "import ura from 'ura';"
        " ura.registerCommands({"
        "  'test.void': () => {},"
        "  'test.obj': () => ({ a: 1, b: [2, 3] }),"
        "  'test.str': () => 'hello',"
        " });"
        " globalThis.__ura_eval_result = 'ok';",
        "ok"
      ))
    return false;
  if (run_command(engine, "test.void") != "{\"ok\":true}")
    return false;
  if (run_command(engine, "test.obj") != "{\"a\":1,\"b\":[2,3]}")
    return false;
  if (run_command(engine, "test.str") != "\"hello\"")
    return false;

  // Default command behavior against the snapshot fixture.
  if (!expect(
        engine,
        R"JS(import ura from 'ura';
const list = ura.runCommand('window.list');
const focused = ura.runCommand('window.focused');
const outputs = ura.runCommand('output.list');
const focused_out = ura.runCommand('output.focused');
globalThis.__ura_eval_result = [
  list.length, list[0].app_id, list[0].corner_radius,
  focused.id, focused.focused,
  outputs.length, outputs[0].name, outputs[0].dpms,
  focused_out.name,
].join('/');
)JS",
        "1/app/4/5/true/1/eDP-1/true/eDP-1"
      ))
    return false;
  if (!expect(
        engine,
        R"JS(import ura from 'ura';
let err = '';
try { ura.runCommand('window.focus', {}); } catch (e) { err = e.message; }
let err2 = '';
try { ura.runCommand('window.focus', { id: 99 }); } catch (e) { err2 = e.message; }
globalThis.__ura_eval_result = err + '/' + err2;
)JS",
        "window.focus: missing window id/window.focus: window 99 not found"
      ))
    return false;

  auto focus_cmds = take_actions(engine, 500);
  (void)focus_cmds;
  if (!expect(
        engine,
        "import ura from 'ura';"
        " ura.runCommand('window.focus', { id: 5 });"
        " ura.runCommand('window.set_tags', [5, 'web:2']);"
        " ura.runCommand('output.set_tags', { tags: [':2'] });"
        " ura.runCommand('compositor.keybinds');"
        " globalThis.__ura_eval_result = 'ok';",
        "ok"
      ))
    return false;
  auto applied = take_actions(engine, 500);
  if (!applied)
    return false;
  bool saw_focus = false;
  bool saw_tags = false;
  for (auto& command : *applied) {
    if (auto* focus = std::get_if<WindowFocus>(&command))
      saw_focus = focus->id == 5;
    if (auto* tags = std::get_if<WindowSetTags>(&command))
      saw_tags = tags->id == 5 && tags->tags.size() == 1
        && tags->tags[0] == "web:2";
  }
  if (!saw_focus || !saw_tags)
    return false;

  // User registration overrides a default runtime command by name.
  if (!expect(
        engine,
        "import ura from 'ura';"
        " ura.registerCommand('window.list', () => 'custom');"
        " globalThis.__ura_eval_result = String(ura.runCommand('window.list'));",
        "custom"
      ))
    return false;
  return true;
}

bool test_command_dispose() {
  TestEngine engine;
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
  if (std::find(status.commands.begin(), status.commands.end(), "temporary")
      != status.commands.end())
    return false;

  // Shorthand handler form, batch registration, and single-dispose
  // unregistration of the whole batch (global scope).
  if (!expect(
        engine,
        R"JS(import ura from 'ura';
const single = ura.registerCommand('short.ping', () => 'pong');
const batch = ura.registerCommands({
  'batch.a': () => 'A',
  'batch.b': { description: 'bee', handler: () => 'B' },
});
let out = [
  ura.runCommand('short.ping'),
  ura.runCommand('batch.a'),
  ura.runCommand('batch.b'),
].join('/');
batch.dispose();
let after = 'still-registered';
try {
  ura.runCommand('batch.a');
} catch {
  after = 'disposed';
}
single.dispose();
globalThis.__ura_eval_result = out + '/' + after;)JS",
        "pong/A/B/disposed"
      ))
    return false;

  // Scoped batch registration through a plugin handle.
  if (!expect(
        engine,
        R"JS(import ura from 'ura';
const api = ura.use((u) => {
  u.registerCommands({ 'scoped.batch': () => 'S' });
  return {};
});
const scoped = ura.runCommand('scoped.batch');
api.dispose();
let after = 'still-registered';
try {
  ura.runCommand('scoped.batch');
} catch {
  after = 'disposed';
}
globalThis.__ura_eval_result = scoped + '/' + after;)JS",
        "S/disposed"
      ))
    return false;

  status = engine.status();
  return std::find(status.commands.begin(), status.commands.end(), "batch.a")
    == status.commands.end();
}
bool test_use_scope() {
  TestEngine engine;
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

  if (run_command(engine, "scoped-outer") != "\"outer\"")
    return false;
  if (run_command(engine, "scoped-nested") != "\"nested\"")
    return false;

  engine.host.take_actions();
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

  engine.host.take_actions();
  engine.emit_event("window.open", glz::generic { { "id", 11 } });
  if (!engine.wait_until_idle(1000ms))
    return false;
  return engine.host.take_actions().empty();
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
  TestEngine engine;
  if (auto status = engine.load_extension_file(extension.string()); !status) {
    std::filesystem::remove_all(root);
    return false;
  }
  if (run_command(engine, "hot") != "\"one\"") {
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
  return info.active_extensions == 1 && updated == "\"two\"";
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

  TestEngine engine;
  if (auto status = engine.load_extension_file(init.string()); !status) {
    std::filesystem::remove_all(root);
    return false;
  }
  if (run_command(engine, "probe") != "\"ok\"") {
    std::filesystem::remove_all(root);
    return false;
  }
  // Drop the initial registration commands (keybind table) so the staged
  // leak check below only sees commands queued by the failed reload.
  (void)take_actions(engine, 300);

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
    || after_missing.active_extensions != 1 || missing_command != "\"ok\""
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
    || after_syntax.active_extensions != 1 || syntax_command != "\"ok\""
  ) {
    std::filesystem::remove_all(root);
    return false;
  }

  // Runtime throw inside the default export: compile-only validation used
  // to miss this and tear the live realm down. The staged realm must be
  // discarded whole: no staged keybind table reaches the compositor and the
  // old command keeps answering.
  write_text(
    init,
    "export default function (ura) {\n"
    "  ura.registerCommand('probe', { handler: () => 'staged' });\n"
    "  ura.registerKeybind('super+x', () => {});\n"
    "  throw new Error('init exploded');\n"
    "}\n"
  );
  auto exploded = engine.reload();
  auto after_exploded = engine.status();
  auto exploded_command = run_command(engine, "probe");
  auto stray = take_actions(engine, 300);
  bool staged_leaked = false;
  if (stray) {
    for (auto& command : *stray)
      if (std::get_if<RegisterKeybindTable>(&command))
        staged_leaked = true;
  }
  if (
    exploded
    || after_exploded.last_error.find("init exploded") == std::string::npos
    || after_exploded.active_extensions != 1
    || exploded_command != "\"ok\"" || staged_leaked
  ) {
    std::filesystem::remove_all(root);
    return false;
  }

  // Async throw after an await: the staged realm must reject the same way
  // instead of silently swapping in a half-registered extension.
  write_text(
    init,
    "export default async function (ura) {\n"
    "  ura.registerCommand('probe', { handler: () => 'staged-async' });\n"
    "  await Promise.resolve();\n"
    "  throw new Error('async init exploded');\n"
    "}\n"
  );
  auto async_exploded = engine.reload();
  auto after_async = engine.status();
  auto async_command = run_command(engine, "probe");
  if (
    async_exploded
    || after_async.last_error.find("async init exploded") == std::string::npos
    || after_async.active_extensions != 1 || async_command != "\"ok\""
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
  return reloaded && value == "\"updated\"";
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

bool test_init_script() {
  auto path = std::filesystem::temp_directory_path()
    / ("ura-init-script-" + std::to_string(getpid()) + ".js");
  write_text(path, ura::cli::init_js());
  TestEngine engine;
  auto status = engine.load_extension_file(path.string());
  std::filesystem::remove(path);
  if (!status)
    return false;
  auto info = engine.status();
  return info.active_extensions == 1 && info.last_error.empty();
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
  auto async_throw = root / "async-throw.js";
  write_text(
    async_throw,
    "export default async function () {\n"
    "  await Promise.resolve();\n"
    "  throw new Error('async exploded');\n"
    "}\n"
  );

  // A FIFO in place of a module must fail fast instead of blocking the
  // worker thread in read_file forever.
  auto fifo_path = root / "fifo.js";
  std::filesystem::create_directories(root);
  if (::mkfifo(fifo_path.c_str(), 0600) != 0) {
    std::filesystem::remove_all(root);
    return false;
  }

  TestEngine engine;
  auto first = engine.load_extension_file(missing_import.string());
  auto second = engine.load_extension_file(top_level_throw.string());
  auto third = engine.load_extension_file(async_throw.string());
  auto fourth = engine.load_extension_file(fifo_path.string());
  auto info = engine.status();
  std::filesystem::remove_all(root);
  if (first || second || third || fourth || info.last_error.empty())
    return false;
  if (fourth.error().message.find("fifo.js") == std::string::npos)
    return false;
  return first.error().message.find("does-not-exist") != std::string::npos
    && second.error().message.find("init exploded") != std::string::npos
    && third.error().message.find("async exploded") != std::string::npos;
}
bool test_listener_options() {
  TestEngine engine;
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
  TestEngine engine;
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
  TestEngine engine;
  bool ok = expect(
    engine,
    R"JS(import { createExtensionApi } from 'ura';
const api = createExtensionApi('input-test');
api.input.setKeyboard({ repeat_rate: 30, repeat_delay: 250, layout: "us", variant: "altgr-intl", options: "" });
api.input.setPointer({ accel_speed: 0.5, accel_profile: "flat", natural_scroll: false });
api.input.setTouchpad({ tap_to_click: true, natural_scroll: true, disable_while_typing: true, accel_speed: 0.2 });
api.input.setFocus({ follow_mouse: false, unfocus_on_leave: true, delay: 15 });
api.output.setDefaultTags(["1", "work:2"]);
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
  auto commands = take_actions(engine, 500);
  if (!commands || commands->size() != 10)
    return false;
  auto* kb = std::get_if<InputSetKeyboard>(&commands->at(0));
  auto* ptr = std::get_if<InputSetPointer>(&commands->at(1));
  auto* pad = std::get_if<InputSetTouchpad>(&commands->at(2));
  auto* focus = std::get_if<ura::test::InputSetFocus>(&commands->at(3));
  auto* def_tags = std::get_if<ura::test::OutputSetDefaultTags>(&commands->at(4));
  auto* theme = std::get_if<CursorSetTheme>(&commands->at(5));
  auto* shape = std::get_if<CursorSetShape>(&commands->at(6));
  auto* visible = std::get_if<CursorSetVisible>(&commands->at(7));
  auto* inhibitor = std::get_if<IdleSetInhibitor>(&commands->at(8));
  auto* notify = std::get_if<IdleNotifyActivity>(&commands->at(9));
  if (
    !kb || !ptr || !pad || !focus || !def_tags || !theme || !shape || !visible
    || !inhibitor
  )
    return false;
  if (
    !focus->follow_mouse || *focus->follow_mouse
    || !focus->unfocus_on_leave || !*focus->unfocus_on_leave
    || !focus->delay || *focus->delay != 15
  )
    return false;
  if (
    def_tags->tags.size() != 2 || def_tags->tags[0] != ":1"
    || def_tags->tags[1] != "work:2"
  )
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
  TestEngine engine;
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
  auto commands = take_actions(engine, 500);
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
  TestEngine engine;
  engine.set_state(std::make_shared<const WorldState>(WorldState {
    .windows = {
      WindowInfo {
        .id = 1, .app_id = "a", .title = "t", .output = 1,
        .x = 100, .y = 100, .width = 400, .height = 300,
        .mapped = true, .opacity = 1.0, .border_color = "#00000000",
        .z_index = 1, .tags = { ":1" },
      },
      WindowInfo {
        .id = 2, .app_id = "a", .title = "t", .output = 1,
        .x = 200, .y = 200, .width = 400, .height = 300,
        .mapped = true, .opacity = 1.0, .border_color = "#00000000",
        .z_index = 9, .tags = { ":1" },
      },
    },
    .outputs = {
      OutputInfo {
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

  auto commands = take_actions(engine, 500);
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
  TestEngine engine;
  engine.set_state(std::make_shared<const WorldState>(WorldState {
    .windows = {
      WindowInfo {
        .id = 5, .app_id = "firefox", .title = "Mozilla Firefox",
        .output = 1, .x = 0, .y = 0, .width = 100, .height = 100,
        .mapped = true, .opacity = 1.0, .border_color = "",
        .z_index = 0, .tags = { ":1" },
      },
    },
    .outputs = {
      OutputInfo {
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

  // Rules are evaluated fully in JS now: registration pushes no
  // commands. The RegExp rule's floating field also puts the window on
  // SceneLayer::Floating, and opacity/border round-trip as commands.
  (void)take_actions(engine, 500);

  engine.emit_event("window.pre_map", glz::generic { { "id", 5 } });
  if (!engine.wait_until_idle(1000ms))
    return false;
  auto applied = take_actions(engine, 500);
  if (!applied || applied->size() != 3)
    return false;
  bool saw_opacity = false;
  bool saw_border = false;
  bool saw_layer = false;
  for (auto& command : *applied) {
    if (auto* opacity = std::get_if<WindowSetOpacity>(&command)) {
      saw_opacity = opacity->opacity == 0.75 && opacity->id == 5;
    } else if (auto* border = std::get_if<WindowSetBorderColor>(&command)) {
      saw_border = border->color == "#112233" && border->id == 5;
    } else if (auto* z = std::get_if<WindowSetZIndex>(&command)) {
      saw_layer = z->id == 5 && z->z_index == 200;
    }
  }
  if (!saw_opacity || !saw_border || !saw_layer)
    return false;
  return evaluate(
           engine,
           "import ura from 'ura';"
           " globalThis.__ura_eval_result = String(ura.window.get(5).floating);"
         )
    == "true";
}
bool test_timer_validation() {
  TestEngine engine;
  // Non-finite and negative delays throw RangeError synchronously.
  for (const char* delay : { "Number.NaN", "Number.POSITIVE_INFINITY", "-1" }) {
    auto code = std::string(
      "import { createExtensionApi } from 'ura';"
      "const api = createExtensionApi('timer-validation');"
      "let thrown = '';\n"
      "try { api.timer.after("
    ) + delay + ", () => {}); } catch (error) { thrown = error.constructor.name; }\n"
      "globalThis.__ura_eval_result = thrown;";
    if (evaluate(engine, code) != "RangeError")
      return false;
  }
  // every() validates the same way.
  if (evaluate(
        engine,
        "import { createExtensionApi } from 'ura';"
        "const api = createExtensionApi('timer-validation-every');"
        "let thrown = '';"
        "try { api.timer.every(Number.NaN, () => {}); }"
        " catch (error) { thrown = error.constructor.name; }"
        "globalThis.__ura_eval_result = thrown;"
      )
      != "RangeError")
    return false;

  // every(0) clamps to 1 ms: it fires, but cannot busy-spin thousands of
  // times in a short window.
  if (!expect(
        engine,
        R"JS(import { createExtensionApi } from 'ura';
globalThis.__timer_api = createExtensionApi('timer-every-clamp');
globalThis.__every_count = 0;
globalThis.__every_handle = globalThis.__timer_api.timer.every(
  0,
  () => { globalThis.__every_count++; }
);
globalThis.__ura_eval_result = 'armed';
)JS",
        "armed"
      ))
    return false;
  // Headless engines have no wl_event_loop; tick due timers manually across a
  // short window to verify the 1 ms clamp fires repeatedly without spinning.
  auto deadline = std::chrono::steady_clock::now() + 40ms;
  while (std::chrono::steady_clock::now() < deadline) {
    std::this_thread::sleep_for(2ms);
    engine.tick_timers();
  }
  auto count_text = evaluate(
    engine,
    "globalThis.__ura_eval_result = String(globalThis.__every_count ?? -1);"
  );
  (void)expect(
    engine,
    "globalThis.__every_handle.dispose();"
    "globalThis.__ura_eval_result = 'disposed';",
    "disposed"
  );
  if (count_text.empty())
    return false;
  char* end = nullptr;
  long count = std::strtol(count_text.c_str(), &end, 10);
  if (end == count_text.c_str() || *end != '\0')
    return false;
  return count >= 1 && count < 1000;
}

bool test_ondispose() {
  TestEngine engine;
  return expect(
    engine,
    R"JS(import { createExtensionApi } from 'ura';
const api = createExtensionApi('ondispose-test');
globalThis.__dispose_log = [];
api.onDispose(() => globalThis.__dispose_log.push('a'));
const early = api.onDispose(() => globalThis.__dispose_log.push('early'));
api.onDispose(() => { throw new Error('dispose boom'); });
api.onDispose(() => globalThis.__dispose_log.push('b'));
early.dispose();
const child = api.use((child) => {
  child.onDispose(() => globalThis.__dispose_log.push('child'));
  return 42;
});
globalThis.__dispose_log.push('child-made');
child.dispose();
globalThis.__dispose_log.push('after-child');
api.dispose();
globalThis.__dispose_log.push('after-parent');
let type_msg = 'none';
try {
  api.onDispose(42);
} catch (error) {
  type_msg = error.constructor.name;
}
globalThis.__ura_eval_result =
  globalThis.__dispose_log.join(',') + '|' + type_msg;
)JS",
    "child-made,child,after-child,a,b,after-parent|TypeError"
  );
}

bool test_multi_event() {
  TestEngine engine;
  if (!expect(
        engine,
        R"JS(import { createExtensionApi } from 'ura';
const api = createExtensionApi('multi-event-test');
globalThis.__multi_log = [];
globalThis.__multi_api = api;
globalThis.__multi_sub = api.on(['event.a', 'event.b'], (data, name) => {
  globalThis.__multi_log.push(name + ':' + data.v);
});
globalThis.__ura_eval_result = 'subscribed';
)JS",
        "subscribed"
      ))
    return false;
  engine.emit_event("event.a", glz::generic { { "v", 1 } });
  engine.emit_event("event.b", glz::generic { { "v", 2 } });
  engine.emit_event("event.c", glz::generic { { "v", 3 } });
  if (!engine.wait_until_idle(1000ms))
    return false;
  if (!expect(
        engine,
        "globalThis.__multi_sub.dispose();"
        "globalThis.__ura_eval_result = globalThis.__multi_log.join(',');",
        "event.a:1,event.b:2"
      ))
    return false;
  engine.emit_event("event.a", glz::generic { { "v", 4 } });
  if (!engine.wait_until_idle(1000ms))
    return false;
  return expect(
    engine,
    "globalThis.__ura_eval_result = globalThis.__multi_log.join(',');",
    "event.a:1,event.b:2"
  );
}

bool test_rect_helpers() {
  TestEngine engine;
  auto snapshot = std::make_shared<WorldState>();
  snapshot->windows = { WindowInfo {
    .id = 7,
    .app_id = "app",
    .title = "rects",
    .output = 1,
    .x = 10,
    .y = 20,
    .width = 300,
    .height = 200,
    .focused = true,
    .mapped = true,
    .tags = { ":1" },
  } };
  snapshot->outputs = { OutputInfo {
    .id = 1,
    .name = "OUT-1",
    .x = 0,
    .y = 0,
    .width = 1280,
    .height = 800,
    .usable_x = 0,
    .usable_y = 38,
    .usable_width = 1280,
    .usable_height = 762,
    .focused = true,
    .tags = { ":1" },
  } };
  snapshot->focused_window_id = 7;
  snapshot->focused_output_id = 1;
  engine.set_state(snapshot);

  if (!expect(
        engine,
        R"JS(import ura from 'ura';
const w = ura.window.get(7);
const rect = w.rect;
const usable = ura.output.focused().usable;
w.setGeometry({ x: 1, y: 2, width: 3, height: 4 });
globalThis.__ura_eval_result = [
  rect.x, rect.y, rect.width, rect.height,
  usable.x, usable.y, usable.width, usable.height,
].join(',');
)JS",
        "10,20,300,200,0,38,1280,762"
      ))
    return false;
  auto commands = take_actions(engine);
  if (!commands || commands->size() != 1)
    return false;
  auto* geometry = std::get_if<WindowSetGeometry>(&commands->front());
  return geometry && geometry->x == 1 && geometry->y == 2
    && geometry->width == 3 && geometry->height == 4;
}

bool test_keybinds_introspection() {
  TestEngine engine;
  if (!expect(
        engine,
        R"JS(import { createExtensionApi } from 'ura';
const api = createExtensionApi('kb-scope');
globalThis.__kbHandle = api.use((ura) => {
  globalThis.__kbChildType = typeof ura.keybinds;
  ura.registerKeybind('super+a', () => {}, { description: 'Alpha' });
  ura.registerKeybind(['super+b', 'super+c'], () => {}, { description: 'Both', repeat: true });
  ura.registerKeybind('super+d', () => {}, { locked: true, release: true });
});
globalThis.__ura_eval_result = 'ok';
)JS",
        "ok"
      ))
    return false;
  if (!expect(
        engine,
        R"JS(import ura, { keybinds } from 'ura';
const list = ura.keybinds();
const byCombo = Object.fromEntries(list.map((entry) => [entry.combo, entry]));
globalThis.__ura_eval_result = [
  byCombo['super+a']?.description,
  byCombo['super+b']?.description,
  byCombo['super+b']?.repeat,
  byCombo['super+c']?.locked,
  byCombo['super+d']?.description === '',
  byCombo['super+d']?.locked && byCombo['super+d']?.release,
  keybinds().length === list.length,
  globalThis.__kbChildType,
].join('/');
)JS",
        "Alpha/Both/true/false/true/true/true/function"
      ))
    return false;
  return expect(
    engine,
    "import ura from 'ura';\n"
    "globalThis.__kbHandle.dispose();\n"
    "globalThis.__ura_eval_result = String(ura.keybinds().length);",
    "0"
  );
}

bool test_use_passthrough() {
  TestEngine engine;
  if (!expect(
        engine,
        R"JS(import { createExtensionApi } from 'ura';
const api = createExtensionApi('use-pass');
globalThis.__passDisposed = 0;
globalThis.__passCleaned = 0;
const plugin = (ura) => {
  ura.onDispose(() => { globalThis.__passCleaned++; });
  ura.registerCommand('pass.ping', { description: 'ping', handler: () => 'pong' });
  return {
    ping() { return 'pong'; },
    dispose() { globalThis.__passDisposed++; },
  };
};
const handle = api.use(plugin);
const plain = api.use(() => {});
globalThis.__passHandle = handle;
globalThis.__passSummary = [
  handle.ping(),
  typeof handle.dispose,
  typeof plain.dispose,
  typeof handle.ping === 'function' && typeof plain.ping === 'undefined',
].join('/');
globalThis.__ura_eval_result = 'ok';
)JS",
        "ok"
      ))
    return false;
  if (!expect(
        engine,
        "globalThis.__ura_eval_result = globalThis.__passSummary;",
        "pong/function/function/true"
      ))
    return false;
  if (run_command(engine, "pass.ping") != "\"pong\"")
    return false;
  if (!expect(
        engine,
        "globalThis.__passHandle.dispose();\n"
        "globalThis.__ura_eval_result ="
        " `${globalThis.__passDisposed}/${globalThis.__passCleaned}`;",
        "1/1"
      ))
    return false;
  return run_command(engine, "pass.ping").find("unknown command")
    != std::string::npos;
}

bool test_toggle_helpers() {
  TestEngine engine;
  auto make_snapshot = [](bool fullscreen) {
    auto snapshot = std::make_shared<WorldState>();
    snapshot->windows = { WindowInfo {
      .id = 7,
      .app_id = "app",
      .title = "toggle",
      .output = 1,
      .focused = true,
      .fullscreen = fullscreen,
      .mapped = true,
      .tags = { ":1" },
    } };
    snapshot->outputs = { OutputInfo {
      .id = 1,
      .name = "OUT-1",
      .width = 1280,
      .height = 800,
      .usable_width = 1280,
      .usable_height = 762,
      .focused = true,
      .tags = { ":1" },
    } };
    snapshot->focused_window_id = 7;
    snapshot->focused_output_id = 1;
    return snapshot;
  };

  // Floating is pure JS state: toggling updates the getter
  // synchronously and fires window.floating once per actual change
  // (the redundant setFloating(true) below must not re-fire).
  engine.set_state(make_snapshot(false));
  if (!expect(
        engine,
        R"JS(import ura, { createExtensionApi } from 'ura';
const api = createExtensionApi('toggle-helpers');
globalThis.__float_events = [];
api.on('window.floating', (data) => {
  globalThis.__float_events.push(String(data.floating));
});
const win = ura.window.get(7);
win.toggleFullscreen();
win.toggleFloating();
win.setFloating(true);
globalThis.__ura_eval_result = win.floating + '/' + globalThis.__float_events.join(',');
)JS",
        "true/true"
      ))
    return false;
  auto on = take_actions(engine, 500);
  if (!on)
    return false;
  bool fullscreen_on = false;
  for (auto& command : *on) {
    if (auto* c = std::get_if<WindowSetFullscreen>(&command))
      fullscreen_on = c->id == 7 && c->fullscreen;
  }
  if (!fullscreen_on)
    return false;

  // window.close clears the floating state.
  engine.emit_event("window.close", glz::generic { { "id", 7 } });
  if (!engine.wait_until_idle(1000ms))
    return false;
  if (!expect(
        engine,
        "import ura from 'ura';"
        " globalThis.__ura_eval_result = String(ura.window.get(7).floating);",
        "false"
      ))
    return false;

  // Toggling back off: fullscreen follows the snapshot, floating the
  // JS set (cleared above, so toggle turns it on again, one event).
  engine.set_state(make_snapshot(true));
  if (!expect(
        engine,
        R"JS(import ura from 'ura';
const win = ura.window.get(7);
win.toggleFullscreen();
win.toggleFloating();
win.setFloating(true);
globalThis.__ura_eval_result = win.floating + '/' + globalThis.__float_events.join(',');
)JS",
        "true/true,true"
      ))
    return false;
  auto off = take_actions(engine, 500);
  if (!off)
    return false;
  bool fullscreen_off = false;
  for (auto& command : *off) {
    if (auto* c = std::get_if<WindowSetFullscreen>(&command))
      fullscreen_off = c->id == 7 && !c->fullscreen;
  }
  if (!fullscreen_off)
    return false;

  // Explicit setFloating(false) clears state and fires once more.
  if (!expect(
        engine,
        R"JS(import ura from 'ura';
const win = ura.window.get(7);
win.setFloating(false);
win.setFloating(false);
globalThis.__ura_eval_result = win.floating + '/' + globalThis.__float_events.join(',');
)JS",
        "false/true,true,false"
      ))
    return false;
  return true;
}

namespace {
struct FloatingProbe {
  std::vector<WindowSetZIndex> z_indexes;
  std::vector<WindowSetGeometry> geometries;
  std::vector<WindowSetFullscreen> fullscreens;

  explicit FloatingProbe(const std::vector<RecordedAction>& commands) {
    for (const auto& command : commands) {
      if (auto* z = std::get_if<WindowSetZIndex>(&command))
        this->z_indexes.push_back(*z);
      else if (auto* g = std::get_if<WindowSetGeometry>(&command))
        this->geometries.push_back(*g);
      else if (auto* f = std::get_if<WindowSetFullscreen>(&command))
        this->fullscreens.push_back(*f);
    }
  }

  bool has_z(int z) const {
    for (const auto& entry : this->z_indexes)
      if (entry.id == 7 && entry.z_index == z)
        return true;
    return false;
  }

  std::optional<double> geometry_duration() const {
    for (const auto& entry : this->geometries)
      if (entry.id == 7)
        return entry.duration;
    return std::nullopt;
  }

  bool has_geometry(int x, int y, int width, int height) const {
    for (const auto& entry : this->geometries)
      if (
        entry.id == 7 && entry.x == x && entry.y == y && entry.width == width
        && entry.height == height
      )
        return true;
    return false;
  }

  bool has_fullscreen(bool value) const {
    for (const auto& entry : this->fullscreens)
      if (entry.id == 7 && entry.fullscreen == value)
        return true;
    return false;
  }
};
} // namespace

// Floating windows keep their own geometry and scene layer: the first float
// centers the initial mapped size, later floats restore wherever the user
// left the window, tiling returns it to SceneLayer::Normal, and
// client-initiated fullscreen works without configuration.
bool test_floating_geometry_and_layers() {
  TestEngine engine;
  auto make_snapshot = [](double x, double y, double width, double height,
                          bool fullscreen) {
    auto snapshot = std::make_shared<WorldState>();
    snapshot->windows = { WindowInfo {
      .id = 7,
      .app_id = "app",
      .title = "float",
      .output = 1,
      .x = x,
      .y = y,
      .width = width,
      .height = height,
      .focused = true,
      .fullscreen = fullscreen,
      .mapped = true,
      .z_index = 100,
      .tags = { ":1" },
    } };
    snapshot->outputs = { OutputInfo {
      .id = 1,
      .name = "OUT-1",
      .width = 1280,
      .height = 800,
      .usable_width = 1280,
      .usable_height = 762,
      .focused = true,
      .tags = { ":1" },
    } };
    snapshot->focused_window_id = 7;
    snapshot->focused_output_id = 1;
    return snapshot;
  };
  auto probe = [&engine](std::string_view code)
    -> std::optional<FloatingProbe> {
    if (!expect(engine, std::string(code), "ok"))
      return std::nullopt;
    auto commands = take_actions(engine);
    if (!commands)
      return std::nullopt;
    return FloatingProbe { *commands };
  };

  // Initial map records the client's size before layout.js can retile it.
  engine.set_state(make_snapshot(100, 50, 600, 400, false));
  engine.emit_event(
    "window.map",
    glz::generic { { "id", 7 }, { "initial", true } }
  );
  if (!engine.wait_until_idle(2000ms))
    return false;
  (void)engine.host.take_actions();

  // First float: SceneLayer::Floating plus the initial size centered on the
  // output's usable area.
  auto first = probe(
    "import ura from 'ura'; const win = ura.window.get(7);"
    " win.toggleFloating();"
    " globalThis.__ura_eval_result = 'ok';"
  );
  if (!first) {
    std::cerr << "first float produced no commands\n";
    return false;
  }
  if (!first->has_z(200) || !first->has_geometry(340, 181, 600, 400)) {
    std::cerr << "first float layer/centered geometry failed\n";
    return false;
  }

  // The user moves and resizes the floating window; the compositor reports it
  // back through window.resize.
  engine.set_state(make_snapshot(200, 100, 800, 500, false));
  engine.emit_event("window.resize", glz::generic { { "id", 7 } });
  if (!engine.wait_until_idle(2000ms))
    return false;
  (void)engine.host.take_actions();

  // Float -> tile: back to SceneLayer::Normal.
  auto tiled = probe(
    "import ura from 'ura'; const win = ura.window.get(7);"
    " win.setFloating(false);"
    " globalThis.__ura_eval_result = 'ok';"
  );
  if (!tiled || !tiled->has_z(100)) {
    std::cerr << "tile layer failed\n";
    return false;
  }

  // Tile -> float again: the moved/resized geometry comes back, and the
  // restore goes through the registered transition resolver (no forced
  // duration: 0).
  if (!expect(
        engine,
        "import { createExtensionApi } from 'ura';"
        " const api = createExtensionApi('float-anim');"
        " api.registerTransition((context) =>"
        "   context.kind === 'geometry' ? { duration: 42 } : null);"
        " globalThis.__ura_eval_result = 'ok';",
        "ok"
      )) {
    std::cerr << "failed to register the transition resolver\n";
    return false;
  }
  (void)engine.host.take_actions();

  auto again = probe(
    "import ura from 'ura'; const win = ura.window.get(7);"
    " win.setFloating(true);"
    " globalThis.__ura_eval_result = 'ok';"
  );
  if (!again) {
    std::cerr << "second float produced no commands\n";
    return false;
  }
  if (!again->has_z(200) || !again->has_geometry(200, 100, 800, 500)) {
    std::cerr << "restored floating geometry failed\n";
    return false;
  }
  auto duration = again->geometry_duration();
  if (!duration || *duration != 42.0) {
    std::cerr << "floating restore ignored the transition resolver (duration="
              << (duration ? std::to_string(*duration) : std::string("none"))
              << ")\n";
    return false;
  }

  // Leaving fullscreen re-asserts the floating layer.
  engine.emit_event(
    "window.fullscreen",
    glz::generic { { "id", 7 }, { "fullscreen", false } }
  );
  if (!engine.wait_until_idle(2000ms))
    return false;
  auto unfullscreen = take_actions(engine);
  if (!unfullscreen || !FloatingProbe { *unfullscreen }.has_z(200)) {
    std::cerr << "fullscreen exit layer failed\n";
    return false;
  }

  // Client-initiated fullscreen (e.g. a video player) needs no handler.
  engine.emit_event(
    "window.request_fullscreen",
    glz::generic { { "id", 7 }, { "requested_fullscreen", true } }
  );
  if (!engine.wait_until_idle(2000ms))
    return false;
  auto requested = take_actions(engine);
  if (!requested || !FloatingProbe { *requested }.has_fullscreen(true)) {
    std::cerr << "requested fullscreen failed\n";
    return false;
  }

  engine.emit_event(
    "window.request_fullscreen",
    glz::generic { { "id", 7 }, { "requested_fullscreen", false } }
  );
  if (!engine.wait_until_idle(2000ms))
    return false;
  auto cleared = take_actions(engine);
  if (!cleared || !FloatingProbe { *cleared }.has_fullscreen(false)) {
    std::cerr << "requested fullscreen exit failed\n";
    return false;
  }
  return true;
}

bool test_script_api_parity() {
  TestEngine engine;
  auto make_snapshot = [](bool idle, bool cursor_visible) {
    auto snapshot = std::make_shared<WorldState>();
    snapshot->windows = { WindowInfo {
      .id = 7,
      .app_id = "app",
      .title = "t",
      .output = 1,
      .x = 10,
      .y = 20,
      .width = 300,
      .height = 200,
      .focused = true,
      .mapped = true,
      .opacity = 1.0,
      .pid = 4242,
      .lru = 99,
      .rotation = 30.0,
      .tags = { ":1" },
    } };
    snapshot->outputs = { OutputInfo {
      .id = 1,
      .name = "OUT-1",
      .width = 1280,
      .height = 800,
      .usable_width = 1280,
      .usable_height = 762,
      .focused = true,
      .dpms = false,
      .tags = { ":1" },
    } };
    snapshot->focused_window_id = 7;
    snapshot->focused_output_id = 1;
    snapshot->idle = idle;
    snapshot->cursor_visible = cursor_visible;
    return snapshot;
  };
  engine.set_state(make_snapshot(true, false));

  // Field reads: pid/lru/rotation, dpms/byName, cursor visibility, idle.
  if (!expect(
        engine,
        R"JS(import ura from 'ura';
const w = ura.window.get(7);
const o = ura.output.focused();
globalThis.__ura_eval_result = [
  w.pid, w.lru, w.rotation, o.dpms, ura.output.byName('OUT-1')?.id,
  ura.output.byName('NOPE') === null, ura.cursor.isVisible(), ura.idle.isIdle(),
].join('/');
)JS",
        "4242/99/30/false/1/true/false/true"
      ))
    return false;

  if (!expect(
        engine,
        R"JS(import ura from 'ura';
globalThis.__ura_eval_result = [
  ura.layer.background, ura.layer.bottom, ura.layer.normal, ura.layer.top,
  ura.layer.floating, ura.layer.fullscreen, ura.layer.popup,
  ura.layer.overlay, ura.layer.lock_screen, Object.isFrozen(ura.layer),
].join('/');
)JS",
        "0/50/100/150/200/250/300/350/400/true"
      ))
    return false;

  // setRotation / setDpms emit typed commands.
  if (!expect(
        engine,
        R"JS(import ura from 'ura';
ura.window.get(7).setRotation(45, { duration: 120 });
ura.output.focused().setDpms(true);
globalThis.__ura_eval_result = "ok";
)JS",
        "ok"
      ))
    return false;
  auto acted = take_actions(engine, 500);
  if (!acted)
    return false;
  bool saw_rotation = false;
  bool saw_dpms = false;
  for (auto& command : *acted) {
    if (auto* c = std::get_if<WindowSetRotation>(&command))
      saw_rotation = c->id == 7 && c->rotation == 45.0 && c->duration == 120.0;
    if (auto* c = std::get_if<OutputSetDpms>(&command))
      saw_dpms = c->id == 1 && c->enabled;
  }
  if (!saw_rotation || !saw_dpms)
    return false;

  // Next snapshot read reflects the applied values (compositor flushed
  // these after marking the snapshot dirty in the command handlers).
  {
    auto updated = make_snapshot(false, true);
    updated->windows[0].rotation = 45.0;
    updated->outputs[0].dpms = true;
    engine.set_state(updated);
  }
  if (!expect(
        engine,
        R"JS(import ura from 'ura';
globalThis.__ura_eval_result = [
  ura.window.get(7).rotation, ura.output.focused().dpms,
].join('/');
)JS",
        "45/true"
      ))
    return false;
  engine.set_state(make_snapshot(true, false));

  // Idle stages: validation, add/remove/clear commands, scoped cleanup.
  if (!expect(
        engine,
        R"JS(import { createExtensionApi } from 'ura';
const api = createExtensionApi('idle-parity');
globalThis.__idle_hits = [];
globalThis.__idle_api = api;
api.idle.addTimeout('alpha', 5,
  () => globalThis.__idle_hits.push('alpha-idle'),
  () => globalThis.__idle_hits.push('alpha-resume'));
api.idle.addTimeout('beta', 5,
  () => globalThis.__idle_hits.push('beta-idle'),
  () => globalThis.__idle_hits.push('beta-resume'));
globalThis.__ura_eval_result = 'ok';
)JS",
        "ok"
      ))
    return false;
  auto added = take_actions(engine, 500);
  if (!added)
    return false;
  int add_count = 0;
  for (auto& command : *added)
    if (std::get_if<IdleAddTimeout>(&command))
      add_count++;
  if (add_count != 2)
    return false;

  auto hits = [&]() {
    return evaluate(
      engine,
      "globalThis.__ura_eval_result = globalThis.__idle_hits.join(',');"
    );
  };
  engine.emit_event("idle.timeout",
    glz::generic { { "name", "alpha" }, { "timeout", 5.0 } });
  if (!engine.wait_until_idle(1000ms))
    return false;
  if (hits() != "alpha-idle")
    return false;
  engine.emit_event("idle.resume", glz::generic { { "idle", 5.0 } });
  if (!engine.wait_until_idle(1000ms))
    return false;
  // beta never fired, so its onResume must not run.
  if (hits() != "alpha-idle,alpha-resume")
    return false;

  if (!expect(
        engine,
        "globalThis.__idle_api.idle.removeTimeout('beta');"
        " globalThis.__ura_eval_result = 'ok';",
        "ok"
      ))
    return false;
  engine.emit_event("idle.timeout",
    glz::generic { { "name", "beta" }, { "timeout", 5.0 } });
  if (!engine.wait_until_idle(1000ms))
    return false;
  if (hits() != "alpha-idle,alpha-resume")
    return false;

  // Scope disposal removes that scope's stages.
  if (!expect(
        engine,
        R"JS(import { createExtensionApi } from 'ura';
const api2 = createExtensionApi('idle-scope');
globalThis.__idle_scope_handle = api2.use((ura) => {
  ura.idle.addTimeout('scoped', 5,
    () => globalThis.__idle_hits.push('scoped-idle'));
});
globalThis.__ura_eval_result = 'ok';
)JS",
        "ok"
      ))
    return false;
  (void)take_actions(engine, 500);
  if (!expect(
        engine,
        "globalThis.__idle_scope_handle.dispose();"
        " globalThis.__ura_eval_result = 'ok';",
        "ok"
      ))
    return false;
  engine.emit_event("idle.timeout",
    glz::generic { { "name", "scoped" }, { "timeout", 5.0 } });
  if (!engine.wait_until_idle(1000ms))
    return false;
  if (hits() != "alpha-idle,alpha-resume")
    return false;

  // Validation errors name the problem.
  if (!expect(
        engine,
        "import ura from 'ura';"
        " try { ura.idle.addTimeout('', 5);"
        " globalThis.__ura_eval_result = 'no-throw'; }"
        " catch (e) { globalThis.__ura_eval_result = String(e); }",
        "TypeError: idle timeout name must be a non-empty string"
      ))
    return false;
  if (!expect(
        engine,
        "import ura from 'ura';"
        " try { ura.idle.addTimeout('x', 0);"
        " globalThis.__ura_eval_result = 'no-throw'; }"
        " catch (e) { globalThis.__ura_eval_result = String(e); }",
        "RangeError: idle timeout seconds must be a finite number > 0"
      ))
    return false;

  // clearTimeouts emits the clear command and drops tracked stages.
  if (!expect(
        engine,
        "import ura from 'ura';"
        " ura.idle.clearTimeouts();"
        " globalThis.__ura_eval_result = 'ok';",
        "ok"
      ))
    return false;
  auto cleared = take_actions(engine, 500);
  if (!cleared)
    return false;
  bool saw_clear = false;
  for (auto& command : *cleared)
    if (std::get_if<IdleClearTimeouts>(&command))
      saw_clear = true;
  if (!saw_clear)
    return false;
  engine.emit_event("idle.timeout",
    glz::generic { { "name", "alpha" }, { "timeout", 5.0 } });
  if (!engine.wait_until_idle(1000ms))
    return false;
  if (hits() != "alpha-idle,alpha-resume")
    return false;

  // Event enrichment: window.*/output.* payloads gain typed handles
  // while keeping their original fields.
  if (!expect(
        engine,
        R"JS(import { createExtensionApi } from 'ura';
const api = createExtensionApi('enrich');
globalThis.__enriched = [];
api.on('window.focus', (data) => {
  globalThis.__enriched.push(
    ['w', data.id, data.window?.id, data.window?.title].join(':'));
});
api.on('output.tags', (data) => {
  globalThis.__enriched.push(
    ['o', data.id, data.output?.name].join(':'));
});
globalThis.__ura_eval_result = 'ok';
)JS",
        "ok"
      ))
    return false;
  engine.emit_event("window.focus", glz::generic { { "id", 7 } });
  engine.emit_event("output.tags",
    glz::generic { { "id", 1 }, { "from", glz::generic::array_t {} },
                   { "to", glz::generic::array_t {} } });
  if (!engine.wait_until_idle(1000ms))
    return false;
  return evaluate(
           engine,
           "globalThis.__ura_eval_result = globalThis.__enriched.join('|');"
         )
    == "w:7:7:t|o:1:OUT-1";
}

bool test_config_ergonomics() {
  TestEngine engine;
  auto make_snapshot = [](const char* output_tag, const char* window_tag) {
    auto snapshot = std::make_shared<WorldState>();
    snapshot->windows = { WindowInfo {
      .id = 7,
      .app_id = "app",
      .title = "t",
      .output = 1,
      .x = 10,
      .y = 20,
      .width = 300,
      .height = 200,
      .focused = true,
      .mapped = true,
      .opacity = 1.0,
      .tags = { window_tag },
    } };
    snapshot->outputs = { OutputInfo {
      .id = 1,
      .name = "OUT-1",
      .width = 1280,
      .height = 800,
      .usable_width = 1280,
      .usable_height = 762,
      .focused = true,
      .tags = { output_tag },
    } };
    snapshot->focused_window_id = 7;
    snapshot->focused_output_id = 1;
    return snapshot;
  };
  engine.set_state(make_snapshot("web:1", "web:2"));

  // ura.shell(command) == spawn(["sh", "-c", command])
  if (!expect(
        engine,
        "import ura from 'ura';"
        " ura.shell('echo hi');"
        " globalThis.__ura_eval_result = 'ok';",
        "ok"
      ))
    return false;
  auto spawned = take_actions(engine, 500);
  if (!spawned || spawned->size() != 1)
    return false;
  auto* spawn = std::get_if<SpawnProcess>(&spawned->front());
  if (
    !spawn || spawn->argv.size() != 3 || spawn->argv[0] != "sh"
    || spawn->argv[1] != "-c" || spawn->argv[2] != "echo hi"
  )
    return false;

  // registerKeybinds: comma lists fan out, empties skipped, one dispose.
  if (!expect(
        engine,
        R"JS(import { createExtensionApi } from 'ura';
const api = createExtensionApi('ergonomics');
globalThis.__kb_batch = api.registerKeybinds({
  'super+a, super+b': () => {},
  ' super+c ': () => {},
  ' ,': () => {},
});
globalThis.__ura_eval_result = 'ok';
)JS",
        "ok"
      ))
    return false;
  (void)take_actions(engine, 500);
  if (!expect(
        engine,
        R"JS(import ura from 'ura';
globalThis.__ura_eval_result = ura.keybinds().map((e) => e.combo).join(',');
)JS",
        "super+a,super+b,super+c"
      ))
    return false;
  if (!expect(
        engine,
        "globalThis.__kb_batch.dispose();"
        " import ura from 'ura';"
        " globalThis.__ura_eval_result = String(ura.keybinds().length);",
        "0"
      ))
    return false;
  (void)take_actions(engine, 500);

  // registerRule accepts an array; pure-JS rules produce no native entry.
  if (!expect(
        engine,
        R"JS(import { createExtensionApi } from 'ura';
const api = createExtensionApi('rule-array');
globalThis.__rule_batch = api.registerRule([
  { app_id: 'n1', floating: true },
  { app_id: 'n2', opacity: 0.5 },
]);
globalThis.__ura_eval_result = 'ok';
)JS",
        "ok"
      ))
    return false;
  auto registered = take_actions(engine, 500);
  if (registered && !registered->empty())
    return false;
  if (!expect(
        engine,
        "globalThis.__rule_batch.dispose();"
        " globalThis.__ura_eval_result = 'ok';",
        "ok"
      ))
    return false;
  auto unregistered = take_actions(engine, 500);
  if (unregistered && !unregistered->empty())
    return false;

  // env.set(object) fans out to per-variable EnvSet commands.
  if (!expect(
        engine,
        "import ura from 'ura';"
        " ura.env.set({ ERG_A: '1', ERG_B: '2' });"
        " globalThis.__ura_eval_result = 'ok';",
        "ok"
      ))
    return false;
  auto envs = take_actions(engine, 500);
  if (!envs)
    return false;
  int env_count = 0;
  for (auto& command : *envs)
    if (std::get_if<EnvSet>(&command))
      env_count++;
  if (env_count != 2)
    return false;

  auto last_select_tags = [&](const char* code) -> std::string {
    if (!expect(engine, code, "ok"))
      return "";
    auto commands = take_actions(engine, 500);
    if (!commands)
      return "";
    std::string result;
    for (auto& command : *commands) {
      if (auto* tags = std::get_if<OutputSelectTags>(&command))
        result = tags->tags.empty() ? "" : tags->tags[0];
    }
    return result;
  };

  // OutputHandle tag navigation.
  if (last_select_tags(
        "import ura from 'ura';"
        " ura.output.focused().nextIndex({ wrap: 10 });"
        " globalThis.__ura_eval_result = 'ok';"
      ) != "web:2")
    return false;
  if (last_select_tags(
        "import ura from 'ura';"
        " ura.output.focused().setIndex(5);"
        " globalThis.__ura_eval_result = 'ok';"
      ) != "web:5")
    return false;
  if (last_select_tags(
        "import ura from 'ura';"
        " ura.output.focused().setTags(['web:4']);"
        " globalThis.__ura_eval_result = 'ok';"
      ) != "web:4")
    return false;
  if (last_select_tags(
        "import ura from 'ura';"
        " ura.output.focused().restoreTags();"
        " globalThis.__ura_eval_result = 'ok';"
      ) != "web:1")
    return false;
  if (last_select_tags(
        "import ura from 'ura';"
        " ura.output.focused().shiftIndex(2, { wrap: 10 });"
        " globalThis.__ura_eval_result = 'ok';"
      ) != "web:3")
    return false;
  engine.set_state(make_snapshot("web:10", "web:2"));
  if (last_select_tags(
        "import ura from 'ura';"
        " ura.output.focused().nextIndex({ wrap: 10 });"
        " globalThis.__ura_eval_result = 'ok';"
      ) != "web:1")
    return false;
  if (last_select_tags(
        "import ura from 'ura';"
        " ura.output.focused().prevIndex();"
        " globalThis.__ura_eval_result = 'ok';"
      ) != "web:9"
      && last_select_tags(
           "import ura from 'ura';"
           " ura.output.focused().prevIndex({ wrap: 10 });"
           " globalThis.__ura_eval_result = 'ok';"
         ) != "web:9")
    return false;

  // WindowHandle tag navigation with wrap + follow.
  engine.set_state(make_snapshot("web:2", "web:2"));
  if (!expect(
        engine,
        "import ura from 'ura';"
        " ura.window.get(7).shiftIndex(1, { wrap: 10, follow: true });"
        " globalThis.__ura_eval_result = 'ok';",
        "ok"
      ))
    return false;
  auto shifted = take_actions(engine, 500);
  if (!shifted)
    return false;
  bool saw_window_tag = false;
  bool saw_follow_select = false;
  for (auto& command : *shifted) {
    if (auto* tags = std::get_if<WindowSetTags>(&command))
      saw_window_tag = tags->id == 7 && tags->tags.size() == 1
        && tags->tags[0] == "web:3";
    if (auto* tags = std::get_if<OutputSelectTags>(&command))
      saw_follow_select = tags->tags.size() == 1 && tags->tags[0] == "web:3";
  }
  if (!saw_window_tag || !saw_follow_select)
    return false;

  if (!expect(
        engine,
        "import ura from 'ura';"
        " ura.window.get(7).setIndex(7, { follow: true });"
        " globalThis.__ura_eval_result = 'ok';",
        "ok"
      ))
    return false;
  auto selected = take_actions(engine, 500);
  if (!selected)
    return false;
  saw_window_tag = false;
  saw_follow_select = false;
  for (auto& command : *selected) {
    if (auto* tags = std::get_if<WindowSetTags>(&command))
      saw_window_tag = tags->id == 7 && tags->tags.size() == 1
        && tags->tags[0] == "web:7";
    if (auto* tags = std::get_if<OutputSelectTags>(&command))
      saw_follow_select = tags->tags.size() == 1 && tags->tags[0] == "web:7";
  }
  if (!saw_window_tag || !saw_follow_select)
    return false;

  // nextIndex/prevIndex sugars on WindowHandle (snapshot still web:2).
  engine.set_state(make_snapshot("web:2", "web:2"));
  if (!expect(
        engine,
        "import ura from 'ura';"
        " ura.window.get(7).nextIndex({ wrap: 10 });"
        " globalThis.__ura_eval_result = 'ok';",
        "ok"
      ))
    return false;
  auto nexted = take_actions(engine, 500);
  if (!nexted)
    return false;
  bool saw_next = false;
  for (auto& command : *nexted) {
    if (auto* tags = std::get_if<WindowSetTags>(&command))
      saw_next = tags->id == 7 && tags->tags.size() == 1
        && tags->tags[0] == "web:3";
  }
  if (!saw_next)
    return false;
  if (!expect(
        engine,
        "import ura from 'ura';"
        " ura.window.get(7).prevIndex();"
        " globalThis.__ura_eval_result = 'ok';",
        "ok"
      ))
    return false;
  auto preved = take_actions(engine, 500);
  if (!preved)
    return false;
  bool saw_prev = false;
  for (auto& command : *preved) {
    if (auto* tags = std::get_if<WindowSetTags>(&command))
      saw_prev = tags->id == 7 && tags->tags.size() == 1
        && tags->tags[0] == "web:1";
  }
  if (!saw_prev)
    return false;

  // Wrap on shiftIndex: web:1 - 1 wraps to web:10.
  engine.set_state(make_snapshot("web:1", "web:1"));
  if (!expect(
        engine,
        "import ura from 'ura';"
        " ura.window.get(7).shiftIndex(-1, { wrap: 10 });"
        " globalThis.__ura_eval_result = 'ok';",
        "ok"
      ))
    return false;
  auto wrapped = take_actions(engine, 500);
  if (!wrapped)
    return false;
  for (auto& command : *wrapped) {
    if (auto* tags = std::get_if<WindowSetTags>(&command))
      return tags->id == 7 && tags->tags.size() == 1
        && tags->tags[0] == "web:10";
  }
  return false;
}

bool test_window_rule_geometry() {
  TestEngine engine;
  engine.set_state(std::shared_ptr<const WorldState>(
    [] {
      auto snapshot = std::make_shared<WorldState>();
      snapshot->windows = {
        WindowInfo {
          .id = 5,
          .app_id = "app",
          .title = "t",
          .output = 1,
          .x = 0,
          .y = 0,
          .width = 100,
          .height = 100,
          .focused = true,
          .mapped = true,
          .opacity = 1.0,
          .corner_radius = 6.f,
          .tags = { ":1" },
        },
      };
      snapshot->outputs = { OutputInfo {
        .id = 1,
        .name = "eDP-1",
        .width = 1000,
        .height = 600,
        .usable_width = 1000,
        .usable_height = 600,
        .focused = true,
        .tags = { ":1" },
      } };
      snapshot->focused_window_id = 5;
      snapshot->focused_output_id = 1;
      return snapshot;
    }()
  ));
  if (!expect(
        engine,
        R"JS(import ura, { createExtensionApi } from 'ura';
const api = createExtensionApi('rule-geo');
api.registerRule({
  app_id: 'app', floating: true, width: 0.5, height: 120,
  center: true, z_index: ura.layer.overlay, focus: true,
  corner_radius: 12,
});
globalThis.__ura_eval_result = "ok";
)JS",
        "ok"
      ))
    return false;
  // Registration is JS-side only now; nothing is shipped to the
  // compositor until pre_map applies the rule.
  (void)take_actions(engine, 500);

  auto apply_and_collect = [&]() {
    engine.emit_event("window.pre_map", glz::generic { { "id", 5 } });
    if (!engine.wait_until_idle(1000ms))
      return std::vector<RecordedAction> {};
    auto drained = take_actions(engine, 500);
    return drained ? std::move(*drained) : std::vector<RecordedAction> {};
  };
  auto applied = apply_and_collect();
  bool saw_geometry = false;
  bool saw_zindex = false;
  bool saw_focus = false;
  bool saw_corner = false;
  for (auto& command : applied) {
    if (auto* g = std::get_if<WindowSetGeometry>(&command))
      saw_geometry = g->id == 5 && g->x == 250 && g->y == 240
        && g->width == 500 && g->height == 120;
    else if (auto* z = std::get_if<WindowSetZIndex>(&command))
      saw_zindex = z->id == 5 && z->z_index == 350;
    else if (auto* f = std::get_if<WindowFocus>(&command))
      saw_focus = f->id == 5;
    else if (auto* c = std::get_if<WindowSetCornerRadius>(&command))
      saw_corner = c->id == 5 && c->radius == 12.f;
  }
  if (!saw_geometry || !saw_zindex || !saw_focus || !saw_corner)
    return false;
  // The getter reads the snapshot value (6) until the compositor
  // applies the drained command.
  if (!expect(
        engine,
        "import ura from 'ura';"
        " globalThis.__ura_eval_result = String(ura.window.get(5).corner_radius);",
        "6"
      ))
    return false;
  if (!expect(
        engine,
        "import ura from 'ura';"
        " globalThis.__ura_eval_result = String(ura.window.get(5).floating);",
        "true"
      ))
    return false;

  // window.map re-asserts rule geometry (clients may override the
  // pre_map size with their initial commit), without re-applying the
  // state fields.
  engine.emit_event("window.map", glz::generic { { "id", 5 } });
  if (!engine.wait_until_idle(1000ms))
    return false;
  auto remapped = take_actions(engine, 500);
  if (!remapped)
    return false;
  bool remap_geometry = false;
  for (auto& command : *remapped) {
    if (auto* g = std::get_if<WindowSetGeometry>(&command))
      remap_geometry = g->id == 5 && g->width == 500 && g->height == 120;
  }
  if (!remap_geometry)
    return false;
  bool remap_zindex = false;
  for (auto& command : *remapped) {
    if (auto* z = std::get_if<WindowSetZIndex>(&command))
      remap_zindex = z->id == 5 && z->z_index == 350;
  }
  if (!remap_zindex)
    return false;
  // The geometry-only pass leaves the floating state untouched.
  if (!expect(
        engine,
        "import ura from 'ura';"
        " globalThis.__ura_eval_result = String(ura.window.get(5).floating);",
        "true"
      ))
    return false;

  // Applied once per window id until window.close cleans the record.
  auto reapplied = apply_and_collect();
  if (!reapplied.empty())
    return false;
  engine.emit_event("window.close", glz::generic { { "id", 5 } });
  if (!engine.wait_until_idle(1000ms))
    return false;
  (void)take_actions(engine, 500);
  auto after_close = apply_and_collect();
  if (after_close.empty())
    return false;

  // Deferred application: pre_map fires before the window reaches the
  // snapshot (first window after startup); the full rule then applies
  // at window.map instead of the geometry-only pass.
  engine.set_state(std::shared_ptr<const WorldState>([] {
    auto snapshot = std::make_shared<WorldState>();
    snapshot->outputs = {
      OutputInfo {
        .id = 1,
        .name = "eDP-1",
        .width = 1000,
        .height = 600,
        .usable_width = 1000,
        .usable_height = 600,
        .focused = true,
        .tags = { ":1" },
      },
    };
    snapshot->focused_output_id = 1;
    return snapshot;
  }()));
  engine.emit_event("window.pre_map", glz::generic { { "id", 5 } });
  if (!engine.wait_until_idle(1000ms))
    return false;
  (void)take_actions(engine, 500);
  engine.set_state(std::shared_ptr<const WorldState>([] {
    auto snapshot = std::make_shared<WorldState>();
    snapshot->windows = {
      WindowInfo {
        .id = 5,
        .app_id = "app",
        .title = "t",
        .output = 1,
        .x = 0,
        .y = 0,
        .width = 100,
        .height = 100,
        .focused = true,
        .mapped = true,
        .opacity = 1.0,
        .tags = { ":1" },
      },
    };
    snapshot->outputs = {
      OutputInfo {
        .id = 1,
        .name = "eDP-1",
        .width = 1000,
        .height = 600,
        .usable_width = 1000,
        .usable_height = 600,
        .focused = true,
        .tags = { ":1" },
      },
    };
    snapshot->focused_window_id = 5;
    snapshot->focused_output_id = 1;
    return snapshot;
  }()));
  engine.emit_event(
    "window.map", glz::generic { { "id", 5 }, { "initial", true } }
  );
  if (!engine.wait_until_idle(1000ms))
    return false;
  (void)take_actions(engine, 500);
  return expect(
    engine,
    "import ura from 'ura';"
    " globalThis.__ura_eval_result = String(ura.window.get(5).floating);",
    "true"
  );
}

bool test_state_events() {
  TestEngine engine;
  if (!expect(
        engine,
        R"JS(import { createExtensionApi } from 'ura';
const api = createExtensionApi('state-events-test');
globalThis.__state_log = [];
api.on(['window.floating', 'window.fullscreen'], (data, name) => {
  const value = name === 'window.floating' ? data.floating : data.fullscreen;
  globalThis.__state_log.push(name + ':' + data.id + ':' + value);
});
globalThis.__ura_eval_result = 'subscribed';
)JS",
        "subscribed"
      ))
    return false;
  engine.emit_event(
    "window.floating", glz::generic { { "id", 7 }, { "floating", true } }
  );
  engine.emit_event(
    "window.fullscreen", glz::generic { { "id", 7 }, { "fullscreen", true } }
  );
  engine.emit_event(
    "window.floating", glz::generic { { "id", 7 }, { "floating", false } }
  );
  if (!engine.wait_until_idle(1000ms))
    return false;
  return expect(
    engine,
    "globalThis.__ura_eval_result = globalThis.__state_log.join(',');",
    "window.floating:7:true,window.fullscreen:7:true,window.floating:7:false"
  );
}

bool test_window_order_primitives() {
  TestEngine engine;
  auto snapshot = std::make_shared<WorldState>();
  snapshot->outputs = { OutputInfo {
    .id = 1,
    .name = "OUT-1",
    .width = 1000,
    .height = 600,
    .usable_width = 1000,
    .usable_height = 600,
    .focused = true,
    .tags = { ":1" },
  } };
  for (uint64_t id : { 7, 8, 9 }) {
    snapshot->windows.push_back(
      WindowInfo {
        .id = id,
        .app_id = "app",
        .title = "app",
        .output = 1,
        .width = 100,
        .height = 100,
        .mapped = true,
        .tags = { ":1" },
      }
    );
  }
  snapshot->focused_window_id = 7;
  snapshot->focused_output_id = 1;
  engine.set_state(snapshot);
  if (!expect(
        engine,
        R"JS(import ura from 'ura';
const order = () => ura.window.all().map((window) => window.id).join(',');
globalThis.__ura_eval_result = [
  ura.window.swapOrder(7, 9),
  order(),
  ura.window.swapOrder(7, 999),
  ura.window.moveBefore(7, 8),
  order(),
  ura.window.moveBefore(7, 7),
].join('|');
)JS",
        "true|9,8,7|false|true|9,7,8|false"
      ))
    return false;
  auto actions = take_actions(engine);
  if (!actions)
    return false;
  bool saw_swap = false;
  bool saw_move = false;
  for (const auto& action : *actions) {
    if (std::get_if<WindowSwapOrder>(&action))
      saw_swap = true;
    if (std::get_if<WindowMoveBefore>(&action))
      saw_move = true;
  }
  return saw_swap && saw_move;
}

bool test_layout_factory() {
  TestEngine engine;
  auto snapshot = std::make_shared<WorldState>();
  snapshot->outputs = { OutputInfo {
    .id = 1,
    .name = "OUT-1",
    .width = 1000,
    .height = 600,
    .usable_width = 1000,
    .usable_height = 600,
    .focused = true,
    .tags = { ":1" },
  } };
  snapshot->windows = {
    WindowInfo {
      .id = 7,
      .app_id = "app",
      .title = "app",
      .output = 1,
      .width = 100,
      .height = 100,
      .mapped = true,
      .tags = { ":1" },
    },
    WindowInfo {
      .id = 8,
      .app_id = "app",
      .title = "app",
      .output = 1,
      .width = 100,
      .height = 100,
      .mapped = true,
      .tags = { ":1" },
    },
  };
  snapshot->focused_window_id = 7;
  snapshot->focused_output_id = 1;
  engine.set_state(snapshot);
  if (!expect(
        engine,
        R"JS(import ura from 'ura';
globalThis.__arranges = 0;
globalThis.__events = [];
globalThis.__disposed = 0;
globalThis.__handle = ura.layout.register('factory', {
  defaults: { step: 10 },
  create(config) {
    let offset = 0;
    return {
      arrange(ctx) {
        globalThis.__arranges++;
        const rects = new Map();
        ctx.windows.forEach((window, index) => rects.set(window.id, {
          x: offset + index * config.step, y: 0, width: 50, height: 50,
        }));
        return rects;
      },
      actions: {
        shift: {
          description: 'Shift windows',
          run(ctx, args) {
            offset += args && typeof args.step === 'number'
              ? args.step : config.step;
            return true;
          },
        },
      },
      onEvent(name, data, ctx) {
        globalThis.__events.push(name);
        return name === 'window.focus';
      },
      dispose() { globalThis.__disposed++; },
    };
  },
});
ura.layout.configure({
  default: 'factory', inner: 0, outer: 0,
  keybinds: { shift: 'super+shift+s', next: 'super+n' },
});
globalThis.__ura_eval_result = [
  ura.layout.list().join(','),
  ura.keybinds().map((entry) => entry.combo + ':' + entry.description).sort().join('|'),
].join(';');
)JS",
        "factory;super+n:Cycle to the next layout|super+shift+s:Shift windows"
      ))
    return false;
  auto actions = take_actions(engine);
  if (!actions)
    return false;
  std::string shift_command;
  for (const auto& action : *actions) {
    auto* table = std::get_if<RegisterKeybindTable>(&action);
    if (!table)
      continue;
    for (const auto& spec : table->keybinds)
      if (spec.key == "s")
        shift_command = spec.command;
  }
  if (shift_command.empty())
    return false;
  if (!expect(
        engine,
        "import ura from 'ura';"
        " globalThis.__ura_eval_result ="
        " String(ura.layout.dispatch('shift'));",
        "true"
      ))
    return false;
  auto shifted = take_actions(engine);
  if (!shifted)
    return false;
  auto shifted7 = geometry_for_opt(*shifted, 7);
  if (!shifted7 || shifted7->x != 10)
    return false;
  if (!expect(
        engine,
        "import ura from 'ura';"
        " globalThis.__ura_run_command('" + shift_command + "');"
        " globalThis.__ura_eval_result = 'ok';",
        "ok"
      ))
    return false;
  auto keybound = take_actions(engine);
  if (!keybound)
    return false;
  auto keybound7 = geometry_for_opt(*keybound, 7);
  if (!keybound7 || keybound7->x != 20)
    return false;
  if (!expect(
        engine,
        "globalThis.__ura_eval_result ="
        " String(globalThis.__arranges);",
        "3"
      ))
    return false;
  engine.emit_event("window.focus", glz::generic { { "id", 7 } });
  if (
    !expect(
      engine,
      "globalThis.__ura_eval_result ="
      " [globalThis.__arranges, globalThis.__events.join(',')].join('|');",
      "4|window.focus"
    )
  )
    return false;
  if (
    !expect(
      engine,
      "globalThis.__handle.dispose();"
      " import ura from 'ura';"
      " globalThis.__ura_eval_result ="
      " globalThis.__disposed + '|' + ura.layout.list().join(',');",
      "1|"
    )
  )
    return false;

  // Legacy plain-object strategies keep focus_tracks_viewport semantics via
  // the compatibility adapter.
  TestEngine legacy;
  legacy.set_state(snapshot);
  if (!expect(
        legacy,
        R"JS(import ura from 'ura';
globalThis.__legacy_arranges = 0;
ura.layout.register({
  name: 'legacy',
  arrange(ctx) {
    globalThis.__legacy_arranges++;
    return new Map(ctx.windows.map((window) => [
      window.id, { x: 0, y: 0, width: 40, height: 40 },
    ]));
  },
  focus_tracks_viewport: true,
});
ura.layout.configure({ default: 'legacy' });
globalThis.__ura_eval_result = 'ok';
)JS",
        "ok"
      ))
    return false;
  (void)take_actions(legacy);
  if (!expect(
        legacy,
        "globalThis.__ura_eval_result ="
        " String(globalThis.__legacy_arranges);",
        "1"
      ))
    return false;
  legacy.emit_event("window.focus", glz::generic { { "id", 7 } });
  return expect(
    legacy,
    "globalThis.__ura_eval_result ="
    " String(globalThis.__legacy_arranges);",
    "2"
  );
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
    && types.find("use<Options = undefined, Result") != std::string_view::npos
    && types.find("interface TagApi") != std::string_view::npos
    && types.find("registerTransition") != std::string_view::npos
    && types.find("declare module \"ura/layouts\"") == std::string_view::npos;
}

} // namespace

int main(int argc, char** argv) {
  if (argc != 2) {
    std::cerr << "Expected one test case name\n";
    return 2;
  }

  std::string_view name { argv[1] };
  bool passed = false;
  if (name == "eval-isolation")
    passed = test_eval_isolation();
  else if (name == "interrupt")
    passed = test_interrupt();
  else if (name == "direct-queries")
    passed = test_direct_queries();
  else if (name == "spawn-commands")
    passed = test_spawn_commands();
  else if (name == "scoped-shell-api")
    passed = test_scoped_shell_api();
  else if (name == "easing-validation")
    passed = test_easing_validation();
  else if (name == "extension")
    passed = test_extension_lifecycle();
  else if (name == "modules")
    passed = test_module_loading();
  else if (name == "module-errors")
    passed = test_module_errors();
  else if (name == "window-commands")
    passed = test_window_commands();
  else if (name == "keybind-chords")
    passed = test_keybind_chords();
  else if (name == "keybind-dispatch")
    passed = test_keybind_dispatch();
  else if (name == "timer-validation")
    passed = test_timer_validation();
  else if (name == "ondispose")
    passed = test_ondispose();
  else if (name == "multi-event")
    passed = test_multi_event();
  else if (name == "rect-helpers")
    passed = test_rect_helpers();
  else if (name == "toggle-helpers")
    passed = test_toggle_helpers();
  else if (name == "floating-geometry")
    passed = test_floating_geometry_and_layers();
  else if (name == "use-passthrough")
    passed = test_use_passthrough();
  else if (name == "keybinds-introspection")
    passed = test_keybinds_introspection();
  else if (name == "state-events")
    passed = test_state_events();
  else if (name == "api-parity")
    passed = test_script_api_parity();
  else if (name == "window-rule-geometry")
    passed = test_window_rule_geometry();
  else if (name == "config-ergonomics")
    passed = test_config_ergonomics();
  else if (name == "layout-standalone")
    passed = test_layout_standalone();
  else if (name == "window-order")
    passed = test_window_order_primitives();
  else if (name == "layout-factory")
    passed = test_layout_factory();
  else if (name == "animation-standalone")
    passed = test_animation_standalone();
  else if (name == "runtime-commands")
    passed = test_runtime_commands();
  else if (name == "command-dispose")
    passed = test_command_dispose();
  else if (name == "use-scope")
    passed = test_use_scope();
  else if (name == "reload-from-disk")
    passed = test_reload_from_disk();
  else if (name == "reload-validation")
    passed = test_reload_validation();
  else if (name == "init-lookup")
    passed = test_init_lookup() && test_init_script();
  else if (name == "init-errors")
    passed = test_init_errors();
  else if (name == "listener-options")
    passed = test_listener_options();
  else if (name == "lifecycle-events")
    passed = test_lifecycle_events();
  else if (name == "input-namespaces")
    passed = test_input_namespaces();
  else if (name == "env-namespace")
    passed = test_env_namespace();
  else if (name == "window-capabilities")
    passed = test_window_capabilities();
  else if (name == "regex-rules")
    passed = test_regex_rules();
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
