#include "view/session_lock.hpp"
#include "view/protocols.hpp"
#include "core/entity.hpp"
#include "core/wlr.hpp"
#include "core/app.hpp"
#include "core/wlr_headers.hpp"
#include "scene/scene.hpp"
#include "seat/seat.hpp"
#include "render/plugin.hpp"
#include "view/output.hpp"
#include "script/events.hpp"
#include "seat/cursor.hpp"

namespace ura {

namespace {

  void handle_new_session_lock(hierro::World& world, wlr_session_lock_v1* lock);
  void handle_session_lock_unlock(hierro::World& world, SessionLock* lock);
  void handle_session_lock_destroy(hierro::World& world, SessionLock* lock);
  void handle_session_lock_new_surface(
    hierro::World& world,
    wlr_session_lock_surface_v1* surface
  );
  void
  handle_session_lock_surface_commit(hierro::World& world, entt::entity entity);
  void handle_session_lock_surface_destroy(
    hierro::World& world,
    entt::entity entity
  );

} // namespace

namespace session_lock {

  entt::entity
  spawn(hierro::World& world, wlr_session_lock_surface_v1* surface) {
    if (!surface)
      return entt::null;
    auto entity = world.spawn();
    auto output_entity = output::find_by_wlr(world, surface->output);
    world.emplace<SessionLockSurface>(
      entity,
      SessionLockSurface { .surface = surface, .output = output_entity }
    );
    auto data = entity_to_userdata(entity);
    surface->data = data;
    surface->surface->data = data;
    if (output_entity != entt::null)
      world.get_mut<Output>(output_entity).session_lock_surface = entity;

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

    auto& signals = world.get_mut<SessionLockSurface>(entity).listeners;
    signals.connect(&surface->events.destroy, [&world, entity] {
      handle_session_lock_surface_destroy(world, entity);
    });
    signals.connect(&surface->surface->events.commit, [&world, entity] {
      handle_session_lock_surface_commit(world, entity);
    });
    signals.connect(&surface->surface->events.map, [&world, entity] {
      handle_session_lock_surface_commit(world, entity);
    });
    signals.connect(&surface->surface->events.unmap, [&world, entity] {
      handle_session_lock_surface_commit(world, entity);
    });
    return entity;
  }

  entt::entity from_surface(hierro::World& world, wlr_surface* surface) {
    if (!surface)
      return entt::null;
    auto entity = entity_from_userdata(surface->data);
    return entity != entt::null && world.has<SessionLockSurface>(entity)
      ? entity
      : entt::null;
  }

  entt::entity from_id(hierro::World& world, uint64_t id) {
    auto entity = ura::from_id(id);
    return world.valid(entity) && world.has<SessionLockSurface>(entity)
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
    if (entity != entt::null && world.has<SessionLockSurface>(entity))
      return entity;
    return from_surface(world, surface->surface);
  }

  void focus(hierro::World& world, entt::entity entity) {
    (void)world;
    auto* lock = world.try_get_mut<SessionLockSurface>(entity);
    if (!lock || !lock->surface)
      return;
    auto keyboard = wlr_seat_get_keyboard(world.resource<SeatState>().seat);
    if (keyboard) {
      wlr_seat_keyboard_notify_enter(
        world.resource<SeatState>().seat,
        lock->surface->surface,
        keyboard->keycodes,
        keyboard->num_keycodes,
        &keyboard->modifiers
      );
    }
  }

  void update_scene_geometry(hierro::World& world, entt::entity entity) {
    auto* lock = world.try_get_mut<SessionLockSurface>(entity);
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
    auto* lock = world.try_get_mut<SessionLockSurface>(entity);
    if (!lock || !lock->surface)
      return;
    auto* out = lock->output != entt::null
      ? world.try_get_mut<Output>(lock->output)
      : nullptr;
    auto enabled =
      out && out->handle && (out->handle->enabled || out->dpms_off);
    world.resource<Scene>().set_visible(
      entity,
      enabled && lock->surface->surface->mapped
    );
  }

