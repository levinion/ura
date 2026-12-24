#include "script/engine.hpp"
#include "test_script_host.hpp"
#include "script/events.hpp"
#include "script/plugin.hpp"
#include "util/keybinding.hpp"
#include "script/init.hpp"
#include "cli/init.hpp"
#include "script/runtime.hpp"

#include <algorithm>
#include <climits>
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
#include <string>
#include <string_view>
#include <thread>
#include <unistd.h>

namespace {

using namespace std::chrono_literals;
using ura::OutputInfo;
using ura::WindowInfo;
using ura::test::CompositorReload;
using ura::test::CursorSetShape;
using ura::test::CursorSetTheme;
using ura::test::CursorSetVisible;
using ura::test::EnvSet;
using ura::test::EnvUnset;
using ura::test::IdleNotifyActivity;
using ura::test::IdleSetInhibitor;
using ura::test::InputSetKeyboard;
using ura::test::InputSetPointer;
using ura::test::InputSetTouchpad;
using ura::test::OutputSelectTags;
using ura::test::RecordedAction;
using ura::test::RegisterKeybindTable;
using ura::test::SpawnProcess;
using ura::test::TestEngine;
using ura::test::WindowBeginMove;
using ura::test::WindowBeginResize;
using ura::test::WindowClose;
using ura::test::WindowFocus;
using ura::test::WindowSetBorderColor;
using ura::test::WindowSetGeometry;
using ura::test::WindowSetOpacity;
using ura::test::WindowSetTags;
using ura::test::WindowSetZIndex;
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

std::shared_ptr<WorldState> layout_snapshot(const std::vector<uint64_t>& ids) {
  auto snapshot = std::make_shared<WorldState>();
  snapshot->outputs = { OutputInfo {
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
  snapshot->focused_window_id =
    ids.empty() ? std::nullopt : std::optional<uint64_t>(ids.front());
  snapshot->focused_output_id = 1;
  return snapshot;
}

std::optional<WindowSetGeometry>
geometry_for(const std::vector<RecordedAction>& commands, uint64_t id) {
  std::optional<WindowSetGeometry> result;
  for (const auto& command : commands) {
    auto* geometry = std::get_if<WindowSetGeometry>(&command);
    if (geometry && geometry->id == id)
      result = *geometry;
  }
  return result;
}

std::optional<ura::test::WindowAnimateClose>
close_animation_for(const std::vector<RecordedAction>& commands, uint64_t id) {
  std::optional<ura::test::WindowAnimateClose> result;
  for (const auto& command : commands) {
    auto* anim = std::get_if<ura::test::WindowAnimateClose>(&command);
    if (anim && anim->id == id)
      result = *anim;
  }
  return result;
}

std::vector<WindowSetGeometry>
geometries_for(const std::vector<RecordedAction>& commands, uint64_t id) {
  std::vector<WindowSetGeometry> result;
  for (const auto& command : commands) {
    auto* geometry = std::get_if<WindowSetGeometry>(&command);
    if (geometry && geometry->id == id)
      result.push_back(*geometry);
  }
  return result;
}

std::shared_ptr<WorldState> tag_snapshot() {
  auto snapshot = std::make_shared<WorldState>();
  snapshot->outputs = { OutputInfo {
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
    WindowInfo {
      .id = 7,
      .app_id = "one",
      .title = "one",
      .output = 1,
      .width = 100,
      .height = 100,
      .mapped = true,
      .tags = { ":1" },
    },
    WindowInfo {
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
  TestEngine engine;
  engine.set_state(tag_snapshot());

  if (
    !expect(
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
    )
  )
    return false;
  return true;
}

bool test_tag_marks() {
  TestEngine engine;
  engine.set_state(tag_snapshot());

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
  if (take_actions(engine, 100))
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
  auto added = take_actions(engine);
  if (!added || added->size() != 1)
    return false;
  auto* add = std::get_if<WindowSetTags>(&added->front());
  if (!add || add->tags != std::vector<std::string> { ":1", ":2" })
    return false;

  auto toggled_snapshot = tag_snapshot();
  toggled_snapshot->windows[0].tags = { ":1", ":2" };
  engine.set_state(toggled_snapshot);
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
  auto removed = take_actions(engine);
  if (!removed || removed->empty())
    return false;
  auto* remove = std::get_if<WindowSetTags>(&removed->front());
  return remove && remove->tags == std::vector<std::string> { ":2" };
}

std::shared_ptr<WorldState>
tags_snapshot(std::vector<std::string> output_tags) {
  auto snapshot = tag_snapshot();
  snapshot->outputs[0].tags = std::move(output_tags);
  return snapshot;
}

bool test_output_tags() {
  TestEngine engine;

  engine.set_state(tags_snapshot({ ":1" }));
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
  auto toggled = take_actions(engine);
  if (!toggled || toggled->size() != 1)
    return false;
  auto* select = std::get_if<OutputSelectTags>(&toggled->front());
  if (!select || select->tags != std::vector<std::string> { ":1", "web:1" })
    return false;

  engine.set_state(tags_snapshot({ ":1", "web:1" }));
  if (!expect(
        engine,
        R"JS(import ura from 'ura';
const output = ura.output.get(1);
output.restoreTags();
globalThis.__ura_eval_result = "ok";
)JS",
        "ok"
      ))
    return false;
  auto previous = take_actions(engine);
  if (!previous || previous->size() != 1)
    return false;
  auto* back = std::get_if<OutputSelectTags>(&previous->front());
  if (!back || back->tags != std::vector<std::string> { ":1" })
    return false;

  engine.set_state(tags_snapshot({ "web:1" }));
  if (!expect(
        engine,
        R"JS(import ura from 'ura';
ura.output.get(1).nextIndex();
globalThis.__ura_eval_result = "ok";
)JS",
        "ok"
      ))
    return false;
  auto stepped = take_actions(engine);
  if (!stepped || stepped->size() != 1)
    return false;
  auto* next = std::get_if<OutputSelectTags>(&stepped->front());
  if (!next || next->tags != std::vector<std::string> { "web:2" })
    return false;

  engine.set_state(tags_snapshot({ "web:2" }));
  if (!expect(
        engine,
        R"JS(import ura from 'ura';
ura.output.get(1).prevIndex();
globalThis.__ura_eval_result = "ok";
)JS",
        "ok"
      ))
    return false;
  auto reversed = take_actions(engine);
  if (!reversed || reversed->size() != 1)
    return false;
  auto* prev = std::get_if<OutputSelectTags>(&reversed->front());
  if (!prev || prev->tags != std::vector<std::string> { "web:1" })
    return false;

  engine.set_state(tags_snapshot({ "web:1" }));
  if (!expect(
        engine,
        R"JS(import ura from 'ura';
ura.output.get(1).nextNamespace();
globalThis.__ura_eval_result = "ok";
)JS",
        "ok"
      ))
    return false;
  auto namespaces = take_actions(engine);
  if (!namespaces || namespaces->size() != 1)
    return false;
  auto* wrapped = std::get_if<OutputSelectTags>(&namespaces->front());
  if (!wrapped || wrapped->tags != std::vector<std::string> { ":1" })
    return false;

  engine.set_state(tags_snapshot({ ":1" }));
  if (!expect(
        engine,
        R"JS(import ura from 'ura';
ura.output.get(1).prevNamespace();
globalThis.__ura_eval_result = "ok";
)JS",
        "ok"
      ))
    return false;
  auto wrapped_back = take_actions(engine);
  if (!wrapped_back || wrapped_back->size() != 1)
    return false;
  auto* previous_namespace =
    std::get_if<OutputSelectTags>(&wrapped_back->front());
  if (
    !previous_namespace
    || previous_namespace->tags != std::vector<std::string> { "web:1" }
  )
    return false;

  engine.set_state(tags_snapshot({ ":1" }));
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
  TestEngine engine;
  engine.set_state(tag_snapshot());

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
  auto commands = take_actions(engine);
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
  auto invalid = take_actions(engine);
  if (!invalid || invalid->size() != 1)
    return false;
  auto* fallback = std::get_if<WindowSetGeometry>(&invalid->front());
  if (
    !fallback || fallback->from || fallback->from_opacity || fallback->opacity
    || fallback->rotation
  )
    return false;

  // Negative from-size clamps to zero; huge coordinates clamp to the int
  // range instead of overflowing the narrowing cast.
  if (!expect(
        engine,
        R"JS(import ura from 'ura';
const win = ura.window.get(7);
win.setGeometry(10, 20, 300, 200, {
  from: { x: 1e30, y: -1e30, width: -100, height: -100 },
});
globalThis.__ura_eval_result = "ok";
)JS",
        "ok"
      ))
    return false;
  auto clamped = take_actions(engine);
  if (!clamped || clamped->size() != 1)
    return false;
  auto* clamped_geom = std::get_if<WindowSetGeometry>(&clamped->front());
  return clamped_geom && clamped_geom->from && clamped_geom->from->width == 0
    && clamped_geom->from->height == 0 && clamped_geom->from->x == INT_MAX
    && clamped_geom->from->y == INT_MIN;
}

bool test_transition_hook() {
  TestEngine engine;
  engine.set_state(tag_snapshot());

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
  auto defaults = take_actions(engine);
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
  auto explicit_options = take_actions(engine);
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
  auto disposed = take_actions(engine);
  if (!disposed || disposed->size() != 1)
    return false;
  auto* fallback = std::get_if<WindowSetGeometry>(&disposed->front());
  return fallback && fallback->duration == 0.0 && !fallback->from;
}

bool test_layout_change_event() {
  TestEngine engine;
  engine.set_state(layout_snapshot({ 7 }));
  auto plugin = std::string(URA_PLUGIN_DIR) + "/ura-layouts/src/index.js";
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
  (void)run_command(
    engine,
    "layout.set",
    glz::generic { { "name", "master_stack" } }
  );
  (void)run_command(engine, "layout.next");
  (void)run_command(
    engine,
    "layout.toggle",
    glz::generic { { "name", "monocle" } }
  );
  (void)run_command(engine, "layout.prev");
  return evaluate(engine, "globalThis.__layout_changes.join('|')")
    == "columns>master_stack@tag:1::1|"
       "master_stack>monocle@tag:1::1|"
       "monocle>master_stack@tag:1::1|"
       "master_stack>columns@tag:1::1";
}

bool test_layout_keybinds() {
  auto plugin = std::string(URA_PLUGIN_DIR) + "/ura-layouts/src/index.js";
  TestEngine engine;
  engine.set_state(layout_snapshot({ 7, 8 }));
  if (!expect(
        engine,
        "import layouts from \"" + plugin
          + "\";\n"
            "import { createExtensionApi } from 'ura';\n"
            "globalThis.__kbCtl = createExtensionApi('ctl-kb').use(layouts, {"
            " default: 'columns',"
            " keybinds: {"
            "  next: 'super+space',"
            "  focus_left: ['super+h', 'super+left'],"
            "  promote: 'super+enter',"
            " } });\n"
            "globalThis.__ura_eval_result = 'ok';",
        "ok"
      ))
    return false;
  (void)take_actions(engine, 500);
  if (!expect(
        engine,
        R"JS(import ura from 'ura';
const byCombo = Object.fromEntries(
  ura.keybinds().map((entry) => [entry.combo, entry]),
);
globalThis.__ura_eval_result = [
  byCombo['super+space']?.description,
  byCombo['super+h']?.description,
  byCombo['super+left']?.description,
  byCombo['super+enter']?.description,
].join('/');
)JS",
        "Cycle to the next layout/Focus the nearest window to the left/"
        "Focus the nearest window to the left/"
        "Move the focused window to the master slot"
      ))
    return false;
  return expect(
    engine,
    "import ura from 'ura';\n"
    "globalThis.__kbCtl.dispose();\n"
    "globalThis.__ura_eval_result = String(ura.keybinds().length);",
    "0"
  );
}

