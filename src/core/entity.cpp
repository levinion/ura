#include "core/entity.hpp"
#include <limits>
#include "internal/wlr_headers.hpp"

namespace ura {

EntityRegistry::EntityRegistry(hierro::World& world) :
  registry(&world.registry()) {}

EntityRegistry::EntityRegistry(entt::registry& registry) :
  registry(&registry) {}

entt::entity EntityRegistry::create_entity() {
  auto entity = this->registry->create();
  this->registry->emplace<LuaUserdata>(entity);
  return entity;
}

entt::entity EntityRegistry::create_scene_node() {
  auto entity = this->registry->create();
  this->registry->emplace<LuaUserdata>(entity);
  return entity;
}

bool EntityRegistry::contains(entt::entity entity) const {
  return entity != entt::null && this->registry->valid(entity);
}

bool EntityRegistry::contains(uint64_t id) const {
  return this->contains(from_id(id));
}

void EntityRegistry::destroy(entt::entity entity) {
  if (!this->contains(entity))
    return;
  if (this->destroy_callback)
    this->destroy_callback();
  this->registry->destroy(entity);
}

void EntityRegistry::clear() {
  if (this->destroy_callback)
    this->destroy_callback();
  this->registry->clear();
}

void EntityRegistry::set_destroy_callback(std::function<void()> callback) {
  this->destroy_callback = std::move(callback);
}

flexible::object EntityRegistry::userdata(uint64_t id) const {
  auto entity = from_id(id);
  if (!this->contains(entity))
    return {};
  auto* data = this->registry->try_get<LuaUserdata>(entity);
  return data ? data->value : flexible::object {};
}

void EntityRegistry::set_userdata(uint64_t id, flexible::object value) {
  auto entity = from_id(id);
  if (!this->contains(entity))
    return;
  if (auto* data = this->registry->try_get<LuaUserdata>(entity)) {
    data->value = value;
    return;
  }
  this->registry->emplace<LuaUserdata>(entity, value);
}

entt::entity EntityRegistry::from_id(uint64_t id) {
  if (id == 0)
    return entt::null;
  auto raw = id - 1;
  if (raw > std::numeric_limits<entt::id_type>::max())
    return entt::null;
  return static_cast<entt::entity>(raw);
}

uint64_t EntityRegistry::to_id(entt::entity entity) {
  if (entity == entt::null)
    return 0;
  return static_cast<uint64_t>(entt::to_integral(entity)) + 1;
}

entt::registry& EntityRegistry::raw() {
  return *this->registry;
}

const entt::registry& EntityRegistry::raw() const {
  return *this->registry;
}

} // namespace ura
