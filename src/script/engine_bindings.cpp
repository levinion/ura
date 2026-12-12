#include "script/bindings.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <climits>
#include <cstdint>
#include <cstdlib>
#include <cstdio>
#include <map>
#include <mutex>
#include <optional>
#include <print>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <unistd.h>
#include <glaze/json/generic.hpp>
#include <quickjs.h>
#include "script/commands.hpp"
#include "script/js_value.hpp"
#include "script/snapshot.hpp"
#include "scene/components.hpp"
#include "util/keybinding.hpp"

namespace ura::script {

namespace {

  using Json = glz::generic;

  int64_t now_ns() {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
             std::chrono::steady_clock::now().time_since_epoch()
    )
      .count();
  }

  static RawBridge* self(JSContext* ctx) {
    return static_cast<RawBridge*>(JS_GetContextOpaque(ctx));
  }

  static uint64_t arg_u64(JSContext* ctx, JSValueConst value) {
    int64_t result = 0;
    if (JS_ToInt64(ctx, &result, value) < 0 || result < 0)
      return 0;
    return static_cast<uint64_t>(result);
  }

  static double arg_double(JSContext* ctx, JSValueConst value) {
    double result = 0;
    JS_ToFloat64(ctx, &result, value);
    return result;
  }

  static std::string arg_string(JSContext* ctx, JSValueConst value) {
    return js_string(ctx, value);
  }

  // Finite-checked, range-clamped integer argument. NaN/Infinity and
  // out-of-range doubles must never reach a narrowing cast (UB).
  static int arg_int(JSContext* ctx, JSValueConst value) {
    double number = arg_double(ctx, value);
    if (!std::isfinite(number))
      return 0;
    return static_cast<int>(
      std::clamp(number, static_cast<double>(INT_MIN), static_cast<double>(INT_MAX))
    );
  }

  static void push_command(RawBridge* bridge, CompositorCommand command) {
    {
      std::scoped_lock lock(*bridge->command_mutex);
      bridge->commands->push_back(std::move(command));
    }
    if (*bridge->command_fd != -1) {
      uint64_t value = 1;
      (void)write(*bridge->command_fd, &value, sizeof(value));
    }
  }

  static JSValue
  raw_snapshot(JSContext* ctx, JSValueConst, int, JSValueConst*) {
    auto* bridge = self(ctx);
    auto snapshot = bridge->snapshot->load();
    if (!snapshot)
      return JS_NewString(ctx, R"({"windows":[],"outputs":[]})");

    Json root;
    root["focused_window_id"] = snapshot->focused_window_id
      ? Json(*snapshot->focused_window_id)
      : Json(nullptr);
    root["focused_output_id"] = snapshot->focused_output_id
      ? Json(*snapshot->focused_output_id)
      : Json(nullptr);

    Json::array_t windows;
    for (const auto& window : snapshot->windows) {
      Json item;
      item["id"] = window.id;
      item["app_id"] = window.app_id;
      item["title"] = window.title;
      item["output"] = window.output;
      item["x"] = window.x;
      item["y"] = window.y;
      item["width"] = window.width;
      item["height"] = window.height;
      item["focused"] = window.focused;
      item["fullscreen"] = window.fullscreen;
      item["maximized"] = window.maximized;
      item["floating"] = window.floating;
      item["mapped"] = window.mapped;
      item["opacity"] = window.opacity;
      item["pid"] = window.pid;
      item["lru"] = window.lru;
      item["rotation"] = window.rotation;
      item["border_color"] = window.border_color;
      item["z_index"] = window.z_index;
      Json::array_t tags;
      for (const auto& tag : window.tags) tags.emplace_back(tag);
      item["tags"] = Json(std::move(tags));
      windows.push_back(std::move(item));
    }
    root["windows"] = Json(std::move(windows));

    Json::array_t outputs;
    for (const auto& output : snapshot->outputs) {
      Json item;
      item["id"] = output.id;
      item["name"] = output.name;
      item["x"] = output.x;
      item["y"] = output.y;
      item["width"] = output.width;
      item["height"] = output.height;
      item["usable_x"] = output.usable_x;
      item["usable_y"] = output.usable_y;
      item["usable_width"] = output.usable_width;
      item["usable_height"] = output.usable_height;
      item["scale"] = output.scale;
      item["focused"] = output.focused;
      item["dpms"] = output.dpms;
      Json::array_t tags;
      for (const auto& tag : output.tags) tags.emplace_back(tag);
      item["tags"] = Json(std::move(tags));
      outputs.push_back(std::move(item));
    }
    root["outputs"] = Json(std::move(outputs));
    root["idle"] = snapshot->idle;
    root["cursor_visible"] = snapshot->cursor_visible;
    root["cursor_x"] = snapshot->cursor_x;
    root["cursor_y"] = snapshot->cursor_y;

    std::string text;
    if (glz::write_json(root, text))
      return JS_NewString(ctx, "{}");
    return JS_NewStringLen(ctx, text.data(), text.size());
  }

