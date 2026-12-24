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
#include <quickjs.h>
#include "scene/components.hpp"
#include "script/host.hpp"
#include "script/js_value.hpp"
#include "util/keybinding.hpp"

namespace ura::script {

namespace {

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

  std::optional<double> opt_finite_number(JSContext* ctx, JSValueConst value) {
    if (!JS_IsNumber(value))
      return std::nullopt;
    double number = 0.0;
    if (JS_ToFloat64(ctx, &number, value) < 0 || !std::isfinite(number))
      return std::nullopt;
    return number;
  }

  std::optional<double> prop_number(
    JSContext* ctx,
    JSValueConst obj,
    const char* key
  ) {
    auto prop = JsValue(ctx, JS_GetPropertyStr(ctx, obj, key));
    return opt_finite_number(ctx, prop.get());
  }

  std::optional<int>
  prop_int(JSContext* ctx, JSValueConst obj, const char* key) {
    auto number = prop_number(ctx, obj, key);
    if (!number)
      return std::nullopt;
    double clamped = std::clamp(
      *number, static_cast<double>(INT_MIN), static_cast<double>(INT_MAX)
    );
    return static_cast<int>(std::lround(clamped));
  }

  std::optional<bool>
  prop_bool(JSContext* ctx, JSValueConst obj, const char* key) {
    auto prop = JsValue(ctx, JS_GetPropertyStr(ctx, obj, key));
    if (!JS_IsBool(prop.get()))
      return std::nullopt;
    return JS_ToBool(ctx, prop.get()) > 0;
  }

