#include "core/callback.hpp"
#include "core/entity.hpp"
#include "core/lua.hpp"
#include "core/lua_state.hpp"
#include "core/runtime.hpp"
#include "core/runtime_state.hpp"
#include "internal/wlr_headers.hpp"
#include "scene/scene.hpp"
#include "seat/seat.hpp"
#include "seat/seat_state.hpp"
#include "view/frame_scheduling.hpp"
#include "view/output.hpp"
#include "view/session_lock.hpp"

namespace ura {
namespace {

  entt::entity entity_from_listener(wl_listener* listener) {
    return entity_from_userdata(
      runtime_state().runtime->fetch<void*>(listener)
    );
  }

  void restore_session_after_unlock(UraSessionLock* lock) {
    (void)lock;
    auto was_locked = seat_state().seat->locked;
    seat_state().seat->locked = false;
    seat_state().seat->unfocus();
    seat_state().seat->cursor->set_visible(true);
    seat_state().seat->focus_lru();

    auto view = world().registry().view<Output>();
    for (auto output_entity : view) {
      auto lock_entity = view.get<Output>(output_entity).session_lock_surface;
      if (lock_entity != entt::null)
        scene_resource().set_visible(lock_entity, false);
    }
    request_all_output_frames(world(), true);
    if (was_locked && lua_state().lua)
      lua_state().lua->emit_hook("session-unlock", {});
  }

} // namespace

void on_new_session_lock(wl_listener* listener, void* data) {
  (void)listener;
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
  (void)data;
  auto lock = runtime_state().runtime->fetch<UraSessionLock*>(listener);
  if (seat_state().seat->locked)
    restore_session_after_unlock(lock);
  runtime_state().runtime->remove(lock);
  delete lock;
}

void on_session_lock_unlock(wl_listener* listener, void* data) {
  (void)data;
  auto lock = runtime_state().runtime->fetch<UraSessionLock*>(listener);
  restore_session_after_unlock(lock);
}

void on_session_lock_new_surface(wl_listener* listener, void* data) {
  (void)listener;
  auto surface = static_cast<wlr_session_lock_surface_v1*>(data);
  auto output_entity = output::find_by_wlr(world(), surface->output);
  if (output_entity == entt::null)
    return;

  auto entity = session_lock::spawn(world(), surface);
  if (entity == entt::null)
    return;

  auto was_locked = seat_state().seat->locked;
  seat_state().seat->unfocus();
  seat_state().seat->cursor->set_visible(false);
  seat_state().seat->locked = true;
  session_lock::focus(world(), entity);
  request_all_output_frames(world(), true);
  if (!was_locked && lua_state().lua)
    lua_state().lua->emit_hook("session-lock", {});
}

void on_session_lock_surface_commit(wl_listener* listener, void* data) {
  (void)data;
  auto entity = entity_from_listener(listener);
  auto* lock = world().registry().try_get<SessionLockSurface>(entity);
  if (!lock)
    return;

  if (lock->surface && lock->surface->surface) {
    auto* scene = &scene_resource();
    session_lock::update_scene_geometry(world(), entity);
    auto* state = &lock->surface->surface->current;
    if (state->width > 0 && state->height > 0) {
      scene->set_surface_content(
        entity,
        SurfaceContent {
          .geometry =
            Rect<int> {
              .width = state->width,
              .height = state->height,
            },
        }
      );
    }
    session_lock::update_visibility(world(), entity);
  }

  auto* out = lock->output != entt::null
    ? world().registry().try_get<Output>(lock->output)
    : nullptr;
  if (!out || !out->handle || !out->handle->enabled) {
    request_all_output_frames(world(), true);
    return;
  }
  request_output_frame(world(), lock->output);
}

void on_session_lock_surface_destroy(wl_listener* listener, void* data) {
  (void)data;
  auto entity = entity_from_listener(listener);
  auto* lock = world().registry().try_get<SessionLockSurface>(entity);
  if (lock && lock->surface)
    scene_resource().set_visible(entity, false);
  session_lock::destroy(world(), entity);
}

} // namespace ura