  static std::optional<double> finite_number(const Json& value) {
    if (!value.is_number())
      return std::nullopt;
    auto number = value.get<double>();
    if (!std::isfinite(number))
      return std::nullopt;
    return number;
  }

  static EasingParam easing_arg(JSContext* ctx, JSValueConst value) {
    Json parsed;
    if (JS_IsString(value)) {
      if (glz::read_json(parsed, js_string(ctx, value)))
        return std::monostate {};
    } else {
      auto json =
        JsValue(ctx, JS_JSONStringify(ctx, value, JS_UNDEFINED, JS_UNDEFINED));
      if (json.is_exception())
        return std::monostate {};
      if (glz::read_json(parsed, js_string(ctx, json.get())))
        return std::monostate {};
    }
    if (!parsed.is_array())
      return std::monostate {};
    // `Json::as<double>()` aborts (glaze type_mismatch) on null/strings, so
    // every element is validated before it is used. Invalid easing values fall
    // back to a linear animation instead of taking the compositor down.
    auto values = parsed.get<Json::array_t>();
    if (values.size() == 4) {
      std::array<float, 4> bezier {};
      for (std::size_t i = 0; i < 4; ++i) {
        auto number = finite_number(values[i]);
        if (!number)
          return std::monostate {};
        bezier[i] = static_cast<float>(*number);
      }
      return bezier;
    }
    std::vector<float> samples;
    samples.reserve(values.size());
    for (auto& item : values) {
      auto number = finite_number(item);
      if (!number)
        return std::monostate {};
      samples.push_back(static_cast<float>(*number));
    }
    if (samples.empty())
      return std::monostate {};
    return samples;
  }

  static std::optional<Rect<int>> rect_arg(const Json& value) {
    auto* object = value.get_if<Json::object_t>();
    if (!object)
      return std::nullopt;
    auto number = [&](std::string_view key) -> std::optional<int> {
      auto it = object->find(key);
      if (it == object->end())
        return std::nullopt;
      auto number = finite_number(it->second);
      if (!number)
        return std::nullopt;
      double clamped = std::clamp(
        *number, static_cast<double>(INT_MIN), static_cast<double>(INT_MAX)
      );
      return static_cast<int>(std::lround(clamped));
    };
    auto x = number("x");
    auto y = number("y");
    auto width = number("width");
    auto height = number("height");
    if (!x || !y || !width || !height)
      return std::nullopt;
    return Rect<int> { *x, *y, std::max(0, *width), std::max(0, *height) };
  }

  template<typename T>
  static void
  animation_fields_arg(JSContext* ctx, JSValueConst value, T& command) {
    Json parsed;
    if (!JS_IsString(value) || glz::read_json(parsed, js_string(ctx, value)))
      return;
    auto* object = parsed.get_if<Json::object_t>();
    if (!object)
      return;
    auto member = [&](std::string_view key) -> const Json* {
      auto it = object->find(key);
      return it == object->end() ? nullptr : &it->second;
    };
    if (auto* from = member("from"))
      command.from = rect_arg(*from);
    if (auto* from_opacity = member("from_opacity"))
      command.from_opacity = finite_number(*from_opacity);
    if (auto* opacity = member("opacity"))
      command.opacity = finite_number(*opacity);
    if (auto* rotation = member("rotation"))
      command.rotation = finite_number(*rotation);
  }

  static JSValue
  raw_window_close(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
    if (argc < 1)
      return JS_UNDEFINED;
    push_command(self(ctx), WindowClose { arg_u64(ctx, argv[0]) });
    return JS_UNDEFINED;
  }

  static JSValue
  raw_window_focus(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
    if (argc < 1)
      return JS_UNDEFINED;
    push_command(self(ctx), WindowFocus { arg_u64(ctx, argv[0]) });
    return JS_UNDEFINED;
  }

  static JSValue
  raw_window_move(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
    if (argc < 5)
      return JS_UNDEFINED;
    WindowMove command;
    command.id = arg_u64(ctx, argv[0]);
    command.x = arg_int(ctx, argv[1]);
    command.y = arg_int(ctx, argv[2]);
    command.duration = arg_double(ctx, argv[3]);
    command.easing = easing_arg(ctx, argv[4]);
    if (argc >= 6)
      animation_fields_arg(ctx, argv[5], command);
    push_command(self(ctx), std::move(command));
    return JS_UNDEFINED;
  }

  static JSValue raw_window_resize(
    JSContext* ctx,
    JSValueConst,
    int argc,
    JSValueConst* argv
  ) {
    if (argc < 5)
      return JS_UNDEFINED;
    WindowResize command;
    command.id = arg_u64(ctx, argv[0]);
    command.width = arg_int(ctx, argv[1]);
    command.height = arg_int(ctx, argv[2]);
    command.duration = arg_double(ctx, argv[3]);
    command.easing = easing_arg(ctx, argv[4]);
    if (argc >= 6)
      animation_fields_arg(ctx, argv[5], command);
    push_command(self(ctx), std::move(command));
    return JS_UNDEFINED;
  }

