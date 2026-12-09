#pragma once

#include <memory>

#include "core/lua.hpp"
#include "core/world_context.hpp"

namespace ura {

struct LuaState {
  std::unique_ptr<Lua> lua;
};

inline LuaState& lua_state() {
  return resource<LuaState>();
}

} // namespace ura
