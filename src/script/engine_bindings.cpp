#include "script/bindings.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <climits>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <optional>
#include <print>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <glaze/json/generic.hpp>
#include <quickjs.h>
#include "scene/components.hpp"
#include "script/host.hpp"
#include "script/js_value.hpp"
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

  RawBridge* self(JSContext* ctx) {
    return static_cast<RawBridge*>(JS_GetContextOpaque(ctx));
  }

  uint64_t arg_u64(JSContext* ctx, JSValueConst value) {
    int64_t result = 0;
    if (JS_ToInt64(ctx, &result, value) < 0 || result < 0)
      return 0;
    return static_cast<uint64_t>(result);
  }

  double arg_double(JSContext* ctx, JSValueConst value) {
    double result = 0;
    JS_ToFloat64(ctx, &result, value);
    return result;
  }

  std::string arg_string(JSContext* ctx, JSValueConst value) {
    return js_string(ctx, value);
  }

  // Finite-checked, range-clamped integer argument. NaN/Infinity and
  // out-of-range doubles must never reach a narrowing cast (UB).
  int arg_int(JSContext* ctx, JSValueConst value) {
    double number = arg_double(ctx, value);
    if (!std::isfinite(number))
      return 0;
    return static_cast<int>(
      std::clamp(number, static_cast<double>(INT_MIN), static_cast<double>(INT_MAX))
    );
  }

  std::vector<std::string> arg_string_array(JSContext* ctx, JSValueConst value) {
    std::vector<std::string> result;
    if (!JS_IsArray(value))
      return result;
    auto len_val = JsValue(ctx, JS_GetPropertyStr(ctx, value, "length"));
    uint32_t length = 0;
    if (JS_ToUint32(ctx, &length, len_val.get()) < 0)
      return result;
    result.reserve(length);
    for (uint32_t i = 0; i < length; ++i) {
      auto item = JsValue(ctx, JS_GetPropertyUint32(ctx, value, i));
      if (JS_IsString(item.get()))
        result.push_back(js_string(ctx, item.get()));
    }
    return result;
  }

  JSValue string_array_to_js(
    JSContext* ctx,
    const std::vector<std::string>& items
  ) {
    JSValue array = JS_NewArray(ctx);
    for (uint32_t i = 0; i < items.size(); ++i) {
      JS_SetPropertyUint32(
        ctx,
        array,
        i,
        JS_NewStringLen(ctx, items[i].data(), items[i].size())
      );
    }
    return array;
  }

  JSValue window_to_js(JSContext* ctx, const WindowInfo& window) {
    JSValue obj = JS_NewObject(ctx);
    auto set_str = [&](const char* key, const std::string& val) {
      JS_SetPropertyStr(
        ctx, obj, key, JS_NewStringLen(ctx, val.data(), val.size())
      );
    };
    JS_SetPropertyStr(
      ctx, obj, "id", JS_NewInt64(ctx, static_cast<int64_t>(window.id))
    );
    set_str("app_id", window.app_id);
    set_str("title", window.title);
    JS_SetPropertyStr(
      ctx, obj, "output", JS_NewInt64(ctx, static_cast<int64_t>(window.output))
    );
    JS_SetPropertyStr(ctx, obj, "x", JS_NewFloat64(ctx, window.x));
    JS_SetPropertyStr(ctx, obj, "y", JS_NewFloat64(ctx, window.y));
    JS_SetPropertyStr(ctx, obj, "width", JS_NewFloat64(ctx, window.width));
    JS_SetPropertyStr(ctx, obj, "height", JS_NewFloat64(ctx, window.height));
    JS_SetPropertyStr(ctx, obj, "focused", JS_NewBool(ctx, window.focused));
    JS_SetPropertyStr(
      ctx, obj, "fullscreen", JS_NewBool(ctx, window.fullscreen)
    );
    JS_SetPropertyStr(ctx, obj, "maximized", JS_NewBool(ctx, window.maximized));
    JS_SetPropertyStr(ctx, obj, "mapped", JS_NewBool(ctx, window.mapped));
    JS_SetPropertyStr(ctx, obj, "opacity", JS_NewFloat64(ctx, window.opacity));
    JS_SetPropertyStr(ctx, obj, "pid", JS_NewInt64(ctx, window.pid));
    JS_SetPropertyStr(
      ctx, obj, "lru", JS_NewInt64(ctx, static_cast<int64_t>(window.lru))
    );
    JS_SetPropertyStr(
      ctx, obj, "rotation", JS_NewFloat64(ctx, window.rotation)
    );
    set_str("border_color", window.border_color);
    JS_SetPropertyStr(
      ctx,
      obj,
      "corner_radius",
      JS_NewFloat64(ctx, static_cast<double>(window.corner_radius))
    );
    JS_SetPropertyStr(ctx, obj, "z_index", JS_NewInt32(ctx, window.z_index));
    JS_SetPropertyStr(ctx, obj, "tags", string_array_to_js(ctx, window.tags));
    return obj;
  }

  JSValue output_to_js(JSContext* ctx, const OutputInfo& output) {
    JSValue obj = JS_NewObject(ctx);
    JS_SetPropertyStr(
      ctx, obj, "id", JS_NewInt64(ctx, static_cast<int64_t>(output.id))
    );
    JS_SetPropertyStr(
      ctx,
      obj,
      "name",
      JS_NewStringLen(ctx, output.name.data(), output.name.size())
    );
    JS_SetPropertyStr(ctx, obj, "x", JS_NewFloat64(ctx, output.x));
    JS_SetPropertyStr(ctx, obj, "y", JS_NewFloat64(ctx, output.y));
    JS_SetPropertyStr(ctx, obj, "width", JS_NewFloat64(ctx, output.width));
    JS_SetPropertyStr(ctx, obj, "height", JS_NewFloat64(ctx, output.height));
    JS_SetPropertyStr(
      ctx, obj, "usable_x", JS_NewFloat64(ctx, output.usable_x)
    );
    JS_SetPropertyStr(
      ctx, obj, "usable_y", JS_NewFloat64(ctx, output.usable_y)
    );
    JS_SetPropertyStr(
      ctx, obj, "usable_width", JS_NewFloat64(ctx, output.usable_width)
    );
    JS_SetPropertyStr(
      ctx, obj, "usable_height", JS_NewFloat64(ctx, output.usable_height)
    );
    JS_SetPropertyStr(ctx, obj, "scale", JS_NewFloat64(ctx, output.scale));
    JS_SetPropertyStr(ctx, obj, "focused", JS_NewBool(ctx, output.focused));
    JS_SetPropertyStr(ctx, obj, "dpms", JS_NewBool(ctx, output.dpms));
    JS_SetPropertyStr(ctx, obj, "tags", string_array_to_js(ctx, output.tags));
    return obj;
  }

  // Direct query bindings
  JSValue
  raw_window_get(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
    if (argc < 1)
      return JS_NULL;
    auto info = self(ctx)->host->window(arg_u64(ctx, argv[0]));
    if (!info)
      return JS_NULL;
    return window_to_js(ctx, *info);
  }

  JSValue raw_window_all(JSContext* ctx, JSValueConst, int, JSValueConst*) {
    auto list = self(ctx)->host->windows();
    JSValue array = JS_NewArray(ctx);
    for (uint32_t i = 0; i < list.size(); ++i)
      JS_SetPropertyUint32(ctx, array, i, window_to_js(ctx, list[i]));
    return array;
  }

  JSValue raw_window_focused(JSContext* ctx, JSValueConst, int, JSValueConst*) {
    auto* host = self(ctx)->host;
    auto id = host->focused_window_id();
    if (!id)
      return JS_NULL;
    auto info = host->window(*id);
    if (!info)
      return JS_NULL;
    return window_to_js(ctx, *info);
  }

  JSValue
  raw_output_get(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
    if (argc < 1)
      return JS_NULL;
    auto info = self(ctx)->host->output(arg_u64(ctx, argv[0]));
    if (!info)
      return JS_NULL;
    return output_to_js(ctx, *info);
  }

  JSValue raw_output_all(JSContext* ctx, JSValueConst, int, JSValueConst*) {
    auto list = self(ctx)->host->outputs();
    JSValue array = JS_NewArray(ctx);
    for (uint32_t i = 0; i < list.size(); ++i)
      JS_SetPropertyUint32(ctx, array, i, output_to_js(ctx, list[i]));
    return array;
  }

  JSValue raw_output_focused(JSContext* ctx, JSValueConst, int, JSValueConst*) {
    auto* host = self(ctx)->host;
    auto id = host->focused_output_id();
    if (!id)
      return JS_NULL;
    auto info = host->output(*id);
    if (!info)
      return JS_NULL;
    return output_to_js(ctx, *info);
  }

  JSValue
  raw_cursor_position(JSContext* ctx, JSValueConst, int, JSValueConst*) {
    auto info = self(ctx)->host->cursor();
    JSValue obj = JS_NewObject(ctx);
    JS_SetPropertyStr(ctx, obj, "x", JS_NewFloat64(ctx, info.x));
    JS_SetPropertyStr(ctx, obj, "y", JS_NewFloat64(ctx, info.y));
    return obj;
  }

  JSValue raw_cursor_visible(JSContext* ctx, JSValueConst, int, JSValueConst*) {
    return JS_NewBool(ctx, self(ctx)->host->cursor().visible);
  }

  JSValue raw_is_idle(JSContext* ctx, JSValueConst, int, JSValueConst*) {
    return JS_NewBool(ctx, self(ctx)->host->is_idle());
  }

  std::optional<double> finite_number(const Json& value) {
    if (!value.is_number())
      return std::nullopt;
    auto number = value.get<double>();
    if (!std::isfinite(number))
      return std::nullopt;
    return number;
  }

  EasingParam easing_arg(JSContext* ctx, JSValueConst value) {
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
    // Validate every element before extraction; invalid easing falls back to
    // linear instead of aborting on type mismatch.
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

  std::optional<Rect<int>> rect_arg(const Json& value) {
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

  void animation_fields_arg(
    JSContext* ctx,
    JSValueConst value,
    WindowAnimParams& anim
  ) {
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
      anim.from = rect_arg(*from);
    if (auto* from_opacity = member("from_opacity"))
      anim.from_opacity = finite_number(*from_opacity);
    if (auto* opacity = member("opacity"))
      anim.opacity = finite_number(*opacity);
    if (auto* rotation = member("rotation"))
      anim.rotation = finite_number(*rotation);
  }

  JSValue
  raw_window_close(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
    if (argc < 1)
      return JS_UNDEFINED;
    self(ctx)->host->close_window(arg_u64(ctx, argv[0]));
    return JS_UNDEFINED;
  }

  JSValue
  raw_window_focus(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
    if (argc < 1)
      return JS_UNDEFINED;
    self(ctx)->host->focus_window(arg_u64(ctx, argv[0]));
    return JS_UNDEFINED;
  }

  JSValue
  raw_window_move(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
    if (argc < 5)
      return JS_UNDEFINED;
    WindowAnimParams anim;
    anim.duration = arg_double(ctx, argv[3]);
    anim.easing = easing_arg(ctx, argv[4]);
    if (argc >= 6)
      animation_fields_arg(ctx, argv[5], anim);
    self(ctx)->host->move_window(
      arg_u64(ctx, argv[0]),
      arg_int(ctx, argv[1]),
      arg_int(ctx, argv[2]),
      anim
    );
    return JS_UNDEFINED;
  }

  JSValue raw_window_resize(
    JSContext* ctx,
    JSValueConst,
    int argc,
    JSValueConst* argv
  ) {
    if (argc < 5)
      return JS_UNDEFINED;
    WindowAnimParams anim;
    anim.duration = arg_double(ctx, argv[3]);
    anim.easing = easing_arg(ctx, argv[4]);
    if (argc >= 6)
      animation_fields_arg(ctx, argv[5], anim);
    self(ctx)->host->resize_window(
      arg_u64(ctx, argv[0]),
      arg_int(ctx, argv[1]),
      arg_int(ctx, argv[2]),
      anim
    );
    return JS_UNDEFINED;
  }

  JSValue raw_window_opacity(
    JSContext* ctx,
    JSValueConst,
    int argc,
    JSValueConst* argv
  ) {
    if (argc < 4)
      return JS_UNDEFINED;
    self(ctx)->host->set_window_opacity(
      arg_u64(ctx, argv[0]),
      arg_double(ctx, argv[1]),
      arg_double(ctx, argv[2]),
      easing_arg(ctx, argv[3])
    );
    return JS_UNDEFINED;
  }

  JSValue raw_window_set_rotation(
    JSContext* ctx,
    JSValueConst,
    int argc,
    JSValueConst* argv
  ) {
    if (argc < 4)
      return JS_UNDEFINED;
    self(ctx)->host->set_window_rotation(
      arg_u64(ctx, argv[0]),
      arg_double(ctx, argv[1]),
      arg_double(ctx, argv[2]),
      easing_arg(ctx, argv[3])
    );
    return JS_UNDEFINED;
  }

  JSValue raw_window_geometry(
    JSContext* ctx,
    JSValueConst,
    int argc,
    JSValueConst* argv
  ) {
    if (argc < 7)
      return JS_UNDEFINED;
    WindowAnimParams anim;
    anim.duration = arg_double(ctx, argv[5]);
    anim.easing = easing_arg(ctx, argv[6]);
    if (argc >= 8)
      animation_fields_arg(ctx, argv[7], anim);
    self(ctx)->host->set_window_geometry(
      arg_u64(ctx, argv[0]),
      arg_int(ctx, argv[1]),
      arg_int(ctx, argv[2]),
      arg_int(ctx, argv[3]),
      arg_int(ctx, argv[4]),
      anim
    );
    return JS_UNDEFINED;
  }

  JSValue raw_window_animate_close(
    JSContext* ctx,
    JSValueConst,
    int argc,
    JSValueConst* argv
  ) {
    if (argc < 7)
      return JS_UNDEFINED;
    WindowAnimParams anim;
    anim.duration = arg_double(ctx, argv[5]);
    anim.easing = easing_arg(ctx, argv[6]);
    if (argc >= 8)
      animation_fields_arg(ctx, argv[7], anim);
    self(ctx)->host->animate_window_close(
      arg_u64(ctx, argv[0]),
      arg_int(ctx, argv[1]),
      arg_int(ctx, argv[2]),
      arg_int(ctx, argv[3]),
      arg_int(ctx, argv[4]),
      anim
    );
    return JS_UNDEFINED;
  }

  JSValue raw_window_zindex(
    JSContext* ctx,
    JSValueConst,
    int argc,
    JSValueConst* argv
  ) {
    if (argc < 2)
      return JS_UNDEFINED;
    self(ctx)->host->set_window_z_index(
      arg_u64(ctx, argv[0]), arg_int(ctx, argv[1])
    );
    return JS_UNDEFINED;
  }

  JSValue raw_reload(JSContext* ctx, JSValueConst, int, JSValueConst*) {
    self(ctx)->host->reload();
    return JS_UNDEFINED;
  }

  JSValue
  raw_window_tags(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
    if (argc < 2)
      return JS_UNDEFINED;
    self(ctx)->host->set_window_tags(
      arg_u64(ctx, argv[0]), arg_string_array(ctx, argv[1])
    );
    return JS_UNDEFINED;
  }

  JSValue raw_window_fullscreen(
    JSContext* ctx,
    JSValueConst,
    int argc,
    JSValueConst* argv
  ) {
    if (argc < 2)
      return JS_UNDEFINED;
    self(ctx)->host->set_window_fullscreen(
      arg_u64(ctx, argv[0]), JS_ToBool(ctx, argv[1]) > 0
    );
    return JS_UNDEFINED;
  }

  JSValue raw_window_corner_radius(
    JSContext* ctx,
    JSValueConst,
    int argc,
    JSValueConst* argv
  ) {
    if (argc < 2)
      return JS_UNDEFINED;
    self(ctx)->host->set_window_corner_radius(
      arg_u64(ctx, argv[0]), static_cast<float>(arg_double(ctx, argv[1]))
    );
    return JS_UNDEFINED;
  }

  JSValue
  raw_output_tags(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
    if (argc < 2)
      return JS_UNDEFINED;
    self(ctx)->host->select_output_tags(
      arg_u64(ctx, argv[0]), arg_string_array(ctx, argv[1])
    );
    return JS_UNDEFINED;
  }

  JSValue raw_output_set_dpms(
    JSContext* ctx,
    JSValueConst,
    int argc,
    JSValueConst* argv
  ) {
    if (argc < 2)
      return JS_UNDEFINED;
    self(ctx)->host->set_output_dpms(
      arg_u64(ctx, argv[0]), JS_ToBool(ctx, argv[1]) > 0
    );
    return JS_UNDEFINED;
  }

  JSValue
  raw_spawn(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
    if (argc < 1)
      return JS_UNDEFINED;
    self(ctx)->host->spawn(arg_string_array(ctx, argv[0]));
    return JS_UNDEFINED;
  }

  JSValue
  raw_notify(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
    if (argc < 2)
      return JS_UNDEFINED;
    self(ctx)->host->notify(arg_string(ctx, argv[0]), arg_string(ctx, argv[1]));
    return JS_UNDEFINED;
  }

  JSValue raw_quit(JSContext* ctx, JSValueConst, int, JSValueConst*) {
    self(ctx)->host->quit();
    return JS_UNDEFINED;
  }

  JSValue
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

  JSValue raw_register_command(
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
    if (
      std::find(
        bridge->command_names->begin(), bridge->command_names->end(), name
      )
      == bridge->command_names->end()
    )
      bridge->command_names->push_back(std::move(name));
    return JS_UNDEFINED;
  }

  JSValue raw_unregister_command(
    JSContext* ctx,
    JSValueConst,
    int argc,
    JSValueConst* argv
  ) {
    if (argc < 1)
      return JS_UNDEFINED;
    auto name = arg_string(ctx, argv[0]);
    auto* bridge = self(ctx);
    std::erase(*bridge->command_names, name);
    return JS_UNDEFINED;
  }

  JSValue raw_replace_keybinds(
    JSContext* ctx,
    JSValueConst,
    int argc,
    JSValueConst* argv
  ) {
    if (argc < 1)
      return JS_UNDEFINED;
    auto text = arg_string(ctx, argv[0]);
    Json value;
    std::vector<KeybindSpec> keybinds;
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
        keybinds.push_back(std::move(spec));
      }
    }
    self(ctx)->host->replace_keybinds(keybinds);
    return JS_UNDEFINED;
  }

  std::optional<int> int_field(const Json& value, std::string_view key) {
    auto* object = value.get_if<Json::object_t>();
    if (!object)
      return {};
    auto it = object->find(key);
    if (it == object->end() || !it->second.is_number())
      return {};
    return static_cast<int>(std::lround(it->second.get<double>()));
  }

  std::optional<double> number_field(const Json& value, std::string_view key) {
    auto* object = value.get_if<Json::object_t>();
    if (!object)
      return {};
    auto it = object->find(key);
    if (it == object->end() || !it->second.is_number())
      return {};
    return it->second.get<double>();
  }

  std::optional<bool> bool_field(const Json& value, std::string_view key) {
    auto* object = value.get_if<Json::object_t>();
    if (!object)
      return {};
    auto it = object->find(key);
    if (it == object->end() || !it->second.is_boolean())
      return {};
    return it->second.get<bool>();
  }

  std::string string_field(const Json& value, std::string_view key) {
    auto* object = value.get_if<Json::object_t>();
    if (!object)
      return {};
    auto it = object->find(key);
    if (it == object->end() || !it->second.is_string())
      return {};
    return it->second.get<std::string>();
  }

  bool parse_config(JSContext* ctx, JSValueConst value, Json& parsed) {
    auto json =
      JsValue(ctx, JS_JSONStringify(ctx, value, JS_UNDEFINED, JS_UNDEFINED));
    if (
      json.is_exception() || glz::read_json(parsed, js_string(ctx, json.get()))
    )
      return false;
    return true;
  }

  JSValue raw_validate_keybind(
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

  JSValue raw_window_border_color(
    JSContext* ctx,
    JSValueConst,
    int argc,
    JSValueConst* argv
  ) {
    if (argc < 2)
      return JS_UNDEFINED;
    self(ctx)->host->set_window_border_color(
      arg_u64(ctx, argv[0]), arg_string(ctx, argv[1])
    );
    return JS_UNDEFINED;
  }

  JSValue raw_window_begin_move(
    JSContext* ctx,
    JSValueConst,
    int argc,
    JSValueConst* argv
  ) {
    if (argc < 1)
      return JS_UNDEFINED;
    self(ctx)->host->begin_window_move(arg_u64(ctx, argv[0]));
    return JS_UNDEFINED;
  }

  JSValue raw_window_begin_resize(
    JSContext* ctx,
    JSValueConst,
    int argc,
    JSValueConst* argv
  ) {
    if (argc < 1)
      return JS_UNDEFINED;
    self(ctx)->host->begin_window_resize(arg_u64(ctx, argv[0]));
    return JS_UNDEFINED;
  }

  JSValue raw_input_set_keyboard(
    JSContext* ctx,
    JSValueConst,
    int argc,
    JSValueConst* argv
  ) {
    if (argc < 1)
      return JS_UNDEFINED;
    Json value;
    KeyboardConfig config;
    if (parse_config(ctx, argv[0], value)) {
      config.repeat_rate = int_field(value, "repeat_rate");
      config.repeat_delay = int_field(value, "repeat_delay");
      config.layout = string_field(value, "layout");
      config.variant = string_field(value, "variant");
      config.options = string_field(value, "options");
    }
    self(ctx)->host->set_keyboard_config(config);
    return JS_UNDEFINED;
  }

  JSValue raw_input_set_pointer(
    JSContext* ctx,
    JSValueConst,
    int argc,
    JSValueConst* argv
  ) {
    if (argc < 1)
      return JS_UNDEFINED;
    Json value;
    PointerConfig config;
    if (parse_config(ctx, argv[0], value)) {
      config.accel_speed = number_field(value, "accel_speed");
      config.accel_profile = string_field(value, "accel_profile");
      config.natural_scroll = bool_field(value, "natural_scroll");
    }
    self(ctx)->host->set_pointer_config(config);
    return JS_UNDEFINED;
  }

  JSValue raw_input_set_touchpad(
    JSContext* ctx,
    JSValueConst,
    int argc,
    JSValueConst* argv
  ) {
    if (argc < 1)
      return JS_UNDEFINED;
    Json value;
    TouchpadConfig config;
    if (parse_config(ctx, argv[0], value)) {
      config.tap_to_click = bool_field(value, "tap_to_click");
      config.natural_scroll = bool_field(value, "natural_scroll");
      config.disable_while_typing = bool_field(value, "disable_while_typing");
      config.accel_speed = number_field(value, "accel_speed");
    }
    self(ctx)->host->set_touchpad_config(config);
    return JS_UNDEFINED;
  }

  JSValue raw_cursor_set_theme(
    JSContext* ctx,
    JSValueConst,
    int argc,
    JSValueConst* argv
  ) {
    if (argc < 2)
      return JS_UNDEFINED;
    self(ctx)->host->set_cursor_theme(
      arg_string(ctx, argv[0]), arg_double(ctx, argv[1])
    );
    return JS_UNDEFINED;
  }

  JSValue raw_cursor_set_shape(
    JSContext* ctx,
    JSValueConst,
    int argc,
    JSValueConst* argv
  ) {
    if (argc < 1)
      return JS_UNDEFINED;
    self(ctx)->host->set_cursor_shape(arg_string(ctx, argv[0]));
    return JS_UNDEFINED;
  }

  JSValue raw_cursor_set_visible(
    JSContext* ctx,
    JSValueConst,
    int argc,
    JSValueConst* argv
  ) {
    if (argc < 1)
      return JS_UNDEFINED;
    self(ctx)->host->set_cursor_visible(JS_ToBool(ctx, argv[0]) > 0);
    return JS_UNDEFINED;
  }

  JSValue
  raw_env_set(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
    if (argc < 2)
      return JS_UNDEFINED;
    auto name = arg_string(ctx, argv[0]);
    auto value = arg_string(ctx, argv[1]);
    auto* bridge = self(ctx);
    if (
      bridge && bridge->env_overlay && !name.empty()
      && name.find('=') == std::string::npos
    ) {
      (*bridge->env_overlay)[name] = value;
    }
    bridge->host->set_env(name, value);
    return JS_UNDEFINED;
  }

  JSValue raw_env_unset(
    JSContext* ctx,
    JSValueConst,
    int argc,
    JSValueConst* argv
  ) {
    if (argc < 1)
      return JS_UNDEFINED;
    auto name = arg_string(ctx, argv[0]);
    auto* bridge = self(ctx);
    if (bridge && bridge->env_overlay)
      (*bridge->env_overlay)[name] = std::nullopt;
    bridge->host->unset_env(name);
    return JS_UNDEFINED;
  }

  JSValue
  raw_env_get(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
    if (argc < 1)
      return JS_UNDEFINED;
    auto name = arg_string(ctx, argv[0]);
    auto* bridge = self(ctx);
    if (bridge && bridge->env_overlay) {
      auto it = bridge->env_overlay->find(name);
      if (it != bridge->env_overlay->end()) {
        if (!it->second)
          return JS_UNDEFINED;
        return JS_NewStringLen(ctx, it->second->data(), it->second->size());
      }
    }
    const char* value = std::getenv(name.c_str());
    if (!value)
      return JS_UNDEFINED;
    return JS_NewString(ctx, value);
  }

  JSValue raw_idle_set_inhibitor(
    JSContext* ctx,
    JSValueConst,
    int argc,
    JSValueConst* argv
  ) {
    if (argc < 1)
      return JS_UNDEFINED;
    self(ctx)->host->set_idle_inhibitor(JS_ToBool(ctx, argv[0]) > 0);
    return JS_UNDEFINED;
  }

  JSValue
  raw_idle_notify_activity(JSContext* ctx, JSValueConst, int, JSValueConst*) {
    self(ctx)->host->notify_idle_activity();
    return JS_UNDEFINED;
  }

  JSValue raw_idle_add_timeout(
    JSContext* ctx,
    JSValueConst,
    int argc,
    JSValueConst* argv
  ) {
    if (argc < 2)
      return JS_UNDEFINED;
    self(ctx)->host->add_idle_timeout(
      arg_string(ctx, argv[0]), static_cast<int64_t>(arg_double(ctx, argv[1]))
    );
    return JS_UNDEFINED;
  }

  JSValue raw_idle_remove_timeout(
    JSContext* ctx,
    JSValueConst,
    int argc,
    JSValueConst* argv
  ) {
    if (argc < 1)
      return JS_UNDEFINED;
    self(ctx)->host->remove_idle_timeout(arg_string(ctx, argv[0]));
    return JS_UNDEFINED;
  }

  JSValue
  raw_idle_clear_timeouts(JSContext* ctx, JSValueConst, int, JSValueConst*) {
    self(ctx)->host->clear_idle_timeouts();
    return JS_UNDEFINED;
  }

  JSValue raw_subscribe_event(
    JSContext* ctx,
    JSValueConst,
    int argc,
    JSValueConst* argv
  ) {
    if (argc < 1)
      return JS_UNDEFINED;
    auto* bridge = self(ctx);
    (*bridge->subscriptions)[arg_string(ctx, argv[0])]++;
    return JS_UNDEFINED;
  }

  JSValue raw_unsubscribe_event(
    JSContext* ctx,
    JSValueConst,
    int argc,
    JSValueConst* argv
  ) {
    if (argc < 1)
      return JS_UNDEFINED;
    auto* bridge = self(ctx);
    auto it = bridge->subscriptions->find(arg_string(ctx, argv[0]));
    if (it == bridge->subscriptions->end())
      return JS_UNDEFINED;
    if (--it->second <= 0)
      bridge->subscriptions->erase(it);
    return JS_UNDEFINED;
  }

  JSValue add_timer(JSContext* ctx, int argc, JSValueConst* argv, bool repeat) {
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
    if (bridge->on_timers_changed)
      bridge->on_timers_changed();
    return JS_NewInt64(ctx, id);
  }

  JSValue
  raw_set_timeout(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
    return add_timer(ctx, argc, argv, false);
  }

  JSValue
  raw_set_interval(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
    return add_timer(ctx, argc, argv, true);
  }

  JSValue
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
      if (bridge->on_timers_changed)
        bridge->on_timers_changed();
    }
    return JS_UNDEFINED;
  }

} // namespace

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
  add("windowGet", &raw_window_get, 1);
  add("windowAll", &raw_window_all, 0);
  add("windowFocused", &raw_window_focused, 0);
  add("outputGet", &raw_output_get, 1);
  add("outputAll", &raw_output_all, 0);
  add("outputFocused", &raw_output_focused, 0);
  add("cursorPosition", &raw_cursor_position, 0);
  add("cursorVisible", &raw_cursor_visible, 0);
  add("isIdle", &raw_is_idle, 0);

  add("windowClose", &raw_window_close, 1);
  add("windowFocus", &raw_window_focus, 1);
  add("windowMove", &raw_window_move, 5);
  add("windowResize", &raw_window_resize, 5);
  add("windowSetOpacity", &raw_window_opacity, 4);
  add("windowSetRotation", &raw_window_set_rotation, 4);
  add("windowSetGeometry", &raw_window_geometry, 7);
  add("windowAnimateClose", &raw_window_animate_close, 7);
  add("windowSetZIndex", &raw_window_zindex, 2);
  add("windowSetTags", &raw_window_tags, 2);
  add("windowSetFullscreen", &raw_window_fullscreen, 2);
  add("windowSetCornerRadius", &raw_window_corner_radius, 2);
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