bool test_keybind_rewire() {
  auto animations =
    std::string(URA_PLUGIN_DIR) + "/ura-animations/src/index.js";
  auto layouts = std::string(URA_PLUGIN_DIR) + "/ura-layouts/src/index.js";

  // Animation toggle keybind re-registers after its plugin scope is disposed.
  {
    TestEngine engine;
    engine.set_state(layout_snapshot({ 7 }));
    auto mount = [&](const char* scope) {
      return expect(
        engine,
        "import animations from \"" + animations
          + "\";\n"
            "import { createExtensionApi } from 'ura';\n"
            "globalThis.__animRewire = createExtensionApi('"
          + scope
          + "').use(animations, { keybinds: { toggle: 'super+shift+a' } });\n"
            "globalThis.__ura_eval_result = 'ok';",
        "ok"
      );
    };
    auto count = [&]() {
      return evaluate(
        engine,
        R"JS(import ura from 'ura';
const matches = ura.keybinds().filter(
  (entry) => entry.combo === 'super+shift+a'
    && entry.description === 'Toggle animations',
);
globalThis.__ura_eval_result = String(matches.length);
)JS"
      );
    };
    if (!mount("anim-rewire-a") || count() != "1")
      return false;
    // Reconfiguring the same active scope does not duplicate registrations.
    if (
      !expect(
        engine,
        "globalThis.__animRewire.configure("
        " { keybinds: { toggle: 'super+shift+a' } });\n"
        "globalThis.__ura_eval_result = 'ok';",
        "ok"
      )
      || count() != "1"
    )
      return false;
    if (!expect(
          engine,
          "import ura from 'ura';\n"
          "globalThis.__animRewire.dispose();\n"
          "globalThis.__ura_eval_result = String(ura.keybinds().length);",
          "0"
        ))
      return false;
    engine.clear_actions();
    if (!mount("anim-rewire-b") || count() != "1")
      return false;
    // The remounted keybind is wired in the host table and its command toggles.
    auto actions = take_actions(engine, 500);
    if (!actions)
      return false;
    std::string toggle_command;
    for (const auto& action : *actions) {
      auto* table = std::get_if<RegisterKeybindTable>(&action);
      if (!table)
        continue;
      for (const auto& spec : table->keybinds)
        if (spec.key == "a")
          toggle_command = spec.command;
    }
    if (toggle_command.empty())
      return false;
    if (!expect(
          engine,
          "import ura from 'ura';\n"
          "globalThis.__ura_run_command('" + toggle_command + "');\n"
          "globalThis.__ura_eval_result ="
          " String(ura.animation.isEnabled());",
          "false"
        ))
      return false;
  }

  // Layout global and per-layout keybinds re-register after remount.
  {
    TestEngine engine;
    engine.set_state(layout_snapshot({ 7, 8 }));
    auto mount = [&](const char* scope) {
      return expect(
        engine,
        "import layouts from \"" + layouts
          + "\";\n"
            "import { createExtensionApi } from 'ura';\n"
            "globalThis.__layoutRewire = createExtensionApi('"
          + scope
          + "').use(layouts, {\n"
            "  default: 'columns',\n"
            "  keybinds: { next: 'super+space', promote: 'super+enter' },\n"
            "  columns: { keybinds: { promote: 'super+p' } },\n"
            "});\n"
            "globalThis.__ura_eval_result = 'ok';",
        "ok"
      );
    };
    auto summary = [&]() {
      return evaluate(
        engine,
        R"JS(import ura from 'ura';
const byCombo = Object.fromEntries(
  ura.keybinds().map((entry) => [entry.combo, entry.description]),
);
globalThis.__ura_eval_result = [
  ura.keybinds().length,
  byCombo['super+space'],
  byCombo['super+enter'],
  byCombo['super+p'],
].join('/');
)JS"
      );
    };
    const std::string expected =
      "3/Cycle to the next layout/Move the focused window to the master slot/"
      "columns:promote";
    if (!mount("layout-rewire-a") || summary() != expected)
      return false;
    (void)take_actions(engine, 500);
    // Reconfiguring the same active scope does not duplicate registrations.
    if (
      !expect(
        engine,
        "globalThis.__layoutRewire.configure("
        " { keybinds: { next: 'super+space', promote: 'super+enter' } });\n"
        "globalThis.__ura_eval_result = 'ok';",
        "ok"
      )
      || summary() != expected
    )
      return false;
    (void)take_actions(engine, 500);
    if (!expect(
          engine,
          "import ura from 'ura';\n"
          "globalThis.__layoutRewire.dispose();\n"
          "globalThis.__ura_eval_result = String(ura.keybinds().length);",
          "0"
        ))
      return false;
    engine.clear_actions();
    if (!mount("layout-rewire-b") || summary() != expected)
      return false;
    (void)take_actions(engine, 500);
  }
  return true;
}

bool test_layout_pure_tiling() {
  // Every built-in strategy is a pure tiling function: floating and
  // fullscreen windows are orthogonal states skipped by all of them,
  // and there is no "floating" layout.
  auto plugin = std::string(URA_PLUGIN_DIR) + "/ura-layouts/src/index.js";
  TestEngine engine;
  auto snapshot = layout_snapshot({ 7, 8, 9 });
  snapshot->windows[2].fullscreen = true;
  engine.set_state(snapshot);
  if (!expect(
        engine,
        "import layouts from \"" + plugin
          + "\";\n"
            "import { createExtensionApi } from 'ura';\n"
            "createExtensionApi('pure').use(layouts, { default: 'columns' });\n"
            "globalThis.__ura_eval_result = 'ok';",
        "ok"
      ))
    return false;
  (void)take_actions(engine, 500);
  engine.emit_event(
    "window.floating",
    glz::generic { { "id", 8 }, { "floating", true } }
  );
  engine.emit_event(
    "window.floating",
    glz::generic { { "id", 9 }, { "floating", true } }
  );
  if (!engine.wait_until_idle(1000ms))
    return false;
  (void)take_actions(engine, 500);
  for (const char* name : { "columns",
                            "rows",
                            "master_stack",
                            "halves",
                            "grid",
                            "spiral",
                            "monocle",
                            "scrolling" }) {
    (void)run_command(engine, "layout.set", glz::generic { { "name", name } });
    auto rects = take_actions(engine, 500);
    if (!rects)
      return false;
    if (
      !geometry_for(*rects, 7) || geometry_for(*rects, 8)
      || geometry_for(*rects, 9)
    )
      return false;
  }
  (void)
    run_command(engine, "layout.set", glz::generic { { "name", "floating" } });
  (void)take_actions(engine, 200);
  return evaluate(
           engine,
           R"JS(import ura from 'ura';
globalThis.__ura_eval_result = ura.runCommand("layout.current").layout;
)JS"
         )
    == "scrolling";
}

bool test_layout_config_blocks() {
  auto plugin = std::string(URA_PLUGIN_DIR) + "/ura-layouts/src/index.js";
  auto mount = [&](TestEngine& engine, const std::string& options) {
    return expect(
      engine,
      "import layouts from \"" + plugin + "\";\n"
      "import { createExtensionApi } from 'ura';\n"
      "globalThis.__ctl ="
      " createExtensionApi('cfg').use(layouts, " + options + ");\n"
      "globalThis.__ura_eval_result = 'ok';",
      "ok"
    );
  };

  // master_stack ratio from its own config block.
  {
    TestEngine engine;
    engine.set_state(layout_snapshot({ 7, 8 }));
    if (!mount(engine, "{ master_stack: { ratio: 0.7 } }"))
      return false;
    (void)take_actions(engine, 500);
    (void)run_command(
      engine,
      "layout.set",
      glz::generic { { "name", "master_stack" } }
    );
    auto rects = take_actions(engine, 500);
    auto g7 = rects ? geometry_for(*rects, 7) : std::nullopt;
    if (!g7 || g7->width != 679)
      return false;
  }
  // scrolling column_width from its block.
  {
    TestEngine engine;
    engine.set_state(layout_snapshot({ 7, 8, 9 }));
    if (!mount(
          engine,
          "{ default: 'scrolling', scrolling: { column_width: 0.25 } }"
        ))
      return false;
    auto rects = take_actions(engine, 500);
    auto g7 = rects ? geometry_for(*rects, 7) : std::nullopt;
    if (!g7 || g7->width != 245)
      return false;
  }
  // scrolling column_widths presets cycle through the block's list.
  {
    TestEngine engine;
    engine.set_state(layout_snapshot({ 7, 8 }));
    if (!mount(
          engine,
          "{ default: 'scrolling',"
          " scrolling: { column_widths: [0.25, 0.75] } }"
        ))
      return false;
    (void)take_actions(engine, 500);
    if (!expect(
          engine,
          "globalThis.__ctl.dispatch('cycle_column_width');"
          " globalThis.__ura_eval_result = 'ok';",
          "ok"
        ))
      return false;
    auto rects = take_actions(engine, 500);
    auto g7 = rects ? geometry_for(*rects, 7) : std::nullopt;
    if (!g7 || g7->width != 735)
      return false;
  }
  // scrolling center_focused keeps the focused column centered.
  // (The middle window is used because the last column cannot center
  // once the right-edge pan clamp engages.)
  {
    TestEngine engine;
    auto snapshot = layout_snapshot({ 7, 8, 9 });
    snapshot->focused_window_id = 8;
    engine.set_state(snapshot);
    if (!mount(
          engine,
          "{ default: 'scrolling',"
          " scrolling: { center_focused: true } }"
        ))
      return false;
    auto rects = take_actions(engine, 500);
    auto g8 = rects ? geometry_for(*rects, 8) : std::nullopt;
    return g8 && g8->x + g8->width / 2 == 500;
  }
}

bool test_layout_keybind_routing() {
  auto plugin = std::string(URA_PLUGIN_DIR) + "/ura-layouts/src/index.js";
  TestEngine engine;
  engine.set_state(layout_snapshot({ 7, 8 }));
  if (!expect(
        engine,
        "import layouts from \"" + plugin
          + "\";\n"
            "import { createExtensionApi } from 'ura';\n"
            "globalThis.__kbCtl = createExtensionApi('ctl-kb').use(layouts, {\n"
            "  default: 'columns',\n"
            "  columns: { keybinds: { promote: 'super+c' } },\n"
            "  scrolling: { keybinds: { cycle_column_width: 'super+c',"
            " center_column: 'super+x' } },\n"
            "});\n"
            "globalThis.__ura_eval_result = 'ok';",
        "ok"
      ))
    return false;
  (void)take_actions(engine, 500);
  // One registration per unique chord, listing every layout mapping.
  if (!expect(
        engine,
        R"JS(import ura from 'ura';
const list = ura.keybinds();
const shared = list.filter((entry) => entry.combo === 'super+c');
const centered = list.find((entry) => entry.combo === 'super+x');
globalThis.__ura_eval_result = [
  shared.length,
  shared[0]?.description.includes('columns:promote'),
  shared[0]?.description.includes('scrolling:cycle_column_width'),
  centered?.description.includes('scrolling:center_column'),
].join('/');
)JS",
        "1/true/true/true"
      ))
    return false;
  return expect(
    engine,
    "import ura from 'ura';\n"
    "globalThis.__kbCtl.dispose();\n"
    "globalThis.__ura_eval_result = String(ura.keybinds().length);",
    "0"
  );
}