  void destroy(hierro::World& world, entt::entity entity) {
    auto* lock = world.try_get_mut<SessionLockSurface>(entity);
    if (!lock)
      return;
    lock->listeners = wlr::SignalGroup {};
    if (lock->output != entt::null) {
      auto* out = world.try_get_mut<Output>(lock->output);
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

namespace ura {
namespace {

  void restore_session_after_unlock(hierro::World& world, SessionLock* lock) {
    (void)lock;
    auto was_locked = world.resource<SeatState>().locked;
    world.resource<SeatState>().locked = false;
    world.resource<SeatState>().unfocus();
    world.resource<CursorState>().set_visible(true);
    world.resource<SeatState>().focus_lru();

    auto view = (world).view<Output>();
    for (auto output_entity : view) {
      auto lock_entity = view.get<Output>(output_entity).session_lock_surface;
      if (lock_entity != entt::null)
        world.resource<Scene>().set_visible(lock_entity, false);
    }
    request_all_output_frames(world, true);
    if (was_locked)
      emit_compositor_event(world, "session.unlock");
  }

} // namespace

namespace {

  void handle_new_session_lock(
    hierro::World& world,
    wlr_session_lock_v1* session_lock
  ) {
    // One lock at a time: a second locker must not stack lock surfaces or
    // fight over the seat restore path.
    if (!world.resource<SessionLockProtocolState>().locks.empty()) {
      wlr_session_lock_v1_destroy(session_lock);
      return;
    }
    auto lock = std::make_unique<SessionLock>();
    lock->lock = session_lock;
    auto* raw = lock.get();
    raw->signals.connect<wlr_session_lock_surface_v1>(
      &session_lock->events.new_surface,
      [&world](wlr_session_lock_surface_v1* surface) {
        handle_session_lock_new_surface(world, surface);
      }
    );
    raw->signals.connect(&session_lock->events.unlock, [&world, raw] {
      handle_session_lock_unlock(world, raw);
    });
    raw->signals.connect(&session_lock->events.destroy, [&world, raw] {
      handle_session_lock_destroy(world, raw);
    });
    // Lock the seat before telling the client: on the first lock the
    // session is blank immediately, and a locker that dies without
    // unlock must never expose the desktop (see destroy handler).
    const auto was_locked = world.resource<SeatState>().locked;
    world.resource<SeatState>().locked = true;
    world.resource<SeatState>().unfocus();
    world.resource<CursorState>().set_visible(false);
    request_all_output_frames(world, true);
    if (!was_locked)
      emit_compositor_event(world, "session.lock");
    world.resource<SessionLockProtocolState>().locks.push_back(std::move(lock));
    wlr_session_lock_v1_send_locked(session_lock);
  }

  void handle_session_lock_destroy(hierro::World& world, SessionLock* lock) {
    // The lock client went away without unlock() (crash/kill). Per
    // ext-session-lock-v1 the session must stay locked on a blank
    // screen; only handle_session_lock_unlock() may restore it. Drop
    // the dead lock so a recovery locker can acquire a fresh one.
    auto& locks = world.resource<SessionLockProtocolState>().locks;
    std::erase_if(locks, [lock](const auto& value) {
      return value.get() == lock;
    });
    if (world.resource<SeatState>().locked) {
      world.resource<SeatState>().unfocus();
      world.resource<CursorState>().set_visible(false);
      request_all_output_frames(world, true);
    }
  }

  void handle_session_lock_unlock(hierro::World& world, SessionLock* lock) {
    restore_session_after_unlock(world, lock);
  }

  void handle_session_lock_new_surface(
    hierro::World& world,
    wlr_session_lock_surface_v1* surface
  ) {
    auto output_entity = output::find_by_wlr(world, surface->output);
    if (output_entity == entt::null)
      return;

    auto entity = session_lock::spawn(world, surface);
    if (entity == entt::null)
      return;

    world.resource<SeatState>().unfocus();
    session_lock::focus(world, entity);
    request_all_output_frames(world, true);
  }

  void handle_session_lock_surface_commit(
    hierro::World& world,
    entt::entity entity
  ) {
    auto* lock = (world).try_get_mut<SessionLockSurface>(entity);
    if (!lock)
      return;

    if (lock->surface && lock->surface->surface) {
      auto* scene = &world.resource<Scene>();
      session_lock::update_scene_geometry(world, entity);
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
      session_lock::update_visibility(world, entity);
      // The lock surface is the only keyboard target while locked: take
      // focus as soon as it maps so typing works without another event.
      if (lock->surface->surface->mapped)
        session_lock::focus(world, entity);
    }

    auto* out = lock->output != entt::null
      ? (world).try_get_mut<Output>(lock->output)
      : nullptr;
    if (!out || !out->handle || !out->handle->enabled) {
      request_all_output_frames(world, true);
      return;
    }
    request_output_frame(world, lock->output);
  }

  void handle_session_lock_surface_destroy(
    hierro::World& world,
    entt::entity entity
  ) {
    auto* lock = (world).try_get_mut<SessionLockSurface>(entity);
    if (lock && lock->surface)
      world.resource<Scene>().set_visible(entity, false);
    session_lock::destroy(world, entity);
  }

} // namespace

namespace session_lock {

  void
  install_protocols(hierro::World& world, SessionLockProtocolState& state) {
    state.signals.connect<wlr_session_lock_v1>(
      &state.session_lock_manager->events.new_lock,
      [&world](wlr_session_lock_v1* lock) {
        handle_new_session_lock(world, lock);
      }
    );
  }

} // namespace session_lock

} // namespace ura
