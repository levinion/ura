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
  wlr::SignalGroup listeners {};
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

} // namespace ura