bool test_layout_dispatch_register() {
  auto plugin = std::string(URA_PLUGIN_DIR) + "/ura-layouts/src/index.js";
  TestEngine engine;
  engine.set_state(layout_snapshot({ 7, 8 }));
  if (
    !expect(
      engine,
      "import layouts, { defineLayout } from \"" + plugin
        + "\";\n"
          "import { createExtensionApi } from 'ura';\n"
          "globalThis.__ctl ="
          " createExtensionApi('disp').use(layouts, { default: 'columns' });\n"
          "globalThis.__ctl.register(defineLayout({\n"
          "  name: 'diag2',\n"
          "  defaults: { step: 30 },\n"
          "  arrange(ctx) {\n"
          "    const rects = new Map();\n"
          "    ctx.windows.forEach((window, index) => rects.set(window.id, {\n"
          "      x: ctx.area.x + index * ctx.config.step,\n"
          "      y: ctx.area.y, width: 100, height: 100 }));\n"
          "    return rects;\n"
          "  },\n"
          "  actions: {\n"
          "    bump(ctx) { ctx.config.step += 10; return true; },\n"
          "  },\n"
          "}), { step: 40 });\n"
          "globalThis.__ctl.set('diag2');\n"
          "globalThis.__ura_eval_result = 'ok';",
      "ok"
    )
  )
    return false;
  (void)take_actions(engine, 500);
  if (!expect(
        engine,
        "globalThis.__ura_eval_result ="
        " String(globalThis.__ctl.dispatch('bump'));",
        "true"
      ))
    return false;
  auto bumped = take_actions(engine, 500);
  if (!bumped)
    return false;
  auto g8 = geometry_for(*bumped, 8);
  if (!g8 || g8->x != 60) // register config 40, then bump +10
    return false;
  if (!expect(
        engine,
        "globalThis.__ura_eval_result ="
        " String(globalThis.__ctl.dispatch('nope'));",
        "false"
      ))
    return false;
  if (
    run_command(
      engine,
      "layout.dispatch",
      glz::generic { { "action", "bump" } }
    )
    != "true"
  )
    return false;
  auto via_command = take_actions(engine, 500);
  if (!via_command)
    return false;
  auto c8 = geometry_for(*via_command, 8);
  return c8 && c8->x == 70;
}

bool test_scrolling_width_keys() {
  auto plugin = std::string(URA_PLUGIN_DIR) + "/ura-layouts/src/index.js";
  TestEngine engine;
  auto initial = layout_snapshot({ 7, 8, 9 });
  initial->focused_window_id = 9;
  engine.set_state(initial);
  if (!expect(
        engine,
        "import layouts from \"" + plugin
          + "\";\n"
            "import { createExtensionApi } from 'ura';\n"
            "globalThis.__ctl = createExtensionApi('scroll-keys').use(layouts,"
            " { default: 'scrolling' });\n"
            "globalThis.__ura_eval_result = 'ok';",
        "ok"
      ))
    return false;
  (void)take_actions(engine, 500);
  if (!expect(
        engine,
        "globalThis.__ctl.dispatch('cycle_column_width');"
        " globalThis.__ura_eval_result = 'ok';",
        "ok"
      ))
    return false;
  auto widened = take_actions(engine, 500);
  if (!widened)
    return false;
  auto w9 = geometry_for(*widened, 9);
  if (!w9 || w9->width != 653)
    return false;

  // Moving the window to another tag keeps its column width.
  auto moved = layout_snapshot({ 7, 8, 9 });
  moved->focused_window_id = 9;
  moved->windows[2].tags = { ":2" };
  moved->outputs[0].tags = { ":1", ":2" };
  engine.set_state(moved);
  engine.emit_event("window.tags", glz::generic { { "id", 9 } });
  if (!engine.wait_until_idle(1000ms))
    return false;
  auto after_move = take_actions(engine, 500);
  if (!after_move)
    return false;
  auto m9 = geometry_for(*after_move, 9);
  if (!m9 || m9->width != 653)
    return false;

  // Closing prunes the width entry: a later window reusing the id
  // starts from the default column width again.
  engine.set_state(layout_snapshot({ 7, 8 }));
  engine.emit_event("window.close", glz::generic { { "id", 9 } });
  if (!engine.wait_until_idle(1000ms))
    return false;
  (void)take_actions(engine, 500);
  auto reopened = layout_snapshot({ 7, 8, 9 });
  reopened->focused_window_id = 9;
  engine.set_state(reopened);
  engine.emit_event("window.map", glz::generic { { "id", 9 } });
  if (!engine.wait_until_idle(1000ms))
    return false;
  auto after_reopen = take_actions(engine, 500);
  if (!after_reopen)
    return false;
  auto r9 = geometry_for(*after_reopen, 9);
  return r9 && r9->width == 490;
}

bool test_animation_dynamic_style() {
  auto plugin = std::string(URA_PLUGIN_DIR) + "/ura-animations/src/index.js";
  TestEngine engine;
  engine.set_state(layout_snapshot({ 7 }));
  if (
    !expect(
      engine,
      "import animations, { defineStyle } from \"" + plugin
        + "\";\n"
          "import { createExtensionApi } from 'ura';\n"
          "globalThis.__anim = createExtensionApi('anim-dyn').use(animations, {\n"
          "  window_open: { style: 'zap' },\n"
          "  keybinds: { toggle: 'super+shift+a' },\n"
          "});\n"
          "globalThis.__anim.registerStyle('zap', defineStyle({\n"
          "  open(to, settings, base) {\n"
          "    return { ...base, duration: 123, from: { ...to, width: 33 } };\n"
          "  },\n"
          "  close(from, settings, base) {\n"
          "    return { ...base, from: { ...from, width: 33 } };\n"
          "  },\n"
          "}));\n"
          "globalThis.__ura_eval_result = 'ok';",
      "ok"
    )
  )
    return false;
  if (!expect(
        engine,
        R"JS(import ura from 'ura';
const entry = ura.keybinds().find((e) => e.combo === 'super+shift+a');
globalThis.__ura_eval_result = entry?.description ?? 'missing';
)JS",
        "Toggle animations"
      ))
    return false;
  engine.set_state(layout_snapshot({ 7, 11 }));
  if (!expect(
        engine,
        R"JS(import ura from 'ura';
ura.window.get(11).setGeometry(10, 10, 100, 100);
globalThis.__ura_eval_result = "ok";
)JS",
        "ok"
      ))
    return false;
  auto opened = take_actions(engine, 500);
  if (!opened)
    return false;
  auto geom = geometry_for(*opened, 11);
  if (
    !geom || !geom->from || geom->from->width != 33 || geom->duration != 123.0
  )
    return false;
  return expect(
    engine,
    "import ura from 'ura';\n"
    "globalThis.__anim.dispose();\n"
    "globalThis.__ura_eval_result = String(ura.keybinds().length);",
    "0"
  );
}

bool test_layout_animation_hooks() {
  auto plugin = std::string(URA_PLUGIN_DIR) + "/ura-layouts/src/index.js";
  const char* strategy_js =
    "custom: { diagx: {"
    " name: 'diagx',"
    " arrange(ctx) {"
    "  const rects = new Map();"
    "  ctx.windows.forEach((window, index) => rects.set(window.id, {"
    "   rect: { x: ctx.area.x + index * 50, y: ctx.area.y,"
    "           width: 111, height: 222 },"
    "   animation: { duration: 777 },"
    "  }));"
    "  return rects;"
    " } } }";

  // With options.apply, retile routes through the hook (with ctx.layout
  // and the per-entry animation) instead of setGeometry.
  {
    TestEngine engine;
    engine.set_state(layout_snapshot({ 7, 8 }));
    if (!expect(
          engine,
          "import layouts from \"" + plugin
            + "\";\n"
              "import { createExtensionApi } from 'ura';\n"
              "globalThis.__applied = [];\n"
              "createExtensionApi('hook').use(layouts, {"
              " default: 'diagx', "
            + std::string(strategy_js)
            + ","
              " apply(window, rect, ctx, animation) {"
              "  globalThis.__applied.push([window.id, rect.width, ctx.layout,"
              "   animation ? animation.duration : null].join(':'));"
              " } });\n"
              "globalThis.__ura_eval_result = 'ok';",
          "ok"
        ))
      return false;
    if (!expect(
          engine,
          "globalThis.__ura_eval_result = globalThis.__applied.join('|');",
          "7:111:diagx:777|8:111:diagx:777"
        ))
      return false;
    auto intercepted = take_actions(engine, 400);
    if (intercepted && !intercepted->empty())
      return false;
  }

  // Without apply, { rect, animation } entries reach setGeometry as-is.
  {
    TestEngine engine;
    engine.set_state(layout_snapshot({ 7, 8 }));
    if (!expect(
          engine,
          "import layouts from \"" + plugin
            + "\";\n"
              "import { createExtensionApi } from 'ura';\n"
              "createExtensionApi('hook2').use(layouts, {"
              " default: 'diagx', "
            + std::string(strategy_js)
            + " });\n"
              "globalThis.__ura_eval_result = 'ok';",
          "ok"
        ))
      return false;
    auto rects = take_actions(engine, 500);
    if (!rects)
      return false;
    auto g7 = geometry_for(*rects, 7);
    if (!g7 || g7->width != 111 || g7->duration != 777.0)
      return false;
  }
  return true;
}

