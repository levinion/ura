#pragma once

#include <memory>
#include <unordered_map>

#include <hierro/core/world.hpp>

#include "core/world_context.hpp"

#include "scene/events.hpp"
#include "wlr_fwd.hpp"

namespace ura {

// Owns the thin wl_surface listeners. Commit notifications are emitted as
// SurfaceCommittedEvent; all frame scheduling happens in the scene systems.
class SurfaceTracker {
public:
  explicit SurfaceTracker(hierro::World& world);
  ~SurfaceTracker();

  SurfaceTracker(const SurfaceTracker&) = delete;
  SurfaceTracker& operator=(const SurfaceTracker&) = delete;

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

inline SurfaceTracker& surface_tracker() {
  return resource<SurfaceTracker>();
}

} // namespace ura