  static JSValue raw_window_opacity(
    JSContext* ctx,
    JSValueConst,
    int argc,
    JSValueConst* argv
  ) {
    if (argc < 4)
      return JS_UNDEFINED;
    WindowSetOpacity command;
    command.id = arg_u64(ctx, argv[0]);
    command.opacity = arg_double(ctx, argv[1]);
    command.duration = arg_double(ctx, argv[2]);
    command.easing = easing_arg(ctx, argv[3]);
    push_command(self(ctx), std::move(command));
    return JS_UNDEFINED;
  }

  static JSValue raw_window_geometry(
    JSContext* ctx,
    JSValueConst,
    int argc,
    JSValueConst* argv
  ) {
    if (argc < 7)
      return JS_UNDEFINED;
    WindowSetGeometry command;
    command.id = arg_u64(ctx, argv[0]);
    command.x = arg_int(ctx, argv[1]);
    command.y = arg_int(ctx, argv[2]);
    command.width = arg_int(ctx, argv[3]);
    command.height = arg_int(ctx, argv[4]);
    command.duration = arg_double(ctx, argv[5]);
    command.easing = easing_arg(ctx, argv[6]);
    if (argc >= 8)
      animation_fields_arg(ctx, argv[7], command);
    push_command(self(ctx), std::move(command));
    return JS_UNDEFINED;
  }

  static JSValue raw_window_zindex(
    JSContext* ctx,
    JSValueConst,
    int argc,
    JSValueConst* argv
  ) {
    if (argc < 2)
      return JS_UNDEFINED;
    WindowSetZIndex command;
    command.id = arg_u64(ctx, argv[0]);
    command.z_index = arg_int(ctx, argv[1]);
    push_command(self(ctx), std::move(command));
    return JS_UNDEFINED;
  }

  static JSValue raw_reload(JSContext* ctx, JSValueConst, int, JSValueConst*) {
    push_command(self(ctx), CompositorReload {});
    return JS_UNDEFINED;
  }

  static JSValue
  raw_window_tags(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
    if (argc < 2)
      return JS_UNDEFINED;
    WindowSetTags command;
    command.id = arg_u64(ctx, argv[0]);
    auto json =
      JsValue(ctx, JS_JSONStringify(ctx, argv[1], JS_UNDEFINED, JS_UNDEFINED));
    Json value;
    if (
      !json.is_exception() && !glz::read_json(value, js_string(ctx, json.get()))
    ) {
      if (value.is_array()) {
        for (auto& item : value.get<Json::array_t>()) {
          if (item.is_string())
            command.tags.push_back(item.get<std::string>());
        }
      }
    }
    push_command(self(ctx), std::move(command));
    return JS_UNDEFINED;
  }

  static JSValue raw_window_floating(
    JSContext* ctx,
    JSValueConst,
    int argc,
    JSValueConst* argv
  ) {
    if (argc < 2)
      return JS_UNDEFINED;
    WindowSetFloating command;
    command.id = arg_u64(ctx, argv[0]);
    command.floating = JS_ToBool(ctx, argv[1]) > 0;
    push_command(self(ctx), command);
    return JS_UNDEFINED;
  }

  static JSValue raw_window_fullscreen(
    JSContext* ctx,
    JSValueConst,
    int argc,
    JSValueConst* argv
  ) {
    if (argc < 2)
      return JS_UNDEFINED;
    WindowSetFullscreen command;
    command.id = arg_u64(ctx, argv[0]);
    command.fullscreen = JS_ToBool(ctx, argv[1]) > 0;
    push_command(self(ctx), command);
    return JS_UNDEFINED;
  }

  static JSValue
  raw_output_tags(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
    if (argc < 2)
      return JS_UNDEFINED;
    OutputSelectTags command;
    command.id = arg_u64(ctx, argv[0]);
    auto json =
      JsValue(ctx, JS_JSONStringify(ctx, argv[1], JS_UNDEFINED, JS_UNDEFINED));
    Json value;
    if (
      !json.is_exception() && !glz::read_json(value, js_string(ctx, json.get()))
    ) {
      if (value.is_array()) {
        for (auto& item : value.get<Json::array_t>()) {
          if (item.is_string())
            command.tags.push_back(item.get<std::string>());
        }
      }
    }
    push_command(self(ctx), std::move(command));
    return JS_UNDEFINED;
  }

  static JSValue
  raw_spawn(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
    if (argc < 1)
      return JS_UNDEFINED;
    auto json =
      JsValue(ctx, JS_JSONStringify(ctx, argv[0], JS_UNDEFINED, JS_UNDEFINED));
    Json value;
    SpawnProcess command;
    if (
      !json.is_exception() && !glz::read_json(value, js_string(ctx, json.get()))
    ) {
      if (value.is_array()) {
        for (auto& item : value.get<Json::array_t>()) {
          if (item.is_string())
            command.argv.push_back(item.get<std::string>());
        }
      }
    }
    push_command(self(ctx), std::move(command));
    return JS_UNDEFINED;
  }

