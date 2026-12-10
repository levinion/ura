#pragma once

#include <cstdint>
#include <entt/entt.hpp>
#include <hierro/core/world.hpp>
#include "core/wlr_fwd.hpp"
#include "core/entity.hpp"
#include "core/wlr.hpp"

namespace ura {

struct SessionLockProtocolState;

struct SessionLockSurface {
  hierro::World* world = nullptr;
  wlr::SignalGroup listeners;
  wlr_session_lock_surface_v1* surface = nullptr;
  entt::entity output = entt::null;
};

namespace session_lock {

  entt::entity
  spawn(hierro::World& world, wlr_session_lock_surface_v1* surface);
  entt::entity from_surface(hierro::World& world, wlr_surface* surface);
  entt::entity from_id(hierro::World& world, uint64_t id);
  entt::entity
  from_lock_surface(hierro::World& world, wlr_session_lock_surface_v1* surface);
  void focus(hierro::World& world, entt::entity entity);
  void update_scene_geometry(hierro::World& world, entt::entity entity);
  void update_visibility(hierro::World& world, entt::entity entity);
  void destroy(hierro::World& world, entt::entity entity);
  uint64_t id(hierro::World& world, entt::entity entity);
  void install_protocols(hierro::World& world, SessionLockProtocolState& state);

} // namespace session_lock

class SessionLock {
public:
  wlr::SignalGroup signals;
  wlr_session_lock_v1* lock = nullptr;
};

class SessionLockView: public EntityView {
public:
  using EntityView::EntityView;

  static SessionLockView
  spawn(hierro::World& world, wlr_session_lock_surface_v1* surface) {
    return SessionLockView(world, session_lock::spawn(world, surface));
  }

  static SessionLockView
  from_surface(hierro::World& world, wlr_surface* surface) {
    return SessionLockView(world, session_lock::from_surface(world, surface));
  }

  static SessionLockView from_id(Context& world, uint64_t id) {
    return SessionLockView(world, session_lock::from_id(world, id));
  }

  void focus() const {
    session_lock::focus(this->world(), this->entity());
  }

  void update_scene_geometry() const {
    session_lock::update_scene_geometry(this->world(), this->entity());
  }

  void update_visibility() const {
    session_lock::update_visibility(this->world(), this->entity());
  }

  void destroy() const {
    session_lock::destroy(this->world(), this->entity());
  }
};
} // namespace ura
