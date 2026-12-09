#include "core/entity.hpp"

namespace ura {

uint64_t to_id(entt::entity entity) {
  if (entity == entt::null)
    return 0;
  return static_cast<uint64_t>(entt::to_integral(entity)) + 1;
}

entt::entity from_id(uint64_t id) {
  if (id == 0)
    return entt::null;
  auto raw = id - 1;
  if (raw > std::numeric_limits<entt::id_type>::max())
    return entt::null;
  return static_cast<entt::entity>(raw);
}

entt::entity spawn_lua_entity(hierro::World& world) {
  auto entity = registry_of(world).create();
  registry_of(world).emplace<LuaUserdata>(entity);
  return entity;
}

void destroy_entity(hierro::World& world, entt::entity entity) {
  if (entity != entt::null && registry_of(world).valid(entity))
    registry_of(world).destroy(entity);
}

flexible::object lua_userdata(hierro::World& world, uint64_t id) {
  auto entity = from_id(id);
  if (entity == entt::null || !registry_of(world).valid(entity))
    return {};
  auto* data = registry_of(world).try_get<LuaUserdata>(entity);
  return data ? data->value : flexible::object {};
}

void set_lua_userdata(
  hierro::World& world,
  uint64_t id,
  flexible::object value
) {
  auto entity = from_id(id);
  if (entity == entt::null || !registry_of(world).valid(entity))
    return;
  if (auto* data = registry_of(world).try_get<LuaUserdata>(entity)) {
    data->value = value;
    return;
  }
  registry_of(world).emplace<LuaUserdata>(entity, value);
}

} // namespace ura