  static JSValue
  raw_notify(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
    if (argc < 2)
      return JS_UNDEFINED;
    Notify command;
    command.summary = arg_string(ctx, argv[0]);
    command.body = arg_string(ctx, argv[1]);
    push_command(self(ctx), std::move(command));
    return JS_UNDEFINED;
  }

  static JSValue raw_quit(JSContext* ctx, JSValueConst, int, JSValueConst*) {
    push_command(self(ctx), CompositorQuit {});
    return JS_UNDEFINED;
  }

  static JSValue
  raw_log(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
    std::string text;
    for (int i = 0; i < argc; ++i) {
      if (i)
        text.push_back(' ');
      text += arg_string(ctx, argv[i]);
    }
    std::println(stderr, "[ura-script] {}", text);
    return JS_UNDEFINED;
  }

  static JSValue raw_register_command(
    JSContext* ctx,
    JSValueConst,
    int argc,
    JSValueConst* argv
  ) {
    if (argc < 1)
      return JS_UNDEFINED;
    auto name = arg_string(ctx, argv[0]);
    if (name.starts_with("__ura_"))
      return JS_UNDEFINED;
    auto* bridge = self(ctx);
    std::scoped_lock lock(*bridge->state_mutex);
    if (
      std::find(bridge->command_names->begin(), bridge->command_names->end(), name)
      == bridge->command_names->end()
    )
      bridge->command_names->push_back(std::move(name));
    return JS_UNDEFINED;
  }

  static JSValue raw_unregister_command(
    JSContext* ctx,
    JSValueConst,
    int argc,
    JSValueConst* argv
  ) {
    if (argc < 1)
      return JS_UNDEFINED;
    auto name = arg_string(ctx, argv[0]);
    auto* bridge = self(ctx);
    std::scoped_lock lock(*bridge->state_mutex);
    std::erase(*bridge->command_names, name);
    return JS_UNDEFINED;
  }

  static JSValue raw_replace_keybinds(
    JSContext* ctx,
    JSValueConst,
    int argc,
    JSValueConst* argv
  ) {
    if (argc < 1)
      return JS_UNDEFINED;
    auto text = arg_string(ctx, argv[0]);
    Json value;
    RegisterKeybindTable table;
    if (!glz::read_json(value, text) && value.is_array()) {
      for (auto& item : value.get<Json::array_t>()) {
        if (!item.is_object())
          continue;
        auto* object = item.get_if<Json::object_t>();
        if (!object)
          continue;
        KeybindSpec spec;
        if (
          auto it = object->find("mods");
          it != object->end() && it->second.is_string()
        )
          spec.mods = it->second.get<std::string>();
        if (
          auto it = object->find("key");
          it != object->end() && it->second.is_string()
        )
          spec.key = it->second.get<std::string>();
        if (
          auto it = object->find("command");
          it != object->end() && it->second.is_string()
        )
          spec.command = it->second.get<std::string>();
        auto bool_field = [&](std::string_view key) -> bool {
          auto it = object->find(key);
          return it != object->end() && it->second.is_boolean()
            && it->second.get<bool>();
        };
        spec.repeat = bool_field("repeat");
        spec.locked = bool_field("locked");
        spec.release = bool_field("release");
        table.keybinds.push_back(std::move(spec));
      }
    }
    push_command(self(ctx), std::move(table));
    return JS_UNDEFINED;
  }

  static JSValue raw_replace_rules(
    JSContext* ctx,
    JSValueConst,
    int argc,
    JSValueConst* argv
  ) {
    if (argc < 1)
      return JS_UNDEFINED;
    auto text = arg_string(ctx, argv[0]);
    Json value;
    RegisterRuleTable table;
    if (!glz::read_json(value, text) && value.is_array()) {
      for (auto& item : value.get<Json::array_t>()) {
        if (!item.is_object())
          continue;
        auto* object = item.get_if<Json::object_t>();
        if (!object)
          continue;
        WindowRuleSpec spec;
        auto string_field = [&](std::string_view key) -> std::string {
          auto it = object->find(key);
          return it != object->end() && it->second.is_string()
            ? it->second.get<std::string>()
            : std::string {};
        };
        spec.app_id = string_field("app_id");
        spec.title = string_field("title");
        spec.output = string_field("output");
        if (
          auto it = object->find("tags");
          it != object->end() && it->second.is_array()
        ) {
          for (auto& tag : it->second.get<Json::array_t>())
            if (tag.is_string())
              spec.tags.push_back(tag.get<std::string>());
        }
        if (
          auto it = object->find("floating");
          it != object->end() && it->second.is_boolean()
        )
          spec.floating = it->second.get<bool>();
        if (
          auto it = object->find("fullscreen");
          it != object->end() && it->second.is_boolean()
        )
          spec.fullscreen = it->second.get<bool>();
        if (
          auto it = object->find("opacity");
          it != object->end() && it->second.is_number()
        )
          spec.opacity = it->second.get<double>();
        if (
          auto it = object->find("border_color");
          it != object->end() && it->second.is_string()
        )
          spec.border_color = it->second.get<std::string>();
        table.rules.push_back(std::move(spec));
      }
    }
    push_command(self(ctx), std::move(table));
    return JS_UNDEFINED;
  }


