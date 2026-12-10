#include "core/entity.hpp"

#include <limits>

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
  return world.spawn();
}

void destroy_entity(hierro::World& world, entt::entity entity) {
  if (entity != entt::null && world.valid(entity))
    world.despawn(entity);
}

} // namespace ura
