#include "core/callback.hpp"
#include "scene/scene.hpp"
#include "core/runtime_state.hpp"
#include "seat/seat_state.hpp"
#include "core/lua_state.hpp"
#include "core/entity.hpp"
#include "core/runtime.hpp"
#include "view/session_lock.hpp"
#include "view/frame_scheduling.hpp"
#include "view/output_registry.hpp"
#include "scene/frame_scheduler.hpp"
#include "view/output.hpp"
#include "seat/seat.hpp"
#include "core/lua.hpp"
#include "internal/wlr_headers.hpp"

namespace ura {
namespace {
  void restore_session_after_unlock(UraSessionLock* lock) {
    auto was_locked = seat_state().seat->locked;
    seat_state().seat->locked = false;
    seat_state().seat->unfocus();
    seat_state().seat->cursor->set_visible(true);
    seat_state().seat->focus_lru();
    // Do not leave a stale lock surface over the desktop if the lock client
    // has not destroyed it yet.
    for (auto& [_, output] : output_registry().outputs) {
      auto* lock_surface = output ? output->session_lock_surface : nullptr;
      if (lock_surface && lock_surface->entity != entt::null)
        scene_resource().set_visible(lock_surface->entity, false);
    }
    request_all_output_frames(world(), true);
    if (was_locked && lua_state().lua)
      lua_state().lua->emit_hook("session-unlock", {});
  }
} // namespace

void on_new_session_lock(wl_listener* listener, void* data) {
  auto session_lock = static_cast<wlr_session_lock_v1*>(data);
  auto lock = new UraSessionLock;
  lock->lock = session_lock;
  runtime_state().runtime->register_callback(
    &session_lock->events.new_surface,
    on_session_lock_new_surface,
    lock
  );
  runtime_state().runtime->register_callback(
    &session_lock->events.unlock,
    on_session_lock_unlock,
    lock
  );
  runtime_state().runtime->register_callback(
    &session_lock->events.destroy,
    on_session_lock_destroy,
    lock
  );
  wlr_session_lock_v1_send_locked(session_lock);
}

void on_session_lock_destroy(wl_listener* listener, void* data) {
  auto lock = runtime_state().runtime->fetch<UraSessionLock*>(listener);
  // A killed lock client may be destroyed without sending the unlock event.
  if (seat_state().seat->locked)
    restore_session_after_unlock(lock);
  runtime_state().runtime->remove(lock);
  delete lock;
}

void on_session_lock_unlock(wl_listener* listener, void* data) {
  auto lock = runtime_state().runtime->fetch<UraSessionLock*>(listener);
  restore_session_after_unlock(lock);
}

void on_session_lock_new_surface(wl_listener* listener, void* data) {
  auto surface = static_cast<wlr_session_lock_surface_v1*>(data);

  auto output = UraOutput::from(surface->output);
  if (!output)
    return;

  auto lock_surface = new UraSessionLockSurface;
  lock_surface->surface = surface;
  lock_surface->output = output;
  lock_surface->entity = entity_registry().create_session_lock(lock_surface);
  output->session_lock_surface = lock_surface;

  surface->surface->data = lock_surface;

  auto geo = output->logical_geometry();
  Rect<double> bounds {
    .x = static_cast<double>(geo.x),
    .y = static_cast<double>(geo.y),
    .width = static_cast<double>(geo.width),
    .height = static_cast<double>(geo.height),
  };
  scene_resource().attach_session_lock(lock_surface->entity, bounds);
  wlr_session_lock_surface_v1_configure(surface, geo.width, geo.height);
  runtime_state().runtime->register_callback(
    &surface->events.destroy,
    on_session_lock_surface_destroy,
    lock_surface
  );
  runtime_state().runtime->register_callback(
    &surface->surface->events.commit,
    on_session_lock_surface_commit,
    lock_surface
  );
  runtime_state().runtime->register_callback(
    &surface->surface->events.map,
    on_session_lock_surface_commit,
    lock_surface
  );
  runtime_state().runtime->register_callback(
    &surface->surface->events.unmap,
    on_session_lock_surface_commit,
    lock_surface
  );

  auto was_locked = seat_state().seat->locked;
  seat_state().seat->unfocus();
  seat_state().seat->cursor->set_visible(false);
  seat_state().seat->locked = true;
  lock_surface->focus();
  request_all_output_frames(world(), true);
  if (!was_locked && lua_state().lua)
    lua_state().lua->emit_hook("session-lock", {});
}

void on_session_lock_surface_commit(wl_listener* listener, void* data) {
  auto lock_surface =
    runtime_state().runtime->fetch<UraSessionLockSurface*>(listener);
  auto* output = lock_surface->output;

  if (lock_surface->entity != entt::null) {
    auto* scene = &scene_resource();
    lock_surface->update_scene_geometry();
    auto* state = &lock_surface->surface->surface->current;
    if (state->width > 0 && state->height > 0) {
      scene->set_surface_content(
        lock_surface->entity,
        SurfaceContent {
          .geometry =
            Rect<int> {
              .width = state->width,
              .height = state->height,
            },
        }
      );
    }
    lock_surface->update_visibility();
  }

  if (!output || !output->output || !output->output->enabled) {
    request_all_output_frames(world(), true);
    return;
  }

  // Lock surfaces live outside the regular Scene commit path, so their
  // per-commit damage still needs an explicit schedule.
  request_output_frame(world(), output);
}

void on_session_lock_surface_destroy(wl_listener* listener, void* data) {
  auto lock_surface =
    runtime_state().runtime->fetch<UraSessionLockSurface*>(listener);
  if (lock_surface->output)
    lock_surface->output->session_lock_surface = nullptr;
  runtime_state().runtime->remove(lock_surface);
  if (lock_surface->entity != entt::null) {
    scene_resource().set_visible(lock_surface->entity, false);
    entity_registry().destroy(lock_surface->entity);
    lock_surface->entity = entt::null;
  }
  delete lock_surface;
  request_all_output_frames(world(), true);
}
} // namespace ura
