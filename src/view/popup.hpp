#pragma once

#include <cstdint>

#include <entt/entt.hpp>
#include <hierro/core/world.hpp>

#include "wlr_fwd.hpp"
#include "core/wl_listeners.hpp"

namespace ura {

struct Popup {
  WlListenerGroup listeners;
  wlr_xdg_popup* xdg_popup = nullptr;
  entt::entity parent = entt::null;
};

namespace popup {

  entt::entity spawn(hierro::World& world, wlr_xdg_popup* xdg_popup);
  entt::entity from_surface(hierro::World& world, wlr_surface* surface);
  entt::entity from_id(hierro::World& world, uint64_t id);
  entt::entity from_xdg_popup(hierro::World& world, wlr_xdg_popup* xdg_popup);
  void commit(hierro::World& world, entt::entity entity);
  void unconstrain(hierro::World& world, entt::entity entity);
  void unfocus(hierro::World& world, entt::entity entity);
  entt::entity output_entity(hierro::World& world, entt::entity entity);
  void destroy(hierro::World& world, entt::entity entity);
  uint64_t id(hierro::World& world, entt::entity entity);

} // namespace popup

} // namespace ura
