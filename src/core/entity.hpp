#pragma once

#include <cstdint>
#include <entt/entt.hpp>
#include <hierro/core/world.hpp>

namespace ura {

uint64_t to_id(entt::entity entity);
entt::entity from_id(uint64_t id);

entt::entity spawn_entity(hierro::World& world);
void destroy_entity(hierro::World& world, entt::entity entity);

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
