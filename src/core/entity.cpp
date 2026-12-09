#include "core/entity.hpp"
#include <limits>
#include "internal/wlr_headers.hpp"

namespace ura {

namespace {

  template<typename Ref>
  entt::entity create_ref(entt::registry& registry, Ref ref) {
    auto entity = registry.create();
    registry.emplace<Ref>(entity, ref);
    registry.emplace<LuaUserdata>(entity);
    return entity;
  }

  template<typename Ref, typename T>
  T* lookup(const entt::registry& registry, entt::entity entity) {
    if (entity == entt::null || !registry.valid(entity))
      return nullptr;
    auto* ref = registry.try_get<Ref>(entity);
    return ref ? ref->object : nullptr;
  }

} // namespace

UraEntityRegistry::UraEntityRegistry(hierro::World& world) :
  registry(&world.registry()) {}

UraEntityRegistry::UraEntityRegistry(entt::registry& registry) :
  registry(&registry) {}

entt::entity UraEntityRegistry::create_toplevel(UraToplevel* object) {
  return create_ref(*this->registry, ToplevelRef { object });
}

entt::entity UraEntityRegistry::create_entity() {
  auto entity = this->registry->create();
  this->registry->emplace<LuaUserdata>(entity);
  return entity;
}

entt::entity UraEntityRegistry::create_scene_node() {
  auto entity = this->registry->create();
  this->registry->emplace<LuaUserdata>(entity);
  return entity;
}

UraToplevel* UraEntityRegistry::toplevel(entt::entity entity) const {
  return lookup<ToplevelRef, UraToplevel>(*this->registry, entity);
}

UraToplevel* UraEntityRegistry::toplevel(uint64_t id) const {
  return this->toplevel(from_id(id));
}

bool UraEntityRegistry::contains(entt::entity entity) const {
  return entity != entt::null && this->registry->valid(entity);
}

bool UraEntityRegistry::contains(uint64_t id) const {
  return this->contains(from_id(id));
}

void UraEntityRegistry::destroy(entt::entity entity) {
  if (!this->contains(entity))
    return;
  if (this->destroy_callback)
    this->destroy_callback();
  this->registry->destroy(entity);
}

void UraEntityRegistry::clear() {
  if (this->destroy_callback)
    this->destroy_callback();
  this->registry->clear();
}

void UraEntityRegistry::set_destroy_callback(std::function<void()> callback) {
  this->destroy_callback = std::move(callback);
}

flexible::object UraEntityRegistry::userdata(uint64_t id) const {
  auto entity = from_id(id);
  if (!this->contains(entity))
    return {};
  auto* data = this->registry->try_get<LuaUserdata>(entity);
  return data ? data->value : flexible::object {};
}

void UraEntityRegistry::set_userdata(uint64_t id, flexible::object value) {
  auto entity = from_id(id);
  if (!this->contains(entity))
    return;
  if (auto* data = this->registry->try_get<LuaUserdata>(entity)) {
    data->value = value;
    return;
  }
  this->registry->emplace<LuaUserdata>(entity, value);
}

entt::entity UraEntityRegistry::from_id(uint64_t id) {
  if (id == 0)
    return entt::null;
  auto raw = id - 1;
  if (raw > std::numeric_limits<entt::id_type>::max())
    return entt::null;
  return static_cast<entt::entity>(raw);
}

uint64_t UraEntityRegistry::to_id(entt::entity entity) {
  if (entity == entt::null)
    return 0;
  return static_cast<uint64_t>(entt::to_integral(entity)) + 1;
}

entt::registry& UraEntityRegistry::raw() {
  return *this->registry;
}

const entt::registry& UraEntityRegistry::raw() const {
  return *this->registry;
}

} // namespace ura
