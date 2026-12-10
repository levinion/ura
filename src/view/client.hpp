#pragma once

#include <optional>
#include <utility>

#include <entt/entt.hpp>
#include <hierro/core/world.hpp>

#include "core/wlr_fwd.hpp"
#include "view/toplevel.hpp"

namespace ura {

enum class SurfaceType {
  Toplevel,
  LayerShell,
  Popup,
  SessionLock,
  Unknown,
  Null
};

SurfaceType get_surface_type(wlr_surface* surface);

class Client {
public:
  hierro::World* world = nullptr;
  SurfaceType type = SurfaceType::Null;
  wlr_surface* surface = nullptr;
  entt::entity entity = entt::null;
  std::optional<double> sx; // offset from cursor to left-up corner
  std::optional<double> sy;

  Toplevel* toplevel() const;

  static Client from(hierro::World& world, wlr_surface* surface);
  static Client from(hierro::World& world, entt::entity entity);
  static std::optional<Client> foreground(hierro::World& world);
  static std::optional<Client> at(hierro::World& world, double lx, double ly);

  static Client null() {
    return Client {};
  }

  inline bool operator==(const Client& rhs) const {
    return this->surface == rhs.surface;
  }

  void focus();
};

} // namespace ura
