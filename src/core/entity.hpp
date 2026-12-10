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

// App-scoped binding for the remaining implicit resource lookups. The World
// itself is owned by App; this pointer is only a lookup bridge while a plugin
// callback is executing.
hierro::World*& active_world_slot();
void bind_world(hierro::World& world);
void unbind_world(const hierro::World& world);
bool world_bound();
hierro::World& application_world();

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
  if (entity == entt::null || !world.registry().valid(entity))
    return {};
  auto* data = world.registry().try_get<EntityUserdata>(entity);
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

// Non-owning facade over an ECS entity. Domain views add typed convenience
// methods while the storage stays entirely in hierro::World.
class EntityView {
public:
  EntityView() = default;

  EntityView(hierro::World& world, entt::entity entity) :
    world_(&world),
    entity_(entity) {}

  bool valid() const {
    return this->world_ && this->entity_ != entt::null
      && this->world_->registry().valid(this->entity_);
  }

  explicit operator bool() const {
    return this->valid();
  }

  entt::entity entity() const {
    return this->entity_;
  }

  uint64_t id() const {
    return to_id(this->entity_);
  }

  hierro::World& world() const {
    return *this->world_;
  }

  template<typename T>
  T& get() const {
    return this->world().registry().get<T>(this->entity_);
  }

  template<typename T>
  T* try_get() const {
    return this->world().registry().try_get<T>(this->entity_);
  }

  template<typename T>
  bool has() const {
    return this->world().registry().all_of<T>(this->entity_);
  }

  template<typename T, typename... Args>
  T& emplace_or_replace(Args&&... args) const {
    return (this->world())
      .registry()
      .emplace_or_replace<T>(this->entity_, std::forward<Args>(args)...);
  }

protected:
  hierro::World* world_ = nullptr;
  entt::entity entity_ = entt::null;
};

} // namespace ura
