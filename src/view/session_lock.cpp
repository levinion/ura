#include "view/session_lock.hpp"

#include "protocols/callbacks.hpp"
#include "core/entity.hpp"
#include "core/wl_listeners.hpp"
#include "core/runtime_state.hpp"
#include "internal/wlr_headers.hpp"
#include "scene/scene.hpp"
#include "seat/seat.hpp"
#include "seat/seat.hpp"
#include "frame/plugin.hpp"
#include "view/output.hpp"
#include "protocols/callbacks.hpp"

namespace ura {
namespace session_lock {

  entt::entity
  spawn(hierro::World& world, wlr_session_lock_surface_v1* surface) {
    if (!surface)
      return entt::null;
    auto entity = world.spawn();
    world.registry().emplace<LuaUserdata>(entity);
    auto output_entity = output::find_by_wlr(world, surface->output);
    world.registry().emplace<SessionLockSurface>(
      entity,
      SessionLockSurface { .surface = surface, .output = output_entity }
    );
    auto data = entity_to_userdata(entity);
    surface->data = data;
    surface->surface->data = data;
    if (output_entity != entt::null)
      world.registry().get<Output>(output_entity).session_lock_surface = entity;

    auto geo = output_entity != entt::null
      ? output::logical_geometry(world, output_entity)
      : Rect<int> {};
    world.resource<Scene>().attach_session_lock(
      entity,
      Rect<double> {
        .x = static_cast<double>(geo.x),
        .y = static_cast<double>(geo.y),
        .width = static_cast<double>(geo.width),
        .height = static_cast<double>(geo.height),
      }
    );
    wlr_session_lock_surface_v1_configure(surface, geo.width, geo.height);

    world.registry()
      .get<SessionLockSurface>(entity)
      .listeners.register_callback(
        &surface->events.destroy,
        on_session_lock_surface_destroy,
        data
      );
    world.registry()
      .get<SessionLockSurface>(entity)
      .listeners.register_callback(
        &surface->surface->events.commit,
        on_session_lock_surface_commit,
        data
      );
    world.registry()
      .get<SessionLockSurface>(entity)
      .listeners.register_callback(
        &surface->surface->events.map,
        on_session_lock_surface_commit,
        data
      );
    world.registry()
      .get<SessionLockSurface>(entity)
      .listeners.register_callback(
        &surface->surface->events.unmap,
        on_session_lock_surface_commit,
        data
      );
    return entity;
  }

  entt::entity from_surface(hierro::World& world, wlr_surface* surface) {
    if (!surface)
      return entt::null;
    auto entity = entity_from_userdata(surface->data);
    return entity != entt::null
        && world.registry().all_of<SessionLockSurface>(entity)
      ? entity
      : entt::null;
  }

  entt::entity from_id(hierro::World& world, uint64_t id) {
    auto entity = ura::from_id(id);
    return world.registry().valid(entity)
        && world.registry().all_of<SessionLockSurface>(entity)
      ? entity
      : entt::null;
  }

  entt::entity from_lock_surface(
    hierro::World& world,
    wlr_session_lock_surface_v1* surface
  ) {
    if (!surface)
      return entt::null;
    auto entity = entity_from_userdata(surface->data);
    if (
      entity != entt::null
      && world.registry().all_of<SessionLockSurface>(entity)
    )
      return entity;
    return from_surface(world, surface->surface);
  }

  void focus(hierro::World& world, entt::entity entity) {
    (void)world;
    auto* lock = world.registry().try_get<SessionLockSurface>(entity);
    if (!lock || !lock->surface)
      return;
    auto keyboard = wlr_seat_get_keyboard(seat_state().seat);
    if (keyboard) {
      wlr_seat_keyboard_notify_enter(
        seat_state().seat,
        lock->surface->surface,
        keyboard->keycodes,
        keyboard->num_keycodes,
        &keyboard->modifiers
      );
    }
  }

