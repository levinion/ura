#pragma once
#include <utility>

#include <entt/entt.hpp>
#include <hierro/core/world.hpp>

#include "core/entity.hpp"

namespace ura {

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
    return this->world().registry().emplace_or_replace<T>(
      this->entity_,
      std::forward<Args>(args)...
    );
  }

protected:
  hierro::World* world_ = nullptr;
  entt::entity entity_ = entt::null;
};

} // namespace ura