  static std::optional<int> int_field(const Json& value, std::string_view key) {
    auto* object = value.get_if<Json::object_t>();
    if (!object)
      return {};
    auto it = object->find(key);
    if (it == object->end() || !it->second.is_number())
      return {};
    return static_cast<int>(std::lround(it->second.get<double>()));
  }

  static std::optional<double> number_field(const Json& value, std::string_view key) {
    auto* object = value.get_if<Json::object_t>();
    if (!object)
      return {};
    auto it = object->find(key);
    if (it == object->end() || !it->second.is_number())
      return {};
    return it->second.get<double>();
  }

  static std::optional<bool> bool_field(const Json& value, std::string_view key) {
    auto* object = value.get_if<Json::object_t>();
    if (!object)
      return {};
    auto it = object->find(key);
    if (it == object->end() || !it->second.is_boolean())
      return {};
    return it->second.get<bool>();
  }

  static std::string string_field(const Json& value, std::string_view key) {
    auto* object = value.get_if<Json::object_t>();
    if (!object)
      return {};
    auto it = object->find(key);
    if (it == object->end() || !it->second.is_string())
      return {};
    return it->second.get<std::string>();
  }

  static bool parse_config(JSContext* ctx, JSValueConst value, Json& parsed) {
    auto json =
      JsValue(ctx, JS_JSONStringify(ctx, value, JS_UNDEFINED, JS_UNDEFINED));
    if (json.is_exception() || glz::read_json(parsed, js_string(ctx, json.get())))
      return false;
    return true;
  }

  static JSValue raw_validate_keybind(
    JSContext* ctx,
    JSValueConst,
    int argc,
    JSValueConst* argv
  ) {
    if (argc < 1)
      return JS_FALSE;
    auto chord = arg_string(ctx, argv[0]);
    return JS_NewBool(ctx, util::get_keybinding_id(chord).has_value());
  }

  static JSValue raw_window_border_color(
    JSContext* ctx,
    JSValueConst,
    int argc,
    JSValueConst* argv
  ) {
    if (argc < 2)
      return JS_UNDEFINED;
    WindowSetBorderColor command;
    command.id = arg_u64(ctx, argv[0]);
    command.color = arg_string(ctx, argv[1]);
    push_command(self(ctx), std::move(command));
    return JS_UNDEFINED;
  }

  static JSValue raw_window_begin_move(
    JSContext* ctx,
    JSValueConst,
    int argc,
    JSValueConst* argv
  ) {
    if (argc < 1)
      return JS_UNDEFINED;
    push_command(self(ctx), WindowBeginMove { arg_u64(ctx, argv[0]) });
    return JS_UNDEFINED;
  }

  static JSValue raw_window_begin_resize(
    JSContext* ctx,
    JSValueConst,
    int argc,
    JSValueConst* argv
  ) {
    if (argc < 1)
      return JS_UNDEFINED;
    push_command(self(ctx), WindowBeginResize { arg_u64(ctx, argv[0]) });
    return JS_UNDEFINED;
  }

  static JSValue raw_input_set_keyboard(
    JSContext* ctx,
    JSValueConst,
    int argc,
    JSValueConst* argv
  ) {
    if (argc < 1)
      return JS_UNDEFINED;
    Json value;
    InputSetKeyboard command;
    if (parse_config(ctx, argv[0], value)) {
      command.repeat_rate = int_field(value, "repeat_rate");
      command.repeat_delay = int_field(value, "repeat_delay");
      command.layout = string_field(value, "layout");
      command.variant = string_field(value, "variant");
      command.options = string_field(value, "options");
    }
    push_command(self(ctx), std::move(command));
    return JS_UNDEFINED;
  }

  static JSValue raw_input_set_pointer(
    JSContext* ctx,
    JSValueConst,
    int argc,
    JSValueConst* argv
  ) {
    if (argc < 1)
      return JS_UNDEFINED;
    Json value;
    InputSetPointer command;
    if (parse_config(ctx, argv[0], value)) {
      command.accel_speed = number_field(value, "accel_speed");
      command.accel_profile = string_field(value, "accel_profile");
      command.natural_scroll = bool_field(value, "natural_scroll");
    }
    push_command(self(ctx), std::move(command));
    return JS_UNDEFINED;
  }

