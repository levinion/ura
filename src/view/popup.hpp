#pragma once

#include <cstdint>

#include <entt/entt.hpp>
#include <hierro/core/world.hpp>

#include "core/wlr_fwd.hpp"
#include "core/entity.hpp"
#include "core/wlr.hpp"

namespace ura {

struct Popup {
  hierro::World* world = nullptr;
  wlr::SignalGroup listeners;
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

class PopupView: public EntityView {
public:
  using EntityView::EntityView;

  static PopupView spawn(hierro::World& world, wlr_xdg_popup* popup) {
    return PopupView(world, popup::spawn(world, popup));
  }

  static PopupView from_surface(hierro::World& world, wlr_surface* surface) {
    return PopupView(world, popup::from_surface(world, surface));
  }

  static PopupView from_id(hierro::World& world, uint64_t id) {
    return PopupView(world, popup::from_id(world, id));
  }

  void commit() const {
    popup::commit(this->world(), this->entity());
  }

  void unconstrain() const {
    popup::unconstrain(this->world(), this->entity());
  }

  void unfocus() const {
    popup::unfocus(this->world(), this->entity());
  }

  void destroy() const {
    popup::destroy(this->world(), this->entity());
  }
};
} // namespace ura
