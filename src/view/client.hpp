#pragma once

#include <optional>
#include <utility>

#include <entt/entt.hpp>

#include "wlr_fwd.hpp"
#include "view/toplevel.hpp"

namespace ura {

enum class UraSurfaceType {
  Toplevel,
  LayerShell,
  Popup,
  SessionLock,
  Unknown,
  Null
};

UraSurfaceType get_surface_type(wlr_surface* surface);

class UraClient {
public:
  UraSurfaceType type = UraSurfaceType::Null;
  wlr_surface* surface = nullptr;
  entt::entity entity = entt::null;
  std::optional<double> sx; // offset from cursor to left-up corner
  std::optional<double> sy;

  Toplevel* toplevel() const;

  static UraClient from(wlr_surface* surface);
  static UraClient from(entt::entity entity);

  static UraClient null() {
    return UraClient {};
  }

  inline bool operator==(const UraClient& rhs) const {
    return this->surface == rhs.surface;
  }

  void focus();
};

} // namespace ura