bool test_animation_hooks() {
  auto plugin = std::string(URA_PLUGIN_DIR) + "/ura-animations/src/index.js";
  const char* style_def =
    "anim.registerStyle('mv', defineStyle({"
    " open(to, settings, base, window) {"
    "  globalThis.__hits.push('style-open:' + window.id);"
    "  return { duration: 111, from: { ...to, width: 33 } }; },"
    " close(from, settings, base, window) {"
    "  globalThis.__hits.push('style-close:' + window.id);"
    "  return { from: { ...from, width: 77 } }; },"
    " move(ctx) {"
    "  globalThis.__hits.push('style-move:' + ctx.window.id + ':' + ctx.kind);"
    "  return { duration: 999, from: { ...ctx.to, width: 61 } }; },"
    "}));\n";

  // Function resolvers for open/move/close receive typed contexts.
  {
    TestEngine engine;
    engine.set_state(layout_snapshot({ 7 }));
    if (
      !expect(
        engine,
        "import animations from \"" + plugin
          + "\";\n"
            "import { createExtensionApi } from 'ura';\n"
            "globalThis.__hits = [];\n"
            "createExtensionApi('animfn').use(animations, {"
            " window_open: (ctx) => {"
            "  globalThis.__hits.push('open:' + ctx.window.id + ':' + ctx.to.width);"
            "  return { duration: 321, from: { ...ctx.to, width: 44 } }; },"
            " window_move: (ctx) => {"
            "  globalThis.__hits.push(['move', ctx.window.id, ctx.kind,"
            "   ctx.from.width, ctx.to.width, ctx.base.duration].join(':'));"
            "  return { duration: 654, from: { ...ctx.to, width: 66 } }; },"
            " window_close: (ctx) => {"
            "  globalThis.__hits.push('close:' + ctx.window.id + ':' + ctx.from.width);"
            "  return { from: { ...ctx.from, width: 55 } }; },"
            "});\n"
            "globalThis.__ura_eval_result = 'ok';",
        "ok"
      )
    )
      return false;
    engine.set_state(layout_snapshot({ 7, 11 }));
    if (!expect(
          engine,
          R"JS(import ura from 'ura';
ura.window.get(11).setGeometry(10, 10, 100, 100);
globalThis.__ura_eval_result = "ok";
)JS",
          "ok"
        ))
      return false;
    auto opened = take_actions(engine, 500);
    if (!opened)
      return false;
    auto g11 = geometry_for(*opened, 11);
    if (!g11 || !g11->from || g11->from->width != 44 || g11->duration != 321.0)
      return false;
    if (!expect(
          engine,
          R"JS(import ura from 'ura';
ura.window.get(11).move(50, 60);
globalThis.__ura_eval_result = "ok";
)JS",
          "ok"
        ))
      return false;
    auto moved = take_actions(engine, 500);
    if (!moved)
      return false;
    bool move_ok = false;
    for (auto& command : *moved) {
      if (auto* mv = std::get_if<ura::test::WindowMove>(&command))
        move_ok = mv->id == 11 && mv->from && mv->from->width == 66
          && mv->duration == 654.0;
    }
    if (!move_ok)
      return false;
    engine.emit_event("window.pre_unmap", glz::generic { { "id", 11 } });
    if (!engine.wait_until_idle(1000ms))
      return false;
    auto closed = take_actions(engine, 500);
    if (!closed)
      return false;
    if (geometry_for(*closed, 11))
      return false;
    auto c11 = close_animation_for(*closed, 11);
    if (!c11 || c11->width != 55)
      return false;
    if (!expect(
          engine,
          "globalThis.__ura_eval_result = globalThis.__hits.join('|');",
          "open:11:100|move:11:move:100:100:200|close:11:100"
        ))
      return false;
  }

  // Custom strategy: window arg in open/close, move(ctx) via window_move.style.
  {
    TestEngine engine;
    engine.set_state(layout_snapshot({ 7 }));
    if (!expect(
          engine,
          "import animations, { defineStyle } from \"" + plugin
            + "\";\n"
              "import { createExtensionApi } from 'ura';\n"
              "globalThis.__hits = [];\n"
              "const anim = createExtensionApi('animstyle').use(animations, {"
              " window_open: { style: 'mv' },"
              " window_move: { style: 'mv' },"
              " window_close: { style: 'mv' },"
              "});\n"
            + std::string(style_def) + "globalThis.__ura_eval_result = 'ok';",
          "ok"
        ))
      return false;
    engine.set_state(layout_snapshot({ 7, 11 }));
    if (!expect(
          engine,
          R"JS(import ura from 'ura';
ura.window.get(11).setGeometry(10, 10, 100, 100);
globalThis.__ura_eval_result = "ok";
)JS",
          "ok"
        ))
      return false;
    auto opened = take_actions(engine, 500);
    if (!opened)
      return false;
    auto g11 = geometry_for(*opened, 11);
    if (!g11 || !g11->from || g11->from->width != 33 || g11->duration != 111.0)
      return false;
    if (!expect(
          engine,
          R"JS(import ura from 'ura';
ura.window.get(11).move(50, 60);
globalThis.__ura_eval_result = "ok";
)JS",
          "ok"
        ))
      return false;
    auto moved = take_actions(engine, 500);
    if (!moved)
      return false;
    bool move_ok = false;
    for (auto& command : *moved) {
      if (auto* mv = std::get_if<ura::test::WindowMove>(&command))
        move_ok = mv->id == 11 && mv->from && mv->from->width == 61
          && mv->duration == 999.0;
    }
    if (!move_ok)
      return false;
    engine.emit_event("window.pre_unmap", glz::generic { { "id", 11 } });
    if (!engine.wait_until_idle(1000ms))
      return false;
    auto closed = take_actions(engine, 500);
    if (!closed)
      return false;
    if (geometry_for(*closed, 11))
      return false;
    auto c11 = close_animation_for(*closed, 11);
    if (!c11 || c11->width != 77)
      return false;
    return expect(
      engine,
      "globalThis.__ura_eval_result = globalThis.__hits.join('|');",
      "style-open:11|style-move:11:move|style-close:11"
    );
  }
}

bool test_layout_command_sync() {
  auto plugin = std::string(URA_PLUGIN_DIR) + "/ura-layouts/src/index.js";
  auto has_command = [](TestEngine& engine, const char* name) {
    auto status = engine.status();
    return std::find(status.commands.begin(), status.commands.end(), name)
      != status.commands.end();
  };
  auto load = [&](TestEngine& engine) {
    engine.set_state(layout_snapshot({ 7, 8, 9 }));
    if (
      !expect(
        engine,
        "import layouts from \"" + plugin
          + "\";\n"
            "import { createExtensionApi } from 'ura';\n"
            "globalThis.__ctl ="
            " createExtensionApi('cmdsync').use(layouts, { default: 'columns' });\n"
            "globalThis.__ura_eval_result = 'ok';",
        "ok"
      )
    )
      return false;
    (void)take_actions(engine, 500);
    return true;
  };
  auto set_layout = [&](TestEngine& engine, const char* name) {
    return expect(
             engine,
             std::string("globalThis.__ctl.set('") + name
               + "'); globalThis.__ura_eval_result = 'ok';",
             "ok"
           )
      && engine.wait_until_idle(1000ms);
  };

  // Under columns: resize/promote actions exist, scrolling-only
  // commands do not.
  {
    TestEngine engine;
    if (!load(engine))
      return false;
    if (
      !has_command(engine, "layout.expand")
      || !has_command(engine, "layout.shrink")
      || !has_command(engine, "layout.promote")
      || has_command(engine, "layout.cycle_column_width")
      || has_command(engine, "layout.center_column")
    )
      return false;
    if (run_command(engine, "layout.expand") != "true")
      return false;

    // Scrolling gains its two actions as runnable commands.
    if (!set_layout(engine, "scrolling"))
      return false;
    (void)take_actions(engine, 500);
    if (
      !has_command(engine, "layout.cycle_column_width")
      || !has_command(engine, "layout.center_column")
    )
      return false;
    if (run_command(engine, "layout.cycle_column_width") != "true")
      return false;

    // Monocle supports none of the strategy-scoped commands.
    if (!set_layout(engine, "monocle"))
      return false;
    (void)take_actions(engine, 500);
    for (const auto* name : {
           "layout.expand",
           "layout.shrink",
           "layout.promote",
           "layout.cycle_column_width",
           "layout.center_column",
         })
      if (has_command(engine, name))
        return false;

    // Switching the output to a fresh tag scope re-syncs to the
    // default (columns) strategy commands.
    auto snap = layout_snapshot({ 7, 8, 9 });
    snap->outputs[0].tags = { ":2" };
    engine.set_state(snap);
    engine.emit_event("output.tags", glz::generic { { "id", 1 } });
    if (!engine.wait_until_idle(1000ms))
      return false;
    (void)take_actions(engine, 500);
    if (
      !has_command(engine, "layout.expand")
      || !has_command(engine, "layout.promote")
      || has_command(engine, "layout.cycle_column_width")
    )
      return false;
  }

  // Directional swap: no-op at the tiling boundary under columns,
  // wraps through monocle's focus hook under monocle.
  {
    TestEngine engine;
    if (!load(engine))
      return false;
    auto columns_x = [&](TestEngine& engine) {
      auto drained = take_actions(engine, 500);
      std::array<double, 3> xs { -1, -1, -1 };
      if (!drained)
        return xs;
      const uint64_t ids[3] = { 7, 8, 9 };
      for (int i = 0; i < 3; i++)
        if (auto geom = geometry_for(*drained, ids[i]))
          xs[i] = geom->x;
      return xs;
    };
    // Leftmost window swapping left must not wrap to the tail.
    if (!expect(
          engine,
          "globalThis.__ctl.swap('left');"
          " globalThis.__ura_eval_result = 'ok';",
          "ok"
        ))
      return false;
    (void)take_actions(engine, 300);
    if (!set_layout(engine, "columns"))
      return false;
    auto unchanged = columns_x(engine);
    if (!(unchanged[0] >= 0 && unchanged[0] < unchanged[1]
          && unchanged[1] < unchanged[2]))
      return false;
    // Monocle swaps through its focus hook: 7 <-> 8.
    if (!set_layout(engine, "monocle"))
      return false;
    (void)take_actions(engine, 300);
    if (!expect(
          engine,
          "globalThis.__ctl.swap('right');"
          " globalThis.__ura_eval_result = 'ok';",
          "ok"
        ))
      return false;
    (void)take_actions(engine, 300);
    if (!set_layout(engine, "columns"))
      return false;
    auto swapped = columns_x(engine);
    if (!(swapped[1] >= 0 && swapped[1] < swapped[0]
          && swapped[0] < swapped[2]))
      return false;
  }
  return true;
}

bool test_layout_window_order() {
  auto plugin = std::string(URA_PLUGIN_DIR) + "/ura-layouts/src/index.js";
  auto load = [&](
                TestEngine& engine,
                std::shared_ptr<const WorldState> snapshot
              ) {
    engine.set_state(snapshot);
    if (
      !expect(
        engine,
        "import layouts from \"" + plugin
          + "\";\n"
            "import { createExtensionApi } from 'ura';\n"
            "globalThis.__ctl ="
            " createExtensionApi('worder').use(layouts, { default: 'columns' });\n"
            "globalThis.__ura_eval_result = 'ok';",
        "ok"
      )
    )
      return false;
    (void)take_actions(engine, 500);
    return true;
  };
  auto columns_x = [&](TestEngine& engine) {
    auto drained = take_actions(engine, 500);
    std::array<double, 3> xs { -1, -1, -1 };
    if (!drained)
      return xs;
    const uint64_t ids[3] = { 7, 8, 9 };
    for (int i = 0; i < 3; i++)
      if (auto geom = geometry_for(*drained, ids[i]))
        xs[i] = geom->x;
    return xs;
  };
  auto settle = [&](TestEngine& engine) {
    return engine.wait_until_idle(1000ms);
  };

  // 1) Floating round-trip preserves the slot (not appended at tail).
  {
    TestEngine engine;
    if (!load(engine, layout_snapshot({ 7, 8, 9 })))
      return false;
    engine.emit_event(
      "window.floating",
      glz::generic { { "id", 7 }, { "floating", true } }
    );
    if (!settle(engine))
      return false;
    auto floated = columns_x(engine);
    if (floated[0] >= 0 || floated[1] < 0 || floated[2] < 0)
      return false;
    engine.emit_event(
      "window.floating",
      glz::generic { { "id", 7 }, { "floating", false } }
    );
    if (!settle(engine))
      return false;
    auto back = columns_x(engine);
    if (!(back[0] >= 0 && back[0] < back[1] && back[1] < back[2]))
      return false;
  }

  // 2) Tag views project from one global order across switches.
  {
    TestEngine engine;
    auto snap = layout_snapshot({ 7, 8, 9 });
    snap->windows[2].tags = { ":2" };
    if (!load(engine, snap))
      return false;
    // Swap A(7) and B(8): global order becomes [B, A, C].
    if (!expect(
          engine,
          "globalThis.__ctl.swap('next');"
          " globalThis.__ura_eval_result = 'ok';",
          "ok"
        ))
      return false;
    auto swapped = columns_x(engine);
    if (!(swapped[1] >= 0 && swapped[1] < swapped[0] && swapped[2] < 0))
      return false;
    // Multi-tag view: B still precedes A, C joins at the tail.
    auto multi = layout_snapshot({ 7, 8, 9 });
    multi->windows[2].tags = { ":2" };
    multi->outputs[0].tags = { ":1", ":2" };
    engine.set_state(multi);
    engine.emit_event("output.tags", glz::generic { { "id", 1 } });
    if (!settle(engine))
      return false;
    auto viewed = columns_x(engine);
    if (!(viewed[1] >= 0 && viewed[1] < viewed[0] && viewed[0] < viewed[2]))
      return false;
    // B leaves to :2-only view, then returns to :1: slot preserved.
    auto away = layout_snapshot({ 7, 8, 9 });
    away->windows[1].tags = { ":2" };
    away->windows[2].tags = { ":2" };
    engine.set_state(away);
    engine.emit_event("output.tags", glz::generic { { "id", 1 } });
    if (!settle(engine))
      return false;
    auto hidden = columns_x(engine);
    if (!(hidden[0] >= 0 && hidden[1] < 0))
      return false;
    auto back_snap = layout_snapshot({ 7, 8, 9 });
    back_snap->windows[2].tags = { ":2" };
    engine.set_state(back_snap);
    engine.emit_event("output.tags", glz::generic { { "id", 1 } });
    if (!settle(engine))
      return false;
    auto restored = columns_x(engine);
    if (!(restored[1] >= 0 && restored[1] < restored[0]))
      return false;
  }

  // 3) Promote moves before the first visible window, promote again
  // toggles slots 0 and 1.
  {
    TestEngine engine;
    auto snap = layout_snapshot({ 7, 8, 9 });
    snap->focused_window_id = 8;
    if (!load(engine, snap))
      return false;
    if (!expect(
          engine,
          "globalThis.__ctl.dispatch('promote');"
          " globalThis.__ura_eval_result = 'ok';",
          "ok"
        ))
      return false;
    auto promoted = columns_x(engine);
    if (!(promoted[1] >= 0 && promoted[1] < promoted[0]
          && promoted[0] < promoted[2]))
      return false;
    if (!expect(
          engine,
          "globalThis.__ctl.dispatch('promote');"
          " globalThis.__ura_eval_result = 'ok';",
          "ok"
        ))
      return false;
    auto toggled = columns_x(engine);
    if (!(toggled[0] >= 0 && toggled[0] < toggled[1]
          && toggled[1] < toggled[2]))
      return false;
  }
  return true;
}