  std::string prop_string(JSContext* ctx, JSValueConst obj, const char* key) {
    auto prop = JsValue(ctx, JS_GetPropertyStr(ctx, obj, key));
    if (!JS_IsString(prop.get()))
      return {};
    return js_string(ctx, prop.get());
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

  EasingParam easing_arg(JSContext* ctx, JSValueConst value) {
    if (!JS_IsArray(value))
      return std::monostate {};
    auto len_val = JsValue(ctx, JS_GetPropertyStr(ctx, value, "length"));
    uint32_t length = 0;
    if (JS_ToUint32(ctx, &length, len_val.get()) < 0 || length == 0)
      return std::monostate {};
    if (length == 4) {
      std::array<float, 4> bezier {};
      for (uint32_t i = 0; i < 4; ++i) {
        auto item = JsValue(ctx, JS_GetPropertyUint32(ctx, value, i));
        auto number = opt_finite_number(ctx, item.get());
        if (!number)
          return std::monostate {};
        bezier[i] = static_cast<float>(*number);
      }
      return bezier;
    }
    std::vector<float> samples;
    samples.reserve(length);
    for (uint32_t i = 0; i < length; ++i) {
      auto item = JsValue(ctx, JS_GetPropertyUint32(ctx, value, i));
      auto number = opt_finite_number(ctx, item.get());
      if (!number)
        return std::monostate {};
      samples.push_back(static_cast<float>(*number));
    }
    return samples;
  }

  std::optional<Rect<int>> rect_arg(JSContext* ctx, JSValueConst value) {
    if (!JS_IsObject(value) || JS_IsNull(value))
      return std::nullopt;
    auto x = prop_int(ctx, value, "x");
    auto y = prop_int(ctx, value, "y");
    auto width = prop_int(ctx, value, "width");
    auto height = prop_int(ctx, value, "height");
    if (!x || !y || !width || !height)
      return std::nullopt;
    return Rect<int> { *x, *y, std::max(0, *width), std::max(0, *height) };
  }

  void animation_fields_arg(
    JSContext* ctx,
    JSValueConst value,
    WindowAnimParams& anim
  ) {
    if (!JS_IsObject(value) || JS_IsNull(value))
      return;
    auto from = JsValue(ctx, JS_GetPropertyStr(ctx, value, "from"));
    if (JS_IsObject(from.get()) && !JS_IsNull(from.get()))
      anim.from = rect_arg(ctx, from.get());
    anim.from_opacity = prop_number(ctx, value, "from_opacity");
    anim.opacity = prop_number(ctx, value, "opacity");
    anim.rotation = prop_number(ctx, value, "rotation");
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

  JSValue raw_window_swap_order(
    JSContext* ctx,
    JSValueConst,
    int argc,
    JSValueConst* argv
  ) {
    if (argc < 2)
      return JS_FALSE;
    return JS_NewBool(
      ctx,
      self(ctx)->host->swap_window_order(
        arg_u64(ctx, argv[0]), arg_u64(ctx, argv[1])
      )
    );
  }

  JSValue raw_window_move_before(
    JSContext* ctx,
    JSValueConst,
    int argc,
    JSValueConst* argv
  ) {
    if (argc < 2)
      return JS_FALSE;
    return JS_NewBool(
      ctx,
      self(ctx)->host->move_window_before(
        arg_u64(ctx, argv[0]), arg_u64(ctx, argv[1])
      )
    );
  }

  JSValue raw_window_apply_layout_batch(
    JSContext* ctx,
    JSValueConst,
    int argc,
    JSValueConst* argv
  ) {
    if (argc < 1 || !JS_IsArray(argv[0]))
      return JS_UNDEFINED;
    auto len_val = JsValue(ctx, JS_GetPropertyStr(ctx, argv[0], "length"));
    uint32_t length = 0;
    if (JS_ToUint32(ctx, &length, len_val.get()) < 0)
      return JS_UNDEFINED;
    std::vector<LayoutPlacement> placements;
    placements.reserve(length);
    for (uint32_t i = 0; i < length; ++i) {
      auto item = JsValue(ctx, JS_GetPropertyUint32(ctx, argv[0], i));
      if (!JS_IsArray(item.get()))
        continue;
      auto field = [&](uint32_t index) {
        return JsValue(ctx, JS_GetPropertyUint32(ctx, item.get(), index));
      };
      auto id_value = field(0);
      auto x = field(1);
      auto y = field(2);
      auto width = field(3);
      auto height = field(4);
      LayoutPlacement placement;
      placement.id = arg_u64(ctx, id_value.get());
      placement.rect = Rect<int> {
        .x = arg_int(ctx, x.get()),
        .y = arg_int(ctx, y.get()),
        .width = std::max(0, arg_int(ctx, width.get())),
        .height = std::max(0, arg_int(ctx, height.get())),
      };
      auto duration = field(5);
      if (
        !JS_IsNull(duration.get()) && !JS_IsUndefined(duration.get())
      ) {
        WindowAnimParams anim;
        anim.duration = arg_double(ctx, duration.get());
        auto easing = field(6);
        anim.easing = easing_arg(ctx, easing.get());
        auto extras = field(7);
        animation_fields_arg(ctx, extras.get(), anim);
        placement.anim = anim;
      }
      placements.push_back(placement);
    }
    self(ctx)->host->apply_layout_batch(placements);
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

  JSValue raw_output_set_default_tags(
    JSContext* ctx,
    JSValueConst,
    int argc,
    JSValueConst* argv
  ) {
    if (argc < 1)
      return JS_UNDEFINED;
    self(ctx)->host->set_default_output_tags(arg_string_array(ctx, argv[0]));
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
      std::ranges::find(*bridge->command_names, name)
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
    if (name.starts_with("__ura_"))
      return JS_UNDEFINED;
    std::erase(*self(ctx)->command_names, name);
    return JS_UNDEFINED;
  }

  JSValue raw_replace_keybinds(
    JSContext* ctx,
    JSValueConst,
    int argc,
    JSValueConst* argv
  ) {
    if (argc < 1 || !JS_IsArray(argv[0]))
      return JS_UNDEFINED;
    auto len_val = JsValue(ctx, JS_GetPropertyStr(ctx, argv[0], "length"));
    uint32_t length = 0;
    if (JS_ToUint32(ctx, &length, len_val.get()) < 0)
      return JS_UNDEFINED;
    std::vector<KeybindSpec> keybinds;
    keybinds.reserve(length);
    for (uint32_t i = 0; i < length; ++i) {
      auto item = JsValue(ctx, JS_GetPropertyUint32(ctx, argv[0], i));
      if (!JS_IsObject(item.get()) || JS_IsNull(item.get()))
        continue;
      KeybindSpec spec;
      spec.mods = prop_string(ctx, item.get(), "mods");
      spec.key = prop_string(ctx, item.get(), "key");
      spec.command = prop_string(ctx, item.get(), "command");
      spec.repeat = prop_bool(ctx, item.get(), "repeat").value_or(false);
      spec.locked = prop_bool(ctx, item.get(), "locked").value_or(false);
      spec.release = prop_bool(ctx, item.get(), "release").value_or(false);
      keybinds.push_back(std::move(spec));
    }
    self(ctx)->host->replace_keybinds(keybinds);
    return JS_UNDEFINED;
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
    KeyboardConfig config;
    if (JS_IsObject(argv[0]) && !JS_IsNull(argv[0])) {
      config.repeat_rate = prop_int(ctx, argv[0], "repeat_rate");
      config.repeat_delay = prop_int(ctx, argv[0], "repeat_delay");
      config.layout = prop_string(ctx, argv[0], "layout");
      config.variant = prop_string(ctx, argv[0], "variant");
      config.options = prop_string(ctx, argv[0], "options");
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
    PointerConfig config;
    if (JS_IsObject(argv[0]) && !JS_IsNull(argv[0])) {
      config.accel_speed = prop_number(ctx, argv[0], "accel_speed");
      config.accel_profile = prop_string(ctx, argv[0], "accel_profile");
      config.natural_scroll = prop_bool(ctx, argv[0], "natural_scroll");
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
    TouchpadConfig config;
    if (JS_IsObject(argv[0]) && !JS_IsNull(argv[0])) {
      config.tap_to_click = prop_bool(ctx, argv[0], "tap_to_click");
      config.natural_scroll = prop_bool(ctx, argv[0], "natural_scroll");
      config.disable_while_typing =
        prop_bool(ctx, argv[0], "disable_while_typing");
      config.accel_speed = prop_number(ctx, argv[0], "accel_speed");
    }
    self(ctx)->host->set_touchpad_config(config);
    return JS_UNDEFINED;
  }

  JSValue raw_input_set_focus(
    JSContext* ctx,
    JSValueConst,
    int argc,
    JSValueConst* argv
  ) {
    if (argc < 1)
      return JS_UNDEFINED;
    FocusConfig config;
    if (JS_IsObject(argv[0]) && !JS_IsNull(argv[0])) {
      config.follow_mouse = prop_bool(ctx, argv[0], "follow_mouse");
      config.unfocus_on_leave = prop_bool(ctx, argv[0], "unfocus_on_leave");
      config.delay = prop_int(ctx, argv[0], "delay");
    }
    self(ctx)->host->set_focus_config(config);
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
  add("windowSwapOrder", &raw_window_swap_order, 2);
  add("windowMoveBefore", &raw_window_move_before, 2);
  add("windowApplyLayoutBatch", &raw_window_apply_layout_batch, 1);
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
  add("inputSetFocus", &raw_input_set_focus, 1);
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
  add("outputSetDefaultTags", &raw_output_set_default_tags, 1);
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
