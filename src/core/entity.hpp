#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <string_view>
#include <entt/entt.hpp>
#include "core/world_context.hpp"
#include "util/flexible.hpp"

namespace ura {

class UraToplevel;

struct ToplevelRef {
  UraToplevel* object = nullptr;
};

struct LuaUserdata {
  flexible::object value;
};

class UraEntityRegistry {
public:
  explicit UraEntityRegistry(hierro::World& world);
  explicit UraEntityRegistry(entt::registry& registry);

  entt::entity create_toplevel(UraToplevel* object);
  // Generic entity with the Lua userdata bridge component.
  entt::entity create_entity();
  // Detached compositor-owned scene node without a wlroots role object.
  entt::entity create_scene_node();

  UraToplevel* toplevel(entt::entity entity) const;
  UraToplevel* toplevel(uint64_t id) const;

  bool contains(entt::entity entity) const;
  bool contains(uint64_t id) const;
  void destroy(entt::entity entity);
  void clear();

  flexible::object userdata(uint64_t id) const;
  void set_userdata(uint64_t id, flexible::object value);
  void set_destroy_callback(std::function<void()> callback);

  template<typename T>
  std::optional<T> get_userdata(uint64_t id, std::string_view name) const {
    auto entity = from_id(id);
    if (!this->contains(entity))
      return {};
    auto* data = this->registry->try_get<LuaUserdata>(entity);
    if (!data || !data->value.is<sol::table>())
      return {};
    return data->value.as<sol::table>().get<std::optional<T>>(name);
  }

  static entt::entity from_id(uint64_t id);
  static uint64_t to_id(entt::entity entity);

  entt::registry& raw();
  const entt::registry& raw() const;

private:
  entt::registry* registry;
  std::function<void()> destroy_callback;
};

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

inline UraEntityRegistry& entity_registry() {
  return resource<UraEntityRegistry>();
}

} // namespace ura