bool test_layout_controller() {
  auto plugin = std::string(URA_PLUGIN_DIR) + "/ura-layouts/src/index.js";
  TestEngine engine;
  engine.set_state(layout_snapshot({ 7, 8, 9, 10 }));
  if (!expect(
        engine,
        "import layouts from \"" + plugin
          + "\";\n"
            "import { createExtensionApi } from 'ura';\n"
            "globalThis.__ctl ="
            " createExtensionApi('ctl').use(layouts, { default: 'columns' });\n"
            "globalThis.__ura_eval_result = 'ok';",
        "ok"
      ))
    return false;
  (void)take_actions(engine, 500);
  auto ctl = [&](const char* code, std::string_view expected) {
    return expect(engine, code, expected);
  };
  // set/current/next through the typed controller.
  if (!ctl(
        "globalThis.__ctl.set('columns');\n"
        "globalThis.__ura_eval_result ="
        " JSON.stringify(globalThis.__ctl.current());",
        "{\"layout\":\"columns\",\"scope\":\"tag:1::1\"}"
      ))
    return false;
  (void)take_actions(engine, 500);
  if (!ctl(
        "globalThis.__ura_eval_result = globalThis.__ctl.list().join(',');",
        "columns,rows,master_stack,halves,grid,spiral,monocle,scrolling"
      ))
    return false;
  if (
    run_command(engine, "layout.list")
    != "[\"columns\",\"rows\",\"master_stack\",\"halves\",\"grid\",\"spiral\",\"monocle\",\"scrolling\"]"
  )
    return false;
  if (!ctl(
        "globalThis.__ctl.next();\n"
        "globalThis.__ura_eval_result = globalThis.__ctl.current().layout;",
        "master_stack"
      ))
    return false;
  (void)take_actions(engine, 500);
  if (!ctl(
        "globalThis.__ctl.set('columns');"
        " globalThis.__ura_eval_result = 'ok';",
        "ok"
      ))
    return false;
  (void)take_actions(engine, 500);

  // promote() at index 0 swaps with index 1 (dwm zoom toggle).
  if (
    !expect(
      engine,
      "globalThis.__ctl.dispatch('promote'); globalThis.__ura_eval_result = \'ok\';",
      "ok"
    )
  )
    return false;
  auto promoted = take_actions(engine, 500);
  if (!promoted)
    return false;
  auto p8 = geometry_for(*promoted, 8);
  auto p7 = geometry_for(*promoted, 7);
  if (!p8 || !p7 || p8->x != 10 || p7->x <= p8->x)
    return false;

  // swap('next') moves focused 7 behind 9; swap('prev') moves it back.
  if (!expect(
        engine,
        "globalThis.__ctl.swap('next'); globalThis.__ura_eval_result = \'ok\';",
        "ok"
      ))
    return false;
  auto swapped = take_actions(engine, 500);
  if (!swapped)
    return false;
  auto s9 = geometry_for(*swapped, 9);
  auto s7 = geometry_for(*swapped, 7);
  if (!s9 || !s7 || s9->x >= s7->x)
    return false;
  if (!expect(
        engine,
        "globalThis.__ctl.swap('prev'); globalThis.__ura_eval_result = \'ok\';",
        "ok"
      ))
    return false;
  auto swapped_back = take_actions(engine, 500);
  if (!swapped_back)
    return false;
  auto b7 = geometry_for(*swapped_back, 7);
  auto b9 = geometry_for(*swapped_back, 9);
  if (!b7 || !b9 || b7->x >= b9->x)
    return false;

  // monocle directional focus steps through the order list.
  if (
    !ctl(
      "globalThis.__ctl.set('monocle'); globalThis.__ura_eval_result = \'ok\';",
      "ok"
    )
  )
    return false;
  (void)take_actions(engine, 500);
  auto focused_id = [&](const std::vector<RecordedAction>& commands) {
    uint64_t found = 0;
    for (const auto& command : commands) {
      if (auto* focus = std::get_if<WindowFocus>(&command))
        found = focus->id;
    }
    return found;
  };
  if (
    !expect(
      engine,
      "globalThis.__ctl.focus('right'); globalThis.__ura_eval_result = \'ok\';",
      "ok"
    )
  )
    return false;
  auto right = take_actions(engine, 500);
  if (!right || focused_id(*right) != 9) // order [8,7,9,10], focused 7
    return false;
  if (
    !expect(
      engine,
      "globalThis.__ctl.focus('left'); globalThis.__ura_eval_result = \'ok\';",
      "ok"
    )
  )
    return false;
  auto left = take_actions(engine, 500);
  if (!left || focused_id(*left) != 8)
    return false;

  // scrolling: pan follows focus, clamps at the right edge after close.
  if (
    !ctl(
      "globalThis.__ctl.set('scrolling'); globalThis.__ura_eval_result = \'ok\';",
      "ok"
    )
  )
    return false;
  (void)take_actions(engine, 500);
  {
    auto snap = layout_snapshot({ 7, 8, 9, 10 });
    snap->focused_window_id = 10;
    engine.set_state(snap);
  }
  engine.emit_event("window.focus", glz::generic { { "id", 10 } });
  if (!engine.wait_until_idle(1000ms))
    return false;
  auto panned = take_actions(engine, 500);
  if (!panned)
    return false;
  auto w10 = geometry_for(*panned, 10);
  if (!w10 || w10->x != 500 || w10->width != 490)
    return false;
  {
    auto snap = layout_snapshot({ 7, 8, 9 });
    snap->focused_window_id = 9;
    engine.set_state(snap);
  }
  engine.emit_event("window.close", glz::generic { { "id", 10 } });
  if (!engine.wait_until_idle(1000ms))
    return false;
  auto clamped = take_actions(engine, 500);
  if (!clamped)
    return false;
  auto w9 = geometry_for(*clamped, 9);
  if (!w9 || w9->x + w9->width < 980) // pan clamped: right edge at area end
    return false;

  // cycleColumnWidth steps 0.5 -> 2/3 preset.
  if (
    !expect(
      engine,
      "globalThis.__ctl.dispatch('cycle_column_width'); globalThis.__ura_eval_result = \'ok\';",
      "ok"
    )
  )
    return false;
  auto cycled = take_actions(engine, 500);
  if (!cycled)
    return false;
  auto c9 = geometry_for(*cycled, 9);
  if (!c9 || c9->width != 653)
    return false;

  // centerColumn centers the focused window in the area. The scope
  // order here is [8, 7, 9] after the swaps above, so focus 7 (middle).
  {
    auto snap = layout_snapshot({ 7, 8, 9 });
    snap->focused_window_id = 7;
    engine.set_state(snap);
  }
  engine.emit_event("window.focus", glz::generic { { "id", 7 } });
  if (!engine.wait_until_idle(1000ms))
    return false;
  (void)take_actions(engine, 500);
  if (
    !expect(
      engine,
      "globalThis.__ctl.dispatch('center_column'); globalThis.__ura_eval_result = \'ok\';",
      "ok"
    )
  )
    return false;
  auto centered = take_actions(engine, 500);
  if (!centered)
    return false;
  auto c7 = geometry_for(*centered, 7);
  return c7 && c7->x + c7->width / 2 == 500;
}

bool test_animation_controller() {
  auto plugin = std::string(URA_PLUGIN_DIR) + "/ura-animations/src/index.js";
  TestEngine engine;
  engine.set_state(layout_snapshot({ 7 }));
  if (
    !expect(
      engine,
      "import animations from \"" + plugin
        + "\";\n"
          "import { createExtensionApi } from 'ura';\n"
          "globalThis.__anim = createExtensionApi('anim-ctl').use(animations, {});\n"
          "globalThis.__ura_eval_result = String(globalThis.__anim.isEnabled());",
      "true"
    )
  )
    return false;
  if (!expect(
        engine,
        "globalThis.__anim.setEnabled(false);\n"
        "globalThis.__ura_eval_result = String(globalThis.__anim.isEnabled());",
        "false"
      ))
    return false;
  engine.set_state(layout_snapshot({ 7, 11 }));
  if (!expect(
        engine,
        R"JS(import ura from 'ura';
ura.window.get(11).setGeometry(10, 10, 100, 100);
globalThis.__ura_eval_result = "ok";
)JS",
        "ok"
      ))
    return false;
  auto plain = take_actions(engine, 500);
  if (!plain)
    return false;
  auto g11 = geometry_for(*plain, 11);
  if (!g11 || g11->from)
    return false;
  if (!expect(
        engine,
        "globalThis.__anim.setEnabled(true);\n"
        "globalThis.__anim.setSlowdown(2);\n"
        "globalThis.__ura_eval_result = 'ok';",
        "ok"
      ))
    return false;
  engine.set_state(layout_snapshot({ 7, 12 }));
  if (!expect(
        engine,
        R"JS(import ura from 'ura';
ura.window.get(12).setGeometry(10, 10, 100, 100);
globalThis.__ura_eval_result = "ok";
)JS",
        "ok"
      ))
    return false;
  auto slowed = take_actions(engine, 500);
  if (!slowed)
    return false;
  auto g12 = geometry_for(*slowed, 12);
  return g12 && g12->from && g12->from->width == 88 && g12->duration == 400.0;
}

