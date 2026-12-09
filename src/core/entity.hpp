#pragma once

#include <cstdint>
#include <limits>
#include <optional>
#include <string_view>
#include <utility>

#include <entt/entt.hpp>
#include <hierro/core/world.hpp>

#include "util/flexible.hpp"

namespace ura {

// App-scoped binding for the remaining implicit resource lookups. The World
// itself is owned by App; this pointer is only a lookup bridge while a plugin
// callback is executing.
hierro::World*& active_world_slot();
void bind_world(hierro::World& world);
void unbind_world(const hierro::World& world);
bool world_bound();
hierro::World& application_world();

inline entt::registry& registry_of(hierro::World& value) {
  return value.registry();
}

inline const entt::registry& registry_of(const hierro::World& value) {
  return value.registry();
}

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
  if (entity == entt::null || !registry_of(world).valid(entity))
    return {};
  auto* data = registry_of(world).try_get<LuaUserdata>(entity);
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
    return registry_of(this->world()).get<T>(this->entity_);
  }

  template<typename T>
  T* try_get() const {
    return registry_of(this->world()).try_get<T>(this->entity_);
  }

  template<typename T>
  bool has() const {
    return registry_of(this->world()).all_of<T>(this->entity_);
  }

  template<typename T, typename... Args>
  T& emplace_or_replace(Args&&... args) const {
    return registry_of(this->world())
      .emplace_or_replace<T>(this->entity_, std::forward<Args>(args)...);
  }

protected:
  hierro::World* world_ = nullptr;
  entt::entity entity_ = entt::null;
};

} // namespace ura
