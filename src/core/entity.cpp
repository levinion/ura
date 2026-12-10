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

entt::entity spawn_entity(hierro::World& world) {
  auto entity = world.spawn();
  world.emplace<EntityUserdata>(entity);
  return entity;
}

void destroy_entity(hierro::World& world, entt::entity entity) {
  if (entity != entt::null && world.valid(entity))
    world.despawn(entity);
}

glz::generic entity_userdata(hierro::World& world, uint64_t id) {
  auto entity = from_id(id);
  if (entity == entt::null || !world.valid(entity))
    return {};
  auto* data = world.try_get_mut<EntityUserdata>(entity);
  return data ? data->value : glz::generic {};
}

void set_entity_userdata(
  hierro::World& world,
  uint64_t id,
  glz::generic value
) {
  auto entity = from_id(id);
  if (entity == entt::null || !world.valid(entity))
    return;
  if (auto* data = world.try_get_mut<EntityUserdata>(entity)) {
    data->value = std::move(value);
    return;
  }
  world.emplace<EntityUserdata>(entity, std::move(value));
}

} // namespace ura