bool test_layout_remount() {
  // Strategy state is per layouts() instance: disposing and remounting in
  // the same realm must not leak skewed column fractions.
  auto plugin = std::string(URA_PLUGIN_DIR) + "/ura-layouts/src/index.js";
  TestEngine engine;
  engine.set_state(layout_snapshot({ 7, 8 }));
  auto mount =
    "import layouts from \"" + plugin + "\";\n"
    "import { createExtensionApi } from 'ura';\n"
    "globalThis.__remountHandle ="
    " createExtensionApi('layouts-remount').use(layouts, { default: 'columns' });\n"
    "globalThis.__ura_eval_result = 'ok';";
  if (!expect(engine, mount, "ok"))
    return false;
  (void)take_actions(engine, 500);
  (void)run_command(engine, "layout.expand");
  auto expanded = take_actions(engine, 500);
  if (!expanded)
    return false;
  auto skewed = geometry_for(*expanded, 7);
  if (!skewed || skewed->width <= 490)
    return false;
  if (!expect(
        engine,
        "globalThis.__remountHandle.dispose();\n"
        "globalThis.__ura_eval_result = 'ok';",
        "ok"
      ))
    return false;
  if (!expect(engine, mount, "ok"))
    return false;
  auto remounted = take_actions(engine, 500);
  if (!remounted)
    return false;
  auto fresh = geometry_for(*remounted, 7);
  if (!fresh || fresh->width != 485)
    return false;
  return true;
}

bool test_layout_strategies() {
  auto plugin = std::string(URA_PLUGIN_DIR) + "/ura-layouts/src/index.js";

  auto load_with = [&](TestEngine& engine, std::vector<uint64_t> ids) {
    engine.set_state(layout_snapshot(ids));
    return engine.load_extension_file(plugin).has_value();
  };
  // rows: full-width rows splitting height evenly.
  {
    TestEngine engine;
    if (!load_with(engine, { 7, 8, 9, 10 }))
      return false;
    (void)take_actions(engine, 500);
    (void)
      run_command(engine, "layout.set", glz::generic { { "name", "rows" } });
    auto rects = take_actions(engine, 500);
    if (!rects)
      return false;
    auto r7 = geometry_for(*rects, 7);
    auto r8 = geometry_for(*rects, 8);
    auto r9 = geometry_for(*rects, 9);
    auto r10 = geometry_for(*rects, 10);
    if (!r7 || !r8 || !r9 || !r10)
      return false;
    if (
      r7->x != 10 || r7->width != 980 || r7->height < 137 || r8->y <= r7->y
      || r10->y + r10->height > 591
    )
      return false;
  }

  // halves: first window left half, rest stacked on the right.
  {
    TestEngine engine;
    if (!load_with(engine, { 7, 8, 9, 10 }))
      return false;
    (void)take_actions(engine, 500);
    (void)
      run_command(engine, "layout.set", glz::generic { { "name", "halves" } });
    auto rects = take_actions(engine, 500);
    if (!rects)
      return false;
    auto r7 = geometry_for(*rects, 7);
    auto r8 = geometry_for(*rects, 8);
    if (!r7 || !r8)
      return false;
    if (r7->x != 10 || r7->width != 485 || r7->height != 580)
      return false;
    if (r8->x != 505 || r8->width != 485)
      return false;
  }

  // grid: 2x2 cells.
  {
    TestEngine engine;
    if (!load_with(engine, { 7, 8, 9, 10 }))
      return false;
    (void)take_actions(engine, 500);
    (void)
      run_command(engine, "layout.set", glz::generic { { "name", "grid" } });
    auto rects = take_actions(engine, 500);
    if (!rects)
      return false;
    auto r7 = geometry_for(*rects, 7);
    auto r8 = geometry_for(*rects, 8);
    auto r9 = geometry_for(*rects, 9);
    auto r10 = geometry_for(*rects, 10);
    if (!r7 || !r8 || !r9 || !r10)
      return false;
    if (
      r7->x != 10 || r7->y != 10 || r7->width != 485 || r7->height != 285
      || r8->x != 505 || r8->y != 10 || r9->x != 10 || r9->y != 305
      || r10->x != 505 || r10->y != 305
    )
      return false;
  }

  // spiral: alternating half splits.
  {
    TestEngine engine;
    if (!load_with(engine, { 7, 8, 9, 10 }))
      return false;
    (void)take_actions(engine, 500);
    (void)
      run_command(engine, "layout.set", glz::generic { { "name", "spiral" } });
    auto rects = take_actions(engine, 500);
    if (!rects)
      return false;
    auto r7 = geometry_for(*rects, 7);
    auto r8 = geometry_for(*rects, 8);
    auto r9 = geometry_for(*rects, 9);
    auto r10 = geometry_for(*rects, 10);
    if (!r7 || !r8 || !r9 || !r10)
      return false;
    if (
      r7->x != 10 || r7->width != 485 || r7->height != 580 || r8->x != 505
      || r8->y != 10 || r8->width != 485 || r8->height != 285 || r9->x != 505
      || r9->y != 305 || r9->width != 238 || r9->height != 285 || r10->x != 753
      || r10->y != 305 || r10->width != 238
    )
      return false;
  }

  // scrolling: offscreen strip pans to keep the focused window visible.
  {
    TestEngine engine;
    if (!load_with(engine, { 7, 8, 9, 10 }))
      return false;
    (void)take_actions(engine, 500);
    (void)run_command(
      engine,
      "layout.set",
      glz::generic { { "name", "scrolling" } }
    );
    auto rects = take_actions(engine, 500);
    if (!rects)
      return false;
    auto r7 = geometry_for(*rects, 7);
    auto r9 = geometry_for(*rects, 9);
    if (!r7 || !r9 || r7->x != 10 || r7->width != 490 || r9->x != 1010)
      return false;
    {
      auto focused9 = layout_snapshot({ 7, 8, 9, 10 });
      focused9->focused_window_id = 9;
      engine.set_state(focused9);
    }
    engine.emit_event("window.focus", glz::generic { { "id", 9 } });
    if (!engine.wait_until_idle(1000ms))
      return false;
    auto panned = take_actions(engine, 500);
    if (!panned)
      return false;
    auto p9 = geometry_for(*panned, 9);
    if (!p9 || p9->x != 500 || p9->width != 490)
      return false;
    {
      auto focused7 = layout_snapshot({ 7, 8, 9, 10 });
      focused7->focused_window_id = 7;
      engine.set_state(focused7);
    }
    engine.emit_event("window.focus", glz::generic { { "id", 7 } });
    if (!engine.wait_until_idle(1000ms))
      return false;
    auto back = take_actions(engine, 500);
    if (!back)
      return false;
    auto b7 = geometry_for(*back, 7);
    if (!b7 || b7->x != 10)
      return false;
  }

  // Custom strategy from options.custom.
  {
    TestEngine engine;
    engine.set_state(layout_snapshot({ 7, 8 }));
    auto code =
      "import layouts from \"" + plugin + "\";\n"
      "import { createExtensionApi } from 'ura';\n"
      "const api = createExtensionApi('custom-layout');\n"
      "api.use(layouts, { default: 'diagonal', custom: { diagonal: {"
      " name: 'diagonal',"
      " arrange(ctx) {"
      "  const first = ctx.windows[0];"
      "  return first ? new Map([[first.id, { x: 99, y: 88, width: 77, height: 66 }]]) : new Map();"
      " } } } });\n"
      "globalThis.__ura_eval_result = 'ok';";
    if (!expect(engine, code, "ok"))
      return false;
    auto rects = take_actions(engine, 500);
    if (!rects)
      return false;
    auto r7 = geometry_for(*rects, 7);
    if (!r7 || r7->x != 99 || r7->width != 77)
      return false;
    if (geometry_for(*rects, 8))
      return false;
  }

  // floating/fullscreen events retile the remaining windows.
  for (int mode = 0; mode < 2; mode++) {
    TestEngine engine;
    if (!load_with(engine, { 7, 8 }))
      return false;
    (void)take_actions(engine, 500);
    auto snapshot = layout_snapshot({ 7, 8 });
    if (mode == 1)
      snapshot->windows[0].fullscreen = true;
    engine.set_state(snapshot);
    engine.emit_event(
      mode == 0 ? "window.floating" : "window.fullscreen",
      mode == 0 ? glz::generic { { "id", 7 }, { "floating", true } }
                : glz::generic { { "id", 7 }, { "fullscreen", true } }
    );
    if (!engine.wait_until_idle(1000ms))
      return false;
    auto rects = take_actions(engine, 500);
    if (!rects)
      return false;
    auto r8 = geometry_for(*rects, 8);
    if (!r8 || r8->width != 980 || geometry_for(*rects, 7))
      return false;
  }

  // Geometry dedup: reapplying the same layout emits no new geometry.
  {
    TestEngine engine;
    if (!load_with(engine, { 7, 8 }))
      return false;
    (void)take_actions(engine, 500);
    (void)
      run_command(engine, "layout.set", glz::generic { { "name", "monocle" } });
    (void)take_actions(engine, 500);
    // Simulate the client committing the monocle geometry so the snapshot
    // rects match what arrange returns on the second set.
    auto settled = layout_snapshot({ 7, 8 });
    for (auto& window : settled->windows) {
      window.x = 10;
      window.y = 10;
      window.width = 980;
      window.height = 580;
    }
    engine.set_state(settled);
    (void)
      run_command(engine, "layout.set", glz::generic { { "name", "monocle" } });
    auto again = take_actions(engine, 400);
    if (again && !again->empty())
      return false;
  }

  // Close cleanup: fractions prune closed ids and survivors refill.
  {
    TestEngine engine;
    if (!load_with(engine, { 7, 8, 9 }))
      return false;
    (void)take_actions(engine, 500);
    engine.set_state(layout_snapshot({ 7, 9 }));
    engine.emit_event("window.close", glz::generic { { "id", 8 } });
    if (!engine.wait_until_idle(1000ms))
      return false;
    auto after_close = take_actions(engine, 500);
    if (!after_close || geometry_for(*after_close, 8))
      return false;
    auto r7 = geometry_for(*after_close, 7);
    if (!r7 || r7->width != 485)
      return false;
    engine.set_state(layout_snapshot({ 7, 9, 11 }));
    engine.emit_event("window.map", glz::generic { { "id", 11 } });
    if (!engine.wait_until_idle(1000ms))
      return false;
    auto after_open = take_actions(engine, 500);
    if (!after_open)
      return false;
    auto r11 = geometry_for(*after_open, 11);
    if (!r11 || r11->width != 320)
      return false;
  }

  return true;
}