  void update_scene_geometry(hierro::World& world, entt::entity entity) {
    auto* lock = world.registry().try_get<SessionLockSurface>(entity);
    if (!lock || !lock->surface || lock->output == entt::null)
      return;
    auto geometry = output::logical_geometry(world, lock->output);
    Rect<double> bounds {
      .x = static_cast<double>(geometry.x),
      .y = static_cast<double>(geometry.y),
      .width = static_cast<double>(geometry.width),
      .height = static_cast<double>(geometry.height),
    };
    auto& scene = world.resource<Scene>();
    scene.set_layout_target(entity, bounds);
    scene.set_node_bounds(entity, bounds);
  }

  void update_visibility(hierro::World& world, entt::entity entity) {
    auto* lock = world.registry().try_get<SessionLockSurface>(entity);
    if (!lock || !lock->surface)
      return;
    auto* out = lock->output != entt::null
      ? world.registry().try_get<Output>(lock->output)
      : nullptr;
    auto enabled =
      out && out->handle && (out->handle->enabled || out->dpms_off);
    world.resource<Scene>().set_visible(
      entity,
      enabled && lock->surface->surface->mapped
    );
  }

  void destroy(hierro::World& world, entt::entity entity) {
    auto* lock = world.registry().try_get<SessionLockSurface>(entity);
    if (!lock)
      return;
    lock->listeners = WlListenerGroup {};
    if (lock->output != entt::null) {
      auto* out = world.registry().try_get<Output>(lock->output);
      if (out && out->session_lock_surface == entity)
        out->session_lock_surface = entt::null;
    }
    destroy_entity(world, entity);
    request_all_output_frames(world, true);
  }

  uint64_t id(hierro::World& world, entt::entity entity) {
    (void)world;
    return to_id(entity);
  }

} // namespace session_lock
} // namespace ura

#include "protocols/callbacks.hpp"
#include "core/entity.hpp"
#include "core/lua.hpp"
#include "core/lua.hpp"
#include "core/wl_listeners.hpp"
#include "core/runtime_state.hpp"
#include "internal/wlr_headers.hpp"
#include "scene/scene.hpp"
#include "seat/seat.hpp"
#include "seat/cursor.hpp"
#include "seat/seat.hpp"
#include "frame/plugin.hpp"
#include "view/output.hpp"
#include "view/session_lock.hpp"

namespace ura {
namespace {

  entt::entity entity_from_listener(wl_listener* listener) {
    return entity_from_userdata(wl_listeners().fetch<void*>(listener));
  }

  void restore_session_after_unlock(SessionLock* lock) {
    (void)lock;
    auto was_locked = seat_state().locked;
    seat_state().locked = false;
    seat_state().unfocus();
    cursor_state().set_visible(true);
    seat_state().focus_lru();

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
  auto lock = new SessionLock;
  lock->lock = session_lock;
  wl_listeners().register_callback(
    &session_lock->events.new_surface,
    on_session_lock_new_surface,
    lock
  );
  wl_listeners().register_callback(
    &session_lock->events.unlock,
    on_session_lock_unlock,
    lock
  );
  wl_listeners().register_callback(
    &session_lock->events.destroy,
    on_session_lock_destroy,
    lock
  );
  wlr_session_lock_v1_send_locked(session_lock);
}

void on_session_lock_destroy(wl_listener* listener, void* data) {
  (void)data;
  auto lock = wl_listeners().fetch<SessionLock*>(listener);
  if (seat_state().locked)
    restore_session_after_unlock(lock);
  wl_listeners().remove(lock);
  delete lock;
}

void on_session_lock_unlock(wl_listener* listener, void* data) {
  (void)data;
  auto lock = wl_listeners().fetch<SessionLock*>(listener);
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

  auto was_locked = seat_state().locked;
  seat_state().unfocus();
  cursor_state().set_visible(false);
  seat_state().locked = true;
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
