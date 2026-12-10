#pragma once
#include "core/entity.hpp"

#include <sol/forward.hpp>
#include <sol/sol.hpp>
#include "core/app.hpp"
#include "util/flexible.hpp"

namespace ura {

class LuaPlugin final: public hierro::Plugin {
public:
  std::string_view name() const override;
  hierro::Status build(hierro::App& app) override;
  std::vector<hierro::PluginId> requires_plugins() const override;
};

class Lua {
public:
  sol::state state;
  sol::table ura;
  std::string lua_stdout;

  static std::unique_ptr<Lua> init();
  Status load_runtime();
  StatusOr<std::string> execute(std::string_view script);
  StatusOr<std::string> execute_file(std::string_view path);

  template<typename T>
  std::optional<T> emit_hook(std::string name, flexible::object args) {
    auto f = this->ura.traverse_get<std::optional<sol::protected_function>>(
      "hook",
      "_hooks",
      name
    );
    if (f) {
      auto ret = f.value()(args);
      if (!ret.valid())
        return {};
      auto obj = ret.get<flexible::object>();
      if (obj.is<T>())
        return obj.as<T>();
      return {};
    }
    return {};
  }

  void emit_hook(std::string name, flexible::object args);
  bool emit_keybinding(uint64_t id);
  bool contains_keybinding(uint64_t id);
  void set_option(std::string_view key, flexible::object value);

  template<typename T>
  std::optional<T> get_option(std::string_view key) {
    return this->ura["opt"][key].get<std::optional<T>>();
  }
};

} // namespace ura

namespace ura {

struct LuaState {
  std::unique_ptr<Lua> lua;
};

inline LuaState& lua_state() {
  return application_world().resource<LuaState>();
}

} // namespace ura