bool test_animation_styles() {
  auto plugin = std::string(URA_PLUGIN_DIR) + "/ura-animations/src/index.js";

  // Custom style object passed directly as window_open.style.
  {
    TestEngine engine;
    engine.set_state(layout_snapshot({ 7 }));
    auto code =
      "import animations from \"" + plugin + "\";\n"
      "import { createExtensionApi } from 'ura';\n"
      "const api = createExtensionApi('anim-custom-object');\n"
      "api.use(animations, { window_open: { style: {"
      " open(to) { return { duration: 999, from: { x: to.x, y: to.y, width: 50, height: 50 } }; },"
      " close() { return undefined; }"
      " } } });\n"
      "globalThis.__ura_eval_result = 'ok';";
    if (!expect(engine, code, "ok"))
      return false;
    engine.set_state(layout_snapshot({ 7, 11 }));
    if (!expect(
          engine,
          R"JS(import ura from 'ura';
ura.window.get(11).setGeometry(10, 10, 100, 100);
globalThis.__ura_eval_result = "ok";
)JS",
          "ok"
        ))
      return false;
    auto opened = take_actions(engine, 500);
    if (!opened)
      return false;
    auto geom = geometry_for(*opened, 11);
    if (
      !geom || !geom->from || geom->from->width != 50 || geom->duration != 999.0
    )
      return false;
  }

  // Built-in 'none' style settles instantly at the target.
  {
    TestEngine engine;
    engine.set_state(layout_snapshot({ 7 }));
    auto code =
      "import animations from \"" + plugin + "\";\n"
      "import { createExtensionApi } from 'ura';\n"
      "const api = createExtensionApi('anim-none');\n"
      "api.use(animations, { window_open: { style: 'none' } });\n"
      "globalThis.__ura_eval_result = 'ok';";
    if (!expect(engine, code, "ok"))
      return false;
    engine.set_state(layout_snapshot({ 7, 11 }));
    if (!expect(
          engine,
          R"JS(import ura from 'ura';
ura.window.get(11).setGeometry(10, 10, 100, 100);
globalThis.__ura_eval_result = "ok";
)JS",
          "ok"
        ))
      return false;
    auto opened = take_actions(engine, 500);
    if (!opened)
      return false;
    auto geom = geometry_for(*opened, 11);
    if (
      !geom || !geom->from || geom->from->width != 100 || geom->duration != 0.0
    )
      return false;
  }

  // Custom style via options.styles registry name.
  {
    TestEngine engine;
    engine.set_state(layout_snapshot({ 7 }));
    auto code =
      "import animations from \"" + plugin + "\";\n"
      "import { createExtensionApi } from 'ura';\n"
      "const api = createExtensionApi('anim-custom-registry');\n"
      "api.use(animations, {"
      " window_open: { style: 'zip' },"
      " styles: { zip: {"
      "  open(to) { return { duration: 555, from: { x: to.x, y: to.y, width: 10, height: 10 } }; },"
      "  close() { return undefined; }"
      " } } });\n"
      "globalThis.__ura_eval_result = 'ok';";
    if (!expect(engine, code, "ok"))
      return false;
    engine.set_state(layout_snapshot({ 7, 11 }));
    if (!expect(
          engine,
          R"JS(import ura from 'ura';
ura.window.get(11).setGeometry(10, 10, 100, 100);
globalThis.__ura_eval_result = "ok";
)JS",
          "ok"
        ))
      return false;
    auto opened = take_actions(engine, 500);
    if (!opened)
      return false;
    auto geom = geometry_for(*opened, 11);
    if (
      !geom || !geom->from || geom->from->width != 10 || geom->duration != 555.0
    )
      return false;
  }

  // Registration order: animations before or after layouts must not
  // retroactively animate already-mapped windows, and must animate new ones.
  auto layouts_path = std::string(URA_PLUGIN_DIR) + "/ura-layouts/src/index.js";
  for (int order = 0; order < 2; order++) {
    TestEngine engine;
    engine.set_state(layout_snapshot({ 7, 8 }));
    auto code =
      "import animations from \"" + plugin + "\";\n"
      "import layouts from \"" + layouts_path + "\";\n"
      "import { createExtensionApi } from 'ura';\n"
      "const api = createExtensionApi('anim-order');\n"
      + std::string(order == 0 ? "api.use(animations); api.use(layouts);"
                               : "api.use(layouts); api.use(animations);")
      + "\n"
      "globalThis.__ura_eval_result = 'ok';";
    if (!expect(engine, code, "ok"))
      return false;
    (void)take_actions(engine, 300);
    // Already-mapped window: first geometry after registration gets the
    // plain move transition, not a popin.
    if (!expect(
          engine,
          R"JS(import ura from 'ura';
ura.window.get(7).setGeometry(20, 20, 100, 100);
globalThis.__ura_eval_result = "ok";
)JS",
          "ok"
        ))
      return false;
    auto moved = take_actions(engine, 500);
    if (!moved)
      return false;
    auto move7 = geometry_for(*moved, 7);
    if (!move7 || move7->from)
      return false;
    // Newly mapped window still gets exactly one popin.
    engine.set_state(layout_snapshot({ 7, 8, 11 }));
    if (!expect(
          engine,
          R"JS(import ura from 'ura';
ura.window.get(11).setGeometry(10, 10, 100, 100);
globalThis.__ura_eval_result = "ok";
)JS",
          "ok"
        ))
      return false;
    auto opened = take_actions(engine, 500);
    if (!opened)
      return false;
    auto geom11 = geometry_for(*opened, 11);
    if (!geom11 || !geom11->from || geom11->from->width != 88)
      return false;
  }

  return true;
}

bool test_official_layouts() {
  TestEngine engine;
  engine.set_state(layout_snapshot({ 7, 8 }));
  auto plugin = std::string(URA_PLUGIN_DIR) + "/ura-layouts/src/index.js";
  if (auto status = engine.load_extension_file(plugin); !status)
    return false;

  auto first = take_actions(engine, 500);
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
  auto expanded = take_actions(engine, 500);
  if (!expanded)
    return false;
  auto expanded7 = geometry_for(*expanded, 7);
  if (!expanded7 || expanded7->width != 534)
    return false;

  engine.set_state(layout_snapshot({ 7, 8, 9, 10 }));
  engine.emit_event("window.map", glz::generic { { "id", 9 } });
  engine.emit_event("window.map", glz::generic { { "id", 10 } });
  if (!engine.wait_until_idle(1000ms))
    return false;
  auto four = take_actions(engine, 500);
  if (!four)
    return false;
  auto four7 = geometry_for(*four, 7);
  if (!four7 || four7->width <= 0)
    return false;
  const auto four_before = four7->width;

  (void)run_command(engine, "layout.expand", glz::generic { { "step", 0.05 } });
  auto four_expanded = take_actions(engine, 500);
  if (!four_expanded)
    return false;
  auto four_expanded7 = geometry_for(*four_expanded, 7);
  if (!four_expanded7 || std::abs(four_expanded7->width - four_before - 48) > 1)
    return false;

  (void)run_command(
    engine,
    "layout.set",
    glz::generic { { "name", "master_stack" } }
  );
  auto master = take_actions(engine, 500);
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
  auto master_expanded = take_actions(engine, 500);
  if (!master_expanded)
    return false;
  auto master_expanded7 = geometry_for(*master_expanded, 7);
  if (!master_expanded7 || master_expanded7->width != 582)
    return false;

  (void)
    run_command(engine, "layout.set", glz::generic { { "name", "monocle" } });
  auto monocle = take_actions(engine, 500);
  if (!monocle)
    return false;
  auto monocle7 = geometry_for(*monocle, 7);
  if (
    !monocle7 || monocle7->x != 10 || monocle7->y != 10
    || monocle7->width != 980 || monocle7->height != 580
  )
    return false;

  {
    auto seq = evaluate(
      engine,
      R"JS(import ura from 'ura';
ura.runCommand("layout.next");
const next = ura.runCommand("layout.current").layout;
ura.runCommand("layout.prev");
const previous = ura.runCommand("layout.current").layout;
ura.runCommand("layout.set", { name: "columns" });
ura.runCommand("layout.toggle", { name: "monocle" });
const toggled = ura.runCommand("layout.current").layout;
ura.runCommand("layout.toggle", { name: "monocle" });
const restored = ura.runCommand("layout.current").layout;
globalThis.__ura_eval_result = [next, previous, toggled, restored].join("|");
)JS"
    );
    if (seq != "columns|monocle|monocle|columns")
      return false;
  }

  auto toggled = take_actions(engine, 500);
  if (!toggled)
    return false;

  // "floating" is not a layout anymore: switching to it is a no-op, and
  // a newly mapped window is tiled like any other (never centered at
  // its client-requested size by a layout).
  auto floating_snapshot = layout_snapshot({ 7, 8, 9, 10, 11 });
  floating_snapshot->windows.back().width = 200;
  floating_snapshot->windows.back().height = 100;
  engine.set_state(floating_snapshot);
  (void)
    run_command(engine, "layout.set", glz::generic { { "name", "floating" } });
  take_actions(engine, 200);
  auto still_columns = evaluate(
    engine,
    R"JS(import ura from 'ura';
globalThis.__ura_eval_result = ura.runCommand("layout.current").layout;
)JS"
  );
  if (still_columns != "columns")
    return false;
  engine.emit_event("window.map", glz::generic { { "id", 11 } });
  if (!engine.wait_until_idle(1000ms))
    return false;
  auto centered = take_actions(engine, 500);
  if (!centered)
    return false;
  auto centered11 = geometry_for(*centered, 11);
  if (!centered11 || centered11->width == 200 || centered11->x == 400)
    return false;

  auto focus_snapshot = layout_snapshot({ 7, 8 });
  focus_snapshot->windows[0].x = 10;
  focus_snapshot->windows[0].width = 485;
  focus_snapshot->windows[1].x = 505;
  focus_snapshot->windows[1].width = 485;
  engine.set_state(focus_snapshot);
  (void)
    run_command(engine, "layout.set", glz::generic { { "name", "columns" } });
  take_actions(engine, 200);
  (void)run_command(engine, "layout.focus_right");
  auto focused = take_actions(engine, 500);
  if (!focused)
    return false;
  for (const auto& command : *focused) {
    if (auto* focus = std::get_if<WindowFocus>(&command))
      return focus->id == 8;
  }
  return false;
}

bool test_animation_tag_switch() {
  auto plugin = std::string(URA_PLUGIN_DIR) + "/ura-animations/src/index.js";
  TestEngine engine;
  engine.set_state(layout_snapshot({ 7, 11 }));
  if (auto status = engine.load_extension_file(plugin); !status)
    return false;
  (void)take_actions(engine, 500);

  auto no_geometry_for = [&engine](uint64_t id) {
    auto drained = take_actions(engine, 500);
    return !drained
      || (!geometry_for(*drained, id) && !close_animation_for(*drained, id));
  };

  // Tag-switch hide/show must not replay the close or popin open
  // animations.
  engine.emit_event(
    "window.pre_unmap",
    glz::generic { { "id", 11 }, { "tag_switch", true } }
  );
  if (!engine.wait_until_idle(1000ms) || !no_geometry_for(11))
    return false;
  engine.emit_event(
    "window.unmap",
    glz::generic { { "id", 11 }, { "tag_switch", true } }
  );
  if (!engine.wait_until_idle(1000ms) || !no_geometry_for(11))
    return false;
  engine.emit_event(
    "window.map",
    glz::generic { { "id", 11 }, { "initial", false } }
  );
  if (!engine.wait_until_idle(1000ms) || !no_geometry_for(11))
    return false;

  // A genuinely new window still gets its popin.
  engine.set_state(layout_snapshot({ 7, 11, 12 }));
  engine.emit_event(
    "window.map",
    glz::generic { { "id", 12 }, { "initial", true } }
  );
  if (!engine.wait_until_idle(1000ms))
    return false;
  auto opened = take_actions(engine, 500);
  if (!opened || !geometry_for(*opened, 12))
    return false;

  // And a non-tag-switch unmap still plays the detached close animation
  // without sending setGeometry/resize to the closing window.
  engine.emit_event("window.pre_unmap", glz::generic { { "id", 11 } });
  if (!engine.wait_until_idle(1000ms))
    return false;
  auto closed = take_actions(engine, 500);
  return closed && !geometry_for(*closed, 11)
    && close_animation_for(*closed, 11);
}

