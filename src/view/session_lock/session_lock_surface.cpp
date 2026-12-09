#include "view/session_lock.hpp"

#include "core/callback.hpp"
#include "core/entity.hpp"
#include "core/runtime.hpp"
#include "core/runtime_state.hpp"
#include "internal/wlr_headers.hpp"
#include "scene/scene.hpp"
#include "seat/seat.hpp"
#include "seat/seat_state.hpp"
#include "view/frame_scheduling.hpp"
#include "view/output.hpp"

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
    world.resource<UraScene>().attach_session_lock(
      entity,
      Rect<double> {
        .x = static_cast<double>(geo.x),
        .y = static_cast<double>(geo.y),
        .width = static_cast<double>(geo.width),
        .height = static_cast<double>(geo.height),
      }
    );
    wlr_session_lock_surface_v1_configure(surface, geo.width, geo.height);

    runtime_state().runtime->register_callback(
      &surface->events.destroy,
      on_session_lock_surface_destroy,
      data
    );
    runtime_state().runtime->register_callback(
      &surface->surface->events.commit,
      on_session_lock_surface_commit,
      data
    );
    runtime_state().runtime->register_callback(
      &surface->surface->events.map,
      on_session_lock_surface_commit,
      data
    );
    runtime_state().runtime->register_callback(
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
    auto entity = UraEntityRegistry::from_id(id);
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
    auto keyboard = wlr_seat_get_keyboard(seat_state().seat->seat);
    if (keyboard) {
      wlr_seat_keyboard_notify_enter(
        seat_state().seat->seat,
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
    auto& scene = world.resource<UraScene>();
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
    world.resource<UraScene>().set_visible(
      entity,
      enabled && lock->surface->surface->mapped
    );
  }

  void destroy(hierro::World& world, entt::entity entity) {
    auto* lock = world.registry().try_get<SessionLockSurface>(entity);
    if (!lock)
      return;
    runtime_state().runtime->remove(entity_to_userdata(entity));
    if (lock->output != entt::null) {
      auto* out = world.registry().try_get<Output>(lock->output);
      if (out && out->session_lock_surface == entity)
        out->session_lock_surface = entt::null;
    }
    entity_registry().destroy(entity);
    request_all_output_frames(world, true);
  }

  uint64_t id(hierro::World& world, entt::entity entity) {
    (void)world;
    return UraEntityRegistry::to_id(entity);
  }

} // namespace session_lock
} // namespace ura
