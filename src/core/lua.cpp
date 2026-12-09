#include "core/lua.hpp"
#include "api.hpp"
#include "core/log.hpp"
#include "util/string.hpp"
#include <filesystem>
#include <format>
#include <memory>
#include <sol/forward.hpp>
#include <sol/property.hpp>
#include <sol/state_handling.hpp>
#include <string>
#include "internal/wlr_headers.hpp"

namespace ura {

std::unique_ptr<Lua> Lua::init() {
  auto lua = std::make_unique<Lua>();
  lua->state.open_libraries(
    sol::lib::base,
    sol::lib::os,
    sol::lib::package,
    sol::lib::bit32,
    sol::lib::coroutine,
    sol::lib::count,
    sol::lib::debug,
    sol::lib::ffi,
    sol::lib::io,
    sol::lib::jit,
    sol::lib::math,
    sol::lib::string,
    sol::lib::table,
    sol::lib::utf8
  );
  lua->ura = lua->state.create_named_table("ura");

#define LUAAPI(name, f) flexible::set(lua->ura, name, f)

  // api
  LUAAPI("api.terminate", api::core::terminate);
  LUAAPI("api.spawn", api::core::spawn);
  LUAAPI("api.notify_idle_activity", api::core::notify_idle_activity);
  LUAAPI("api.set_idle_inhibitor", api::core::set_idle_inhibitor);
  LUAAPI("api.add_idle_timeout", api::core::add_idle_timeout);
  LUAAPI("api.remove_idle_timeout", api::core::remove_idle_timeout);
  LUAAPI("api.clear_idle_timeouts", api::core::clear_idle_timeouts);
  LUAAPI("api.is_idle", api::core::is_idle);
  LUAAPI("api.notify", api::core::notify);
  LUAAPI("api.set_timeout", api::core::set_timeout);
  LUAAPI("api.clear_timeout", api::core::clear_timeout);
  LUAAPI("api.set_interval", api::core::set_interval);
  LUAAPI("api.clear_interval", api::core::clear_interval);
  // window
  LUAAPI("api.focus_window", api::core::focus_window);
  LUAAPI("api.close_window", api::core::close_window);
  LUAAPI("api.get_current_window", api::core::get_current_window);
  LUAAPI("api.activate_window", api::core::activate_window);
  LUAAPI("api.set_window_z_index", api::core::set_window_z_index);
  LUAAPI("api.get_window_z_index", api::core::get_window_z_index);
  LUAAPI("api.move_window", api::core::move_window);
  LUAAPI("api.animate_window_move", api::core::animate_window_move);
  LUAAPI("api.resize_window", api::core::resize_window);
  LUAAPI("api.animate_window_resize", api::core::animate_window_resize);
  LUAAPI("api.animate_window_rotation", api::core::animate_window_rotation);
  LUAAPI("api.get_window_rotation", api::core::get_window_rotation);
  LUAAPI("api.animate_window_opacity", api::core::animate_window_opacity);
  LUAAPI("api.animate_window_open", api::core::animate_window_open);
  LUAAPI("api.animate_window_close", api::core::animate_window_close);
  LUAAPI("api.get_window_app_id", api::core::get_window_app_id);
  LUAAPI("api.get_window_title", api::core::get_window_title);
  LUAAPI("api.get_window_pid", api::core::get_window_pid);
  LUAAPI("api.get_window_icon_name", api::core::get_window_icon_name);
  LUAAPI("api.get_window_icon", api::core::get_window_icon);
  LUAAPI("api.set_window_fullscreen", api::core::set_window_fullscreen);
  LUAAPI("api.is_window_fullscreen", api::core::is_window_fullscreen);
  LUAAPI(
    "api.is_window_fullscreen_requested",
    api::core::is_window_fullscreen_requested
  );
  LUAAPI("api.set_window_resizing", api::core::set_window_resizing);
  LUAAPI("api.is_window_resizing", api::core::is_window_resizing);
  LUAAPI("api.set_window_maximized", api::core::set_window_maximized);
  LUAAPI("api.is_window_maximized", api::core::is_window_maximized);
  LUAAPI(
    "api.is_window_maximized_requested",
    api::core::is_window_maximized_requested
  );
  LUAAPI("api.get_window_geometry", api::core::get_window_geometry);
  LUAAPI(
    "api.get_window_visual_geometry",
    api::core::get_window_visual_geometry
  );
  LUAAPI("api.get_window_output", api::core::get_window_output);
  LUAAPI("api.set_window_tags", api::core::set_window_tags);
  LUAAPI("api.get_window_tags", api::core::get_window_tags);
  LUAAPI("api.get_all_windows", api::core::get_all_windows);
  LUAAPI("api.is_window_mapped", api::core::is_window_mapped);
  LUAAPI("api.is_window_focused", api::core::is_window_focused);
  LUAAPI("api.get_window_lru", api::core::get_window_lru);
  LUAAPI("api.get_window_opacity", api::core::get_window_opacity);
  LUAAPI("api.set_window_opacity", api::core::set_window_opacity);
  LUAAPI("api.define_effect", api::core::define_effect);
  LUAAPI(
    "api.set_window_effect_instance",
    api::core::set_window_effect_instance
  );
  LUAAPI("api.find_effect", api::core::find_effect);
  LUAAPI("api.define_texture", api::core::define_texture);
  LUAAPI("api.find_texture", api::core::find_texture);
  LUAAPI("api.undefine_texture", api::core::undefine_texture);
  LUAAPI("api.undefine_effect", api::core::undefine_effect);
  LUAAPI("api.clear_effects", api::core::clear_effects);
  LUAAPI("api.migrate_effects", api::core::migrate_effects);
  LUAAPI(
    "api.animate_window_effect_uniform",
    api::core::animate_window_effect_uniform
  );
  LUAAPI("api.clear_window_effect", api::core::clear_window_effect);
  LUAAPI("api.get_window_border_color", api::core::get_window_border_color);
  LUAAPI("api.set_window_border_color", api::core::set_window_border_color);
  // input
  LUAAPI("api.set_keyboard_repeat", api::core::set_keyboard_repeat);
  LUAAPI("api.set_cursor_theme", api::core::set_cursor_theme);
  LUAAPI("api.set_cursor_visible", api::core::set_cursor_visible);
  LUAAPI("api.get_cursor_visible", api::core::is_cursor_visible);
  LUAAPI("api.set_cursor_shape", api::core::set_cursor_shape);
  LUAAPI("api.get_cursor_pos", api::core::get_cursor_pos);
  // output
  LUAAPI("api.get_current_output", api::core::get_current_output);
  LUAAPI("api.get_output", api::core::get_output);
  LUAAPI("api.get_all_outputs", api::core::get_all_outputs);
  LUAAPI("api.get_output_name", api::core::get_output_name);
  LUAAPI("api.set_output_tags", api::core::set_output_tags);
  LUAAPI("api.set_output_dpms", api::core::set_output_dpms);
  LUAAPI("api.get_tag", api::core::get_tag);
  LUAAPI("api.get_tags", api::core::get_tags);
  LUAAPI("api.get_namespaces", api::core::get_namespaces);
  LUAAPI("api.get_active_tag", api::core::get_active_tag);
  LUAAPI("api.get_current_tag", api::core::get_current_tag);
  LUAAPI("api.set_current_tag", api::core::set_current_tag);
  LUAAPI("api.shift_tag_index", api::core::shift_tag_index);
  LUAAPI("api.set_tag_index", api::core::set_tag_index);
  LUAAPI("api.shift_window_tag_index", api::core::shift_window_tag_index);
  LUAAPI("api.switch_tag_namespace", api::core::switch_tag_namespace);
  LUAAPI("api.get_output_tags", api::core::get_output_tags);
  LUAAPI(
    "api.get_output_logical_geometry",
    api::core::get_output_logical_geometry
  );
  LUAAPI(
    "api.get_output_usable_geometry",
    api::core::get_output_usable_geometry
  );
  LUAAPI("api.get_output_scale", api::core::get_output_scale);
  // fn
  LUAAPI("api.set_env", api::core::set_env);
  LUAAPI("api.unset_env", api::core::unset_env);
  LUAAPI("api.append_package_path", api::core::append_package_path);
  LUAAPI("api.prepend_package_path", api::core::prepend_package_path);
  LUAAPI("api.expanduser", api::core::expanduser);
  LUAAPI("api.expandvars", api::core::expandvars);
  LUAAPI("api.expand", api::core::expand);
  LUAAPI("api.to_json", api::core::to_json);
  LUAAPI("api.parse_json", api::core::parse_json);
  // userdata
  LUAAPI("api.set_userdata", api::core::set_userdata);
  LUAAPI("api.get_userdata", api::core::get_userdata);
  // util
  LUAAPI("api.get_keybinding_id", api::core::get_keybinding_id);
  LUAAPI("api.time_since_epoch", api::core::time_since_epoch);
  // override
  lua->state.set("print", api::lua::print);

  return lua;
}

Status Lua::load_runtime() {
  api::core::prepend_package_path("/usr/share/ura/runtime/lua/?/init.lua");
  api::core::prepend_package_path("/usr/share/ura/runtime/lua/?.lua");
#ifdef URA_RUNTIME_LUA_DIR
  // Prefer the source tree during development; installed builds fall back to
  // /usr/share when this path no longer exists.
  api::core::prepend_package_path(
    std::string(URA_RUNTIME_LUA_DIR) + "/?/init.lua"
  );
  api::core::prepend_package_path(std::string(URA_RUNTIME_LUA_DIR) + "/?.lua");
#endif
  auto result = this->execute("require('ura')");
  if (!result)
    return std::unexpected(result.error());
  return Ok();
}

StatusOr<std::string> Lua::execute(std::string_view script) {
  this->lua_stdout.clear();
  auto result = this->state.safe_script(script, sol::script_pass_on_error);
  if (result.valid())
    return std::string(util::strip_ascii_whitespace(this->lua_stdout));
  sol::error err = result;
  return ScriptError(err.what());
}

StatusOr<std::string> Lua::execute_file(std::string_view p) {
  this->lua_stdout.clear();
  auto path = std::filesystem::path(p);
  if (!std::filesystem::is_regular_file(path))
    return ScriptError(
      std::format("[ura] path not exists or invalid: {}", path.string())
    );
  auto result = this->state.safe_script_file(path, sol::script_pass_on_error);
  if (result.valid())
    return std::string(util::strip_ascii_whitespace(this->lua_stdout));
  sol::error err = result;
  return ScriptError(std::string(path) + ": " + std::string(err.what()));
}

// return true if success
bool Lua::emit_keybinding(uint64_t id) {
  auto f = this->ura.traverse_get<std::optional<sol::protected_function>>(
    "keymap",
    "_keymaps",
    id
  );
  if (f) {
    auto result = f.value()();
    if (!result.valid()) {
      sol::error err = result;
      log::error("[lua] {}", err.what());
    }
    return true;
  }
  return false;
}

bool Lua::contains_keybinding(uint64_t id) {
  return this->ura
    .traverse_get<std::optional<sol::protected_function>>(
      "keymap",
      "_keymaps",
      id
    )
    .has_value();
}

void Lua::emit_hook(std::string name, flexible::object args) {
  auto f = this->ura.traverse_get<std::optional<sol::protected_function>>(
    "hook",
    "_hooks",
    name
  );
  if (f) {
    auto result = f.value()(args);
    if (!result.valid()) {
      sol::error err = result;
      log::error("[lua] {}", err.what());
    }
  }
}

void Lua::set_option(std::string_view key, flexible::object value) {
  auto opt = this->ura["opt"].get<std::optional<sol::table>>();
  if (opt) {
    opt.value().set(key, value);
  }
}

} // namespace ura
