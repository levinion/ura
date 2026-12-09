#pragma once

#include <memory>
#include <unordered_map>

#include <hierro/core/world.hpp>

#include "core/wlr.hpp"
#include "core/entity.hpp"
#include "core/wlr_fwd.hpp"

namespace ura {

// Owns wl_surface commit/destroy listeners for the compositor. Lifted out of
// the old view-layer SurfaceTracker and kept inside the protocol plugin that
// owns the surface extension globals.
class SurfaceExtensionsState {
public:
  wlr::SignalGroup signals;
  explicit SurfaceExtensionsState(hierro::World& world);
  ~SurfaceExtensionsState();

  SurfaceExtensionsState(const SurfaceExtensionsState&) = delete;
  SurfaceExtensionsState& operator=(const SurfaceExtensionsState&) = delete;

  void track_surface(wlr_surface* surface);
  void notify_scale(wlr_surface* surface, double scale);
  void clear();

private:
  hierro::World* world;
  std::unordered_map<wlr_surface*, std::unique_ptr<wlr::SignalGroup>>
    surface_listeners;
};

inline SurfaceExtensionsState& surface_extensions() {
  return application_world().resource<SurfaceExtensionsState>();
}

} // namespace ura
