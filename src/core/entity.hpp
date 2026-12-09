#pragma once

#include <cstdint>
#include <limits>
#include <optional>
#include <string_view>

#include <entt/entt.hpp>

#include "core/world_context.hpp"
#include "util/flexible.hpp"

namespace ura {

struct LuaUserdata {
  flexible::object value;
};

uint64_t to_id(entt::entity entity);
entt::entity from_id(uint64_t id);

// Generic entity with the Lua userdata bridge component.
entt::entity spawn_lua_entity(hierro::World& world);
void destroy_entity(hierro::World& world, entt::entity entity);

flexible::object lua_userdata(hierro::World& world, uint64_t id);
void set_lua_userdata(
  hierro::World& world,
  uint64_t id,
  flexible::object value
);

template<typename T>
std::optional<T>
get_lua_userdata(hierro::World& world, uint64_t id, std::string_view name) {
  auto entity = from_id(id);
  if (entity == entt::null || !world.registry().valid(entity))
    return {};
  auto* data = world.registry().try_get<LuaUserdata>(entity);
  if (!data || !data->value.is<sol::table>())
    return {};
  return data->value.as<sol::table>().get<std::optional<T>>(name);
}

// wlroots role objects store only this tagged entity pointer in their data
// field. The +1 encoding makes entt::entity 0 distinguishable from nullptr.
inline void* entity_to_userdata(entt::entity entity) {
  if (entity == entt::null)
    return nullptr;
  auto value = static_cast<uintptr_t>(entt::to_integral(entity)) + 1;
  return reinterpret_cast<void*>(value);
}

inline entt::entity entity_from_userdata(void* data) {
  if (!data)
    return entt::null;
  auto value = reinterpret_cast<uintptr_t>(data);
  return static_cast<entt::entity>(value - 1);
}

} // namespace ura
