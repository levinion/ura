#pragma once

#include <cstdint>
#include <limits>
#include <optional>
#include <string_view>
#include <type_traits>
#include <utility>
#include <entt/entt.hpp>
#include <hierro/core/world.hpp>
#include <glaze/json/generic.hpp>

namespace ura {

struct EntityUserdata {
  glz::generic value;
};

uint64_t to_id(entt::entity entity);
entt::entity from_id(uint64_t id);

// Generic entity with the script userdata bridge component.
entt::entity spawn_entity(hierro::World& world);
void destroy_entity(hierro::World& world, entt::entity entity);

glz::generic entity_userdata(hierro::World& world, uint64_t id);
void set_entity_userdata(hierro::World& world, uint64_t id, glz::generic value);

template<typename T>
std::optional<T>
get_entity_userdata(hierro::World& world, uint64_t id, std::string_view name) {
  auto entity = from_id(id);
  if (entity == entt::null || !world.valid(entity))
    return {};
  auto* data = world.try_get_mut<EntityUserdata>(entity);
  if (!data || !data->value.is_object())
    return {};
  auto* object = data->value.get_if<glz::generic::object_t>();
  if (!object)
    return {};
  auto it = object->find(name);
  if (it == object->end())
    return {};
  if constexpr (std::is_same_v<T, bool>) {
    if (it->second.is_boolean())
      return it->second.get<bool>();
  } else if constexpr (std::is_integral_v<T> || std::is_floating_point_v<T>) {
    if (it->second.is_number())
      return it->second.as<T>();
  } else if constexpr (std::is_same_v<T, std::string>) {
    if (it->second.is_string())
      return it->second.get<std::string>();
  }
  return {};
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