bool test_official_animations() {
  auto plugin = std::string(URA_PLUGIN_DIR) + "/ura-animations/src/index.js";
  auto layouts = std::string(URA_PLUGIN_DIR) + "/ura-layouts/src/index.js";

  {
    TestEngine engine;
    auto code =
      "import ura from 'ura';\n"
      "const easings = ura.animation.easings;\n"
      "const spring = easings.spring();\n"
      "globalThis.__ura_eval_result = [spring(0), spring(1), "
      "easings.easeOutCubic.join(',')].join('|');";
    if (!expect(engine, code, "0|1|0.33,1,0.68,1"))
      return false;
  }

  {
    TestEngine engine;
    engine.set_state(layout_snapshot({ 7, 8 }));
    if (auto status = engine.load_extension_file(plugin); !status)
      return false;
    take_actions(engine, 100);

    engine.set_state(layout_snapshot({ 7, 8, 11 }));
    if (!expect(
          engine,
          R"JS(import ura from 'ura';
ura.window.get(11).setGeometry(10, 10, 100, 100);
globalThis.__ura_eval_result = "ok";
)JS",
          "ok"
        ))
      return false;
    auto opened = take_actions(engine, 500);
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
    auto moved = take_actions(engine, 500);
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
    auto closed = take_actions(engine, 500);
    if (!closed)
      return false;
    if (geometry_for(*closed, 11))
      return false;
    auto close11 = close_animation_for(*closed, 11);
    if (
      !close11 || !close11->opacity || *close11->opacity != 0.0
      || close11->x != 0 || close11->y != 0 || close11->width != 100
      || close11->duration != 200.0
    )
      return false;
  }

  {
    TestEngine engine;
    engine.set_state(layout_snapshot({ 7 }));
    auto code = "import ura from 'ura';\n"
        "import animations from \"" + plugin
      + "\";\n"
        "globalThis.__anim = ura.use(animations, { slowdown: 2, "
        "window_open: { style: \"fade\" } });\n"
        "globalThis.__ura_eval_result = \"ok\";";
    if (!expect(engine, code, "ok"))
      return false;

    engine.set_state(layout_snapshot({ 7, 8 }));
    if (!expect(
          engine,
          R"JS(import ura from 'ura';
ura.window.get(8).setGeometry(0, 0, 100, 100);
globalThis.__ura_eval_result = "ok";
)JS",
          "ok"
        ))
      return false;
    auto slow = take_actions(engine, 500);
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

    engine.set_state(layout_snapshot({ 7, 8, 9 }));
    if (!expect(
          engine,
          R"JS(import ura from 'ura';
ura.window.get(9).setGeometry(0, 0, 100, 100);
globalThis.__ura_eval_result = "ok";
)JS",
          "ok"
        ))
      return false;
    auto plain = take_actions(engine, 500);
    if (!plain)
      return false;
    auto plain9 = geometry_for(*plain, 9);
    if (!plain9 || plain9->duration != 0.0 || plain9->from)
      return false;
  }

  {
    TestEngine engine;
    engine.set_state(layout_snapshot({ 7 }));
    auto code = "import ura from 'ura';\n"
        "import animations from \"" + plugin
      + "\";\n"
        "ura.use(animations, { enabled: false });\n"
        "globalThis.__ura_eval_result = \"ok\";";
    if (!expect(engine, code, "ok"))
      return false;
    engine.set_state(layout_snapshot({ 7, 8 }));
    if (!expect(
          engine,
          R"JS(import ura from 'ura';
ura.window.get(8).setGeometry(0, 0, 100, 100);
globalThis.__ura_eval_result = "ok";
)JS",
          "ok"
        ))
      return false;
    auto disabled = take_actions(engine, 500);
    if (!disabled)
      return false;
    auto disabled8 = geometry_for(*disabled, 8);
    if (!disabled8 || disabled8->duration != 0.0 || disabled8->from)
      return false;
  }

  {
    TestEngine engine;
    engine.set_state(layout_snapshot({ 7, 8 }));
    if (auto status = engine.load_extension_file(layouts); !status)
      return false;
    take_actions(engine, 200);
    if (auto status = engine.load_extension_file(plugin); !status)
      return false;

    engine.set_state(layout_snapshot({ 7, 8, 12 }));
    engine.emit_event("window.map", glz::generic { { "id", 12 } });
    if (!engine.wait_until_idle(1000ms))
      return false;
    auto combined = take_actions(engine, 500);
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

bool test_layout_scope_isolation() {
  auto plugin = std::string(URA_PLUGIN_DIR) + "/ura-layouts/src/index.js";
  TestEngine engine;
  auto snapshot = [](const std::string& output_tag) {
    auto state = std::make_shared<WorldState>();
    state->outputs = { OutputInfo {
      .id = 1,
      .name = "OUT-1",
      .width = 1000,
      .height = 600,
      .usable_width = 1000,
      .usable_height = 600,
      .scale = 1.0,
      .focused = true,
      .tags = { output_tag },
    } };
    for (uint64_t id : { 7, 8 }) {
      state->windows.push_back(
        WindowInfo {
          .id = id,
          .app_id = "app",
          .title = "app",
          .output = 1,
          .width = 100,
          .height = 100,
          .mapped = true,
          .tags = { ":1", ":2" },
        }
      );
    }
    state->focused_window_id = 7;
    state->focused_output_id = 1;
    return state;
  };
  engine.set_state(snapshot(":1"));
  if (auto status = engine.load_extension_file(plugin); !status)
    return false;
  (void)take_actions(engine, 500);

  auto width_of = [&](uint64_t id) -> int {
    auto actions = take_actions(engine, 500);
    auto geom = actions ? geometry_for(*actions, id) : std::nullopt;
    return geom ? geom->width : -1;
  };
  (void)run_command(engine, "layout.expand");
  if (width_of(7) != 534)
    return false;

  engine.set_state(snapshot(":2"));
  engine.emit_event("output.tags", glz::generic { { "id", 1 } });
  if (!engine.wait_until_idle(1000ms))
    return false;
  if (width_of(7) != 485)
    return false;
  (void)run_command(engine, "layout.expand");
  if (width_of(7) != 534)
    return false;
  (void)run_command(engine, "layout.expand");
  if (width_of(7) != 582)
    return false;

  engine.set_state(snapshot(":1"));
  engine.emit_event("output.tags", glz::generic { { "id", 1 } });
  if (!engine.wait_until_idle(1000ms))
    return false;
  return width_of(7) == 534;
}

bool test_window_map_layout_animation_target() {
  TestEngine engine;
  engine.host.track_layout_target = true;
  engine.set_state(layout_snapshot({ 7 }));

  if (!expect(
        engine,
        R"JS(import ura from 'ura';
ura.layout.configure({
  default: 'slot',
  custom: {
    slot: {
      name: 'slot',
      arrange(ctx) {
        return ctx.windows.map((window, index) => [
          window.id,
          {
            rect: {
              x: 10 + index * 500,
              y: 10,
              width: 480,
              height: 580,
            },
            // Explicit geometry options keep layout.js from invoking the
            // transition resolver; animation.js owns the open transition.
            animation: { duration: 0 },
          },
        ]);
      },
    },
  },
});
ura.animation.configure({
  duration: 150,
  window_open: {
    style: {
      open(to) {
        return {
          duration: 150,
          from: {
            x: to.x + 20,
            y: to.y + 20,
            width: to.width - 40,
            height: to.height - 40,
          },
          from_opacity: 0,
          opacity: 1,
        };
      },
    },
  },
});
globalThis.__ura_eval_result = 'ok';
)JS",
        "ok"
      ))
    return false;
  (void)take_actions(engine, 500);

  auto mapped = layout_snapshot({ 7, 12 });
  mapped->windows[1].x = 50;
  mapped->windows[1].y = 60;
  mapped->windows[1].width = 800;
  mapped->windows[1].height = 600;
  engine.set_state(mapped);
  engine.emit_event(
    "window.map",
    glz::generic { { "id", 12 }, { "initial", true } }
  );
  if (!engine.wait_until_idle(1000ms))
    return false;
  auto actions = take_actions(engine, 500);
  if (!actions)
    return false;
  auto geoms = geometries_for(*actions, 12);
  if (geoms.size() != 2)
    return false;

  // layout.js tiles the newly mapped window first.
  const auto& tiled = geoms[0];
  if (
    tiled.x != 510 || tiled.y != 10 || tiled.width != 480 || tiled.height != 580
    || tiled.from || tiled.duration != 0.0
  )
    return false;

  // animation.js must observe and animate to that tiled target, never the
  // pre-commit initial size.
  const auto& open = geoms[1];
  if (
    open.x != 510 || open.y != 10 || open.width != 480 || open.height != 580
    || !open.from || open.from->x != 530 || open.from->y != 30
    || open.from->width != 440 || open.from->height != 540
    || open.duration != 150.0 || !open.from_opacity || *open.from_opacity != 0.0
    || !open.opacity || *open.opacity != 1.0
  )
    return false;
  for (const auto& geometry : geoms) {
    if (
      geometry.width == 800 || geometry.height == 600 || geometry.x == 50
      || geometry.y == 60
    )
      return false;
  }

  // The logical target stays at the tiled slot. A subsequent client commit
  // must not overwrite the running open animation or emit geometry targeting
  // the initial mapped rectangle.
  auto committed = mapped;
  committed->windows[1].x = 510;
  committed->windows[1].y = 10;
  committed->windows[1].width = 480;
  committed->windows[1].height = 580;
  engine.set_state(committed);
  engine.emit_event("window.resize", glz::generic { { "id", 12 } });
  if (!engine.wait_until_idle(1000ms))
    return false;
  if (auto after_commit = take_actions(engine, 500))
    return false;
  return expect(
    engine,
    "import ura from 'ura';"
    " const rect = ura.window.get(12).rect;"
    " globalThis.__ura_eval_result ="
    " [rect.x, rect.y, rect.width, rect.height].join(',');",
    "510,10,480,580"
  );
}
} // namespace

int main(int argc, char** argv) {
  if (argc != 2) {
    std::cerr << "Expected one test case name\n";
    return 2;
  }

  std::string_view name { argv[1] };
  bool passed = false;
  if (name == "tag-api")
    passed = test_tag_api();
  else if (name == "tag-marks")
    passed = test_tag_marks();
  else if (name == "output-tags")
    passed = test_output_tags();
  else if (name == "animation-fields")
    passed = test_animation_fields();
  else if (name == "transition-hook")
    passed = test_transition_hook();
  else if (name == "layout-change-event")
    passed = test_layout_change_event();
  else if (name == "official-layouts")
    passed = test_official_layouts();
  else if (name == "official-animations")
    passed = test_official_animations();
  else if (name == "layout-strategies")
    passed = test_layout_strategies();
  else if (name == "layout-scope-isolation")
    passed = test_layout_scope_isolation();
  else if (name == "layout-remount")
    passed = test_layout_remount();
  else if (name == "layout-command-sync")
    passed = test_layout_command_sync();
  else if (name == "layout-window-order")
    passed = test_layout_window_order();
  else if (name == "layout-controller")
    passed = test_layout_controller();
  else if (name == "layout-animation-hooks")
    passed = test_layout_animation_hooks();
  else if (name == "animation-hooks")
    passed = test_animation_hooks();
  else if (name == "layout-pure-tiling")
    passed = test_layout_pure_tiling();
  else if (name == "layout-config-blocks")
    passed = test_layout_config_blocks();
  else if (name == "layout-keybind-routing")
    passed = test_layout_keybind_routing();
  else if (name == "layout-dispatch-register")
    passed = test_layout_dispatch_register();
  else if (name == "scrolling-width-keys")
    passed = test_scrolling_width_keys();
  else if (name == "animation-dynamic-style")
    passed = test_animation_dynamic_style();
  else if (name == "layout-keybinds")
    passed = test_layout_keybinds();
  else if (name == "keybind-rewire")
    passed = test_keybind_rewire();
  else if (name == "animation-tag-switch")
    passed = test_animation_tag_switch();
  else if (name == "animation-controller")
    passed = test_animation_controller();
  else if (name == "animation-styles")
    passed = test_animation_styles();
  else if (name == "window-map-layout-animation-target")
    passed = test_window_map_layout_animation_target();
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
