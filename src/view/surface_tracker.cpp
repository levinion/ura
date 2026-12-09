#include "view/surface_tracker.hpp"

#include <cmath>

#include "core/log.hpp"
#include "scene/frame_planner.hpp"
#include "scene/scene.hpp"
#include "internal/wlr_headers.hpp"

namespace ura {

struct SurfaceTracker::SurfaceListener {
  SurfaceTracker* tracker;
  wlr_surface* surface;
  wl_listener commit;
  wl_listener destroy;
};

SurfaceTracker::SurfaceTracker(hierro::World& world) : world(&world) {}

SurfaceTracker::~SurfaceTracker() {
  this->clear();
}

void SurfaceTracker::handle_surface_commit(wl_listener* listener, void* data) {
  (void)data;
  SurfaceListener* surface_listener = nullptr;
  surface_listener = wl_container_of(listener, surface_listener, commit);
  surface_listener->tracker->world->send_event(
    SurfaceCommittedEvent { .surface = surface_listener->surface }
  );
}

void SurfaceTracker::handle_surface_destroy(wl_listener* listener, void* data) {
  (void)data;
  SurfaceListener* surface_listener = nullptr;
  surface_listener = wl_container_of(listener, surface_listener, destroy);
  auto* tracker = surface_listener->tracker;
  auto* surface = surface_listener->surface;
  if (auto* planner = tracker->world->try_resource<UraFramePlanner>())
    planner->forget_surface(surface);
  tracker->world->trigger(SceneDirtyEvent {});
  wl_list_remove(&surface_listener->commit.link);
  wl_list_remove(&surface_listener->destroy.link);
  tracker->surface_listeners.erase(surface);
}

void SurfaceTracker::track_surface(wlr_surface* surface) {
  if (!surface || this->surface_listeners.contains(surface))
    return;

  auto listener = std::make_unique<SurfaceListener>();
  listener->tracker = this;
  listener->surface = surface;
  listener->commit.notify = handle_surface_commit;
  listener->destroy.notify = handle_surface_destroy;
  wl_signal_add(&surface->events.commit, &listener->commit);
  wl_signal_add(&surface->events.destroy, &listener->destroy);
  this->surface_listeners[surface] = std::move(listener);
}

void SurfaceTracker::notify_scale(wlr_surface* surface, double scale) {
  if (!surface)
    return;
  wlr_fractional_scale_v1_notify_scale(surface, scale);
  wlr_surface_set_preferred_buffer_scale(
    surface,
    static_cast<int>(ceil(scale))
  );
}

void SurfaceTracker::clear() {
  for (auto& [surface, listener] : this->surface_listeners) {
    (void)surface;
    wl_list_remove(&listener->commit.link);
    wl_list_remove(&listener->destroy.link);
  }
  this->surface_listeners.clear();
}

} // namespace ura