  static JSValue raw_input_set_touchpad(
    JSContext* ctx,
    JSValueConst,
    int argc,
    JSValueConst* argv
  ) {
    if (argc < 1)
      return JS_UNDEFINED;
    Json value;
    InputSetTouchpad command;
    if (parse_config(ctx, argv[0], value)) {
      command.tap_to_click = bool_field(value, "tap_to_click");
      command.natural_scroll = bool_field(value, "natural_scroll");
      command.disable_while_typing =
        bool_field(value, "disable_while_typing");
      command.accel_speed = number_field(value, "accel_speed");
    }
    push_command(self(ctx), std::move(command));
    return JS_UNDEFINED;
  }

  static JSValue raw_cursor_set_theme(
    JSContext* ctx,
    JSValueConst,
    int argc,
    JSValueConst* argv
  ) {
    if (argc < 2)
      return JS_UNDEFINED;
    CursorSetTheme command;
    command.name = arg_string(ctx, argv[0]);
    command.size = arg_double(ctx, argv[1]);
    push_command(self(ctx), std::move(command));
    return JS_UNDEFINED;
  }

  static JSValue raw_cursor_set_shape(
    JSContext* ctx,
    JSValueConst,
    int argc,
    JSValueConst* argv
  ) {
    if (argc < 1)
      return JS_UNDEFINED;
    CursorSetShape command;
    command.name = arg_string(ctx, argv[0]);
    push_command(self(ctx), std::move(command));
    return JS_UNDEFINED;
  }

  static JSValue raw_cursor_set_visible(
    JSContext* ctx,
    JSValueConst,
    int argc,
    JSValueConst* argv
  ) {
    if (argc < 1)
      return JS_UNDEFINED;
    CursorSetVisible command;
    command.visible = JS_ToBool(ctx, argv[0]) > 0;
    push_command(self(ctx), std::move(command));
    return JS_UNDEFINED;
  }

  static JSValue
  raw_env_set(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
    if (argc < 2)
      return JS_UNDEFINED;
    EnvSet command;
    command.name = arg_string(ctx, argv[0]);
    command.value = arg_string(ctx, argv[1]);
    // The overlay is worker-local; plugin.cpp applies setenv on the main
    // thread. setenv from here would race with command handling.
    auto* bridge = self(ctx);
    if (bridge && bridge->env_overlay && !command.name.empty()
        && command.name.find('=') == std::string::npos) {
      (*bridge->env_overlay)[command.name] = command.value;
    }
    push_command(self(ctx), std::move(command));
    return JS_UNDEFINED;
  }

  static JSValue raw_env_unset(
    JSContext* ctx,
    JSValueConst,
    int argc,
    JSValueConst* argv
  ) {
    if (argc < 1)
      return JS_UNDEFINED;
    EnvUnset command;
    command.name = arg_string(ctx, argv[0]);
    auto* bridge = self(ctx);
    if (bridge && bridge->env_overlay)
      (*bridge->env_overlay)[command.name] = std::nullopt;
    push_command(self(ctx), std::move(command));
    return JS_UNDEFINED;
  }

  static JSValue raw_idle_set_inhibitor(
    JSContext* ctx,
    JSValueConst,
    int argc,
    JSValueConst* argv
  ) {
    if (argc < 1)
      return JS_UNDEFINED;
    IdleSetInhibitor command;
    command.enabled = JS_ToBool(ctx, argv[0]) > 0;
    push_command(self(ctx), std::move(command));
    return JS_UNDEFINED;
  }

  static JSValue raw_idle_notify_activity(
    JSContext* ctx,
    JSValueConst,
    int,
    JSValueConst*
  ) {
    push_command(self(ctx), IdleNotifyActivity {});
    return JS_UNDEFINED;
  }


  static JSValue raw_env_get(
    JSContext* ctx,
    JSValueConst,
    int argc,
    JSValueConst* argv
  ) {
    if (argc < 1)
      return JS_UNDEFINED;
    auto name = arg_string(ctx, argv[0]);
    auto* bridge = self(ctx);
    if (bridge && bridge->env_overlay) {
      auto it = bridge->env_overlay->find(name);
      if (it != bridge->env_overlay->end()) {
        if (!it->second)
          return JS_UNDEFINED;
        return JS_NewString(ctx, it->second->c_str());
      }
    }
    const char* value = std::getenv(name.c_str());
    if (!value)
      return JS_UNDEFINED;
    return JS_NewString(ctx, value);
  }

  static JSValue raw_subscribe_event(
    JSContext* ctx,
    JSValueConst,
    int argc,
    JSValueConst* argv
  ) {
    if (argc < 1)
      return JS_UNDEFINED;
    auto* bridge = self(ctx);
    auto event = arg_string(ctx, argv[0]);
    std::scoped_lock lock(*bridge->subscription_mutex);
    (*bridge->subscriptions)[event]++;
    return JS_UNDEFINED;
  }

