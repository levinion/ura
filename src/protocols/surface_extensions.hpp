#pragma once

#include <memory>
#include <unordered_map>

#include <hierro/core/world.hpp>

#include "core/world_context.hpp"
#include "wlr_fwd.hpp"

struct wl_listener;

namespace ura {

// Owns wl_surface commit/destroy listeners for the compositor. Lifted out of
// the old view-layer SurfaceTracker and kept inside the protocol plugin that
// owns the surface extension globals.
class SurfaceExtensionsState {
public:
  explicit SurfaceExtensionsState(hierro::World& world);
  ~SurfaceExtensionsState();

  SurfaceExtensionsState(const SurfaceExtensionsState&) = delete;
  SurfaceExtensionsState& operator=(const SurfaceExtensionsState&) = delete;

  void track_surface(wlr_surface* surface);
  void notify_scale(wlr_surface* surface, double scale);
  void clear();

private:
  struct SurfaceListener;

  hierro::World* world;
  std::unordered_map<wlr_surface*, std::unique_ptr<SurfaceListener>>
    surface_listeners;

  static void handle_surface_commit(wl_listener* listener, void* data);
  static void handle_surface_destroy(wl_listener* listener, void* data);
};

inline SurfaceExtensionsState& surface_extensions() {
  return resource<SurfaceExtensionsState>();
}

} // namespace ura
