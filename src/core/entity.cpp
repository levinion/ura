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
  auto entity = world.registry().create();
  world.registry().emplace<LuaUserdata>(entity);
  return entity;
}

void destroy_entity(hierro::World& world, entt::entity entity) {
  if (entity != entt::null && world.registry().valid(entity))
    world.registry().destroy(entity);
}

flexible::object lua_userdata(hierro::World& world, uint64_t id) {
  auto entity = from_id(id);
  if (entity == entt::null || !world.registry().valid(entity))
    return {};
  auto* data = world.registry().try_get<LuaUserdata>(entity);
  return data ? data->value : flexible::object {};
}

void set_lua_userdata(
  hierro::World& world,
  uint64_t id,
  flexible::object value
) {
  auto entity = from_id(id);
  if (entity == entt::null || !world.registry().valid(entity))
    return;
  if (auto* data = world.registry().try_get<LuaUserdata>(entity)) {
    data->value = value;
    return;
  }
  world.registry().emplace<LuaUserdata>(entity, value);
}

} // namespace ura