  static JSValue raw_unsubscribe_event(
    JSContext* ctx,
    JSValueConst,
    int argc,
    JSValueConst* argv
  ) {
    if (argc < 1)
      return JS_UNDEFINED;
    auto* bridge = self(ctx);
    auto event = arg_string(ctx, argv[0]);
    std::scoped_lock lock(*bridge->subscription_mutex);
    auto it = bridge->subscriptions->find(event);
    if (it == bridge->subscriptions->end())
      return JS_UNDEFINED;
    if (--it->second <= 0)
      bridge->subscriptions->erase(it);
    return JS_UNDEFINED;
  }

  static JSValue
  add_timer(JSContext* ctx, int argc, JSValueConst* argv, bool repeat);

  static JSValue
  raw_set_timeout(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
    return add_timer(ctx, argc, argv, false);
  }

  static JSValue
  raw_set_interval(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
    return add_timer(ctx, argc, argv, true);
  }

  static JSValue
  add_timer(JSContext* ctx, int argc, JSValueConst* argv, bool repeat) {
    if (argc < 2 || !JS_IsFunction(ctx, argv[0]))
      return JS_UNDEFINED;
    auto* bridge = self(ctx);
    auto id = (*bridge->next_timer_id)++;
    auto interval =
      std::max<int64_t>(0, static_cast<int64_t>(arg_double(ctx, argv[1])));
    Timer timer;
    timer.callback = JS_DupValue(ctx, argv[0]);
    timer.deadline_ns = now_ns() + interval * 1000000LL;
    timer.interval_ns = interval * 1000000LL;
    timer.repeat = repeat;
    bridge->timers->emplace(id, timer);
    return JS_NewInt64(ctx, id);
  }

  static JSValue
  raw_clear_timer(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
    if (argc < 1)
      return JS_UNDEFINED;
    int64_t id = 0;
    if (JS_ToInt64(ctx, &id, argv[0]) < 0)
      return JS_UNDEFINED;
    auto* bridge = self(ctx);
    auto it = bridge->timers->find(id);
    if (it != bridge->timers->end()) {
      JS_FreeValue(ctx, it->second.callback);
      bridge->timers->erase(it);
    }
    return JS_UNDEFINED;
  }

} // namespace

  static JSValue raw_window_set_rotation(
    JSContext* ctx,
    JSValueConst,
    int argc,
    JSValueConst* argv
  ) {
    if (argc < 4)
      return JS_UNDEFINED;
    WindowSetRotation command;
    command.id = arg_u64(ctx, argv[0]);
    command.rotation = arg_double(ctx, argv[1]);
    command.duration = arg_double(ctx, argv[2]);
    command.easing = easing_arg(ctx, argv[3]);
    push_command(self(ctx), std::move(command));
    return JS_UNDEFINED;
  }

  static JSValue raw_idle_add_timeout(
    JSContext* ctx,
    JSValueConst,
    int argc,
    JSValueConst* argv
  ) {
    if (argc < 2)
      return JS_UNDEFINED;
    IdleAddTimeout command;
    command.name = arg_string(ctx, argv[0]);
    command.timeout_ms = static_cast<int64_t>(arg_double(ctx, argv[1]));
    push_command(self(ctx), std::move(command));
    return JS_UNDEFINED;
  }

  static JSValue raw_idle_remove_timeout(
    JSContext* ctx,
    JSValueConst,
    int argc,
    JSValueConst* argv
  ) {
    if (argc < 1)
      return JS_UNDEFINED;
    IdleRemoveTimeout command;
    command.name = arg_string(ctx, argv[0]);
    push_command(self(ctx), std::move(command));
    return JS_UNDEFINED;
  }

  static JSValue raw_idle_clear_timeouts(
    JSContext* ctx,
    JSValueConst,
    int,
    JSValueConst*
  ) {
    push_command(self(ctx), IdleClearTimeouts {});
    return JS_UNDEFINED;
  }

  static JSValue raw_output_set_dpms(
    JSContext* ctx,
    JSValueConst,
    int argc,
    JSValueConst* argv
  ) {
    if (argc < 2)
      return JS_UNDEFINED;
    OutputSetDpms command;
    command.id = arg_u64(ctx, argv[0]);
    command.enabled = JS_ToBool(ctx, argv[1]) > 0;
    push_command(self(ctx), std::move(command));
    return JS_UNDEFINED;
  }

void install_raw_api(JSContext* ctx) {
  auto global_object = JsValue(ctx, JS_GetGlobalObject(ctx));
  auto raw = JsValue(ctx, JS_NewObject(ctx));
  auto add = [&](const char* name, JSCFunction* function, int length) {
    JS_SetPropertyStr(
      ctx,
      raw.get(),
      name,
      JS_NewCFunction(ctx, function, name, length)
    );
  };
  add("snapshot", &raw_snapshot, 0);
  add("windowClose", &raw_window_close, 1);
  add("windowFocus", &raw_window_focus, 1);
  add("windowMove", &raw_window_move, 5);
  add("windowResize", &raw_window_resize, 5);
  add("windowSetOpacity", &raw_window_opacity, 4);
  add("windowSetRotation", &raw_window_set_rotation, 4);
  add("windowSetGeometry", &raw_window_geometry, 7);
  add("windowSetZIndex", &raw_window_zindex, 2);
  add("windowSetTags", &raw_window_tags, 2);
  add("windowSetFloating", &raw_window_floating, 2);
  add("windowSetFullscreen", &raw_window_fullscreen, 2);
  add("windowSetBorderColor", &raw_window_border_color, 2);
  add("windowBeginMove", &raw_window_begin_move, 1);
  add("windowBeginResize", &raw_window_begin_resize, 1);
  add("validateKeybind", &raw_validate_keybind, 1);
  add("inputSetKeyboard", &raw_input_set_keyboard, 1);
  add("inputSetPointer", &raw_input_set_pointer, 1);
  add("inputSetTouchpad", &raw_input_set_touchpad, 1);
  add("cursorSetTheme", &raw_cursor_set_theme, 2);
  add("cursorSetShape", &raw_cursor_set_shape, 1);
  add("cursorSetVisible", &raw_cursor_set_visible, 1);
  add("envGet", &raw_env_get, 1);
  add("envSet", &raw_env_set, 2);
  add("envUnset", &raw_env_unset, 1);
  add("idleSetInhibitor", &raw_idle_set_inhibitor, 1);
  add("idleNotifyActivity", &raw_idle_notify_activity, 0);
  add("idleAddTimeout", &raw_idle_add_timeout, 2);
  add("idleRemoveTimeout", &raw_idle_remove_timeout, 1);
  add("idleClearTimeouts", &raw_idle_clear_timeouts, 0);
  add("outputSelectTags", &raw_output_tags, 2);
  add("outputSetDpms", &raw_output_set_dpms, 2);
  add("spawn", &raw_spawn, 1);
  add("notify", &raw_notify, 2);
  add("quit", &raw_quit, 0);
  add("reload", &raw_reload, 0);
  add("log", &raw_log, 1);
  add("registerCommand", &raw_register_command, 1);
  add("unregisterCommand", &raw_unregister_command, 1);
  add("replaceKeybinds", &raw_replace_keybinds, 1);
  add("replaceRules", &raw_replace_rules, 1);
  add("subscribeEvent", &raw_subscribe_event, 1);
  add("unsubscribeEvent", &raw_unsubscribe_event, 1);
  {
    auto layers = JsValue(ctx, JS_NewObject(ctx));
    auto set_layer = [&](const char* name, int32_t value) {
      JS_SetPropertyStr(ctx, layers.get(), name, JS_NewInt32(ctx, value));
    };
    set_layer("background", SceneLayer::Background);
    set_layer("bottom", SceneLayer::Bottom);
    set_layer("normal", SceneLayer::Normal);
    set_layer("top", SceneLayer::Top);
    set_layer("floating", SceneLayer::Floating);
    set_layer("fullscreen", SceneLayer::Fullscreen);
    set_layer("popup", SceneLayer::PopupLayer);
    set_layer("overlay", SceneLayer::Overlay);
    set_layer("lock_screen", SceneLayer::LockScreen);
    JS_SetPropertyStr(ctx, raw.get(), "layers", JS_DupValue(ctx, layers.get()));
  }
  JS_SetPropertyStr(
    ctx,
    global_object.get(),
    "__ura_raw",
    raw.release()
  );
}

void install_timers(JSContext* ctx) {
  auto global_object = JsValue(ctx, JS_GetGlobalObject(ctx));
  JS_SetPropertyStr(
    ctx,
    global_object.get(),
    "setTimeout",
    JS_NewCFunction(ctx, &raw_set_timeout, "setTimeout", 2)
  );
  JS_SetPropertyStr(
    ctx,
    global_object.get(),
    "setInterval",
    JS_NewCFunction(ctx, &raw_set_interval, "setInterval", 2)
  );
  JS_SetPropertyStr(
    ctx,
    global_object.get(),
    "clearTimeout",
    JS_NewCFunction(ctx, &raw_clear_timer, "clearTimeout", 1)
  );
  JS_SetPropertyStr(
    ctx,
    global_object.get(),
    "clearInterval",
    JS_NewCFunction(ctx, &raw_clear_timer, "clearInterval", 1)
  );
}

void clear_timers(JSContext* ctx, std::map<int64_t, Timer>& timers) {
  for (auto& [_, timer] : timers) JS_FreeValue(ctx, timer.callback);
  timers.clear();
}

int64_t next_timer_deadline(const std::map<int64_t, Timer>& timers) {
  int64_t result = 0;
  for (const auto& [_, timer] : timers) {
    if (result == 0 || timer.deadline_ns < result)
      result = timer.deadline_ns;
  }
  return result;
}

} // namespace ura::script
