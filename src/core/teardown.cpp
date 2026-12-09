#include "core/teardown.hpp"

#include "core/entity.hpp"
#include "core/ipc_state.hpp"
#include "core/lua_state.hpp"
#include "core/runtime_state.hpp"
#include "internal/wlr_headers.hpp"
#include "render/effect_registry.hpp"
#include "render/render_state.hpp"
#include "seat/cursor.hpp"
#include "seat/keyboard.hpp"
#include "seat/pointer.hpp"
#include "seat/tablet.hpp"
#include "seat/seat.hpp"
#include "seat/seat_state.hpp"
#include "view/shell_state.hpp"
#include "view/output.hpp"
#include "view/toplevel.hpp"
#include "scene/frame_clock.hpp"
#include "scene/frame_scheduler.hpp"
#include "view/frozen_surface_store.hpp"
#include "view/surface_tracker.hpp"
#include "core/wayland_state.hpp"

namespace ura {

UraTeardown::UraTeardown(hierro::World& world) : world(&world), scope(world) {}

UraTeardown::~UraTeardown() {
  this->shutdown();
}

void UraTeardown::shutdown() {
  if (!this->active)
    return;
  this->active = false;
  this->teardown();
}

void UraTeardown::teardown() {
  auto* wayland = this->world->try_resource<WaylandState>();
  auto* render = this->world->try_resource<RenderState>();
  auto* seat = this->world->try_resource<SeatState>();
  auto* runtime = this->world->try_resource<RuntimeState>();
  auto* scheduler = this->world->try_resource<UraFrameScheduler>();
  auto* frozen = this->world->try_resource<FrozenSurfaceStore>();
  auto* tracker = this->world->try_resource<SurfaceTracker>();
  auto* frame_clock = this->world->try_resource<UraFrameClock>();
  auto* frame_epoch = this->world->try_resource<FrameEpoch>();

  if (scheduler)
    scheduler->shutdown();

  if (wayland && wayland->display)
    wl_display_destroy_clients(wayland->display);

  if (seat)
    seat->clear_idle_timeouts();

  std::vector<entt::entity> role_entities;
  for (auto entity : this->world->registry().view<Keyboard>())
    role_entities.push_back(entity);
  for (auto entity : this->world->registry().view<Pointer>())
    role_entities.push_back(entity);
  for (auto entity : this->world->registry().view<Tablet>())
    role_entities.push_back(entity);
  for (auto entity : this->world->registry().view<Toplevel>())
    role_entities.push_back(entity);
  for (auto entity : role_entities) {
    if (runtime && runtime->runtime)
      runtime->runtime->remove(entity_to_userdata(entity));
    if (this->world->registry().valid(entity))
      this->world->registry().destroy(entity);
  }

  std::vector<entt::entity> output_entities;
  for (auto entity : this->world->registry().view<Output>())
    output_entities.push_back(entity);
  for (auto entity : output_entities) output::destroy(*this->world, entity);
  if (frozen)
    frozen->clear();

  if (wayland)
    wayland->ext_workspace.reset();

  if (auto* cursor = this->world->try_resource<CursorState>())
    cursor->destroy();

  if (runtime && runtime->runtime)
    runtime->runtime->remove(nullptr);

  if (render) {
    if (render->allocator) {
      wlr_allocator_destroy(render->allocator);
      render->allocator = nullptr;
    }
    if (render->renderer) {
      wlr_renderer_destroy(render->renderer);
      render->renderer = nullptr;
    }
  }

  if (wayland && wayland->backend) {
    wlr_backend_destroy(wayland->backend);
    wayland->backend = nullptr;
  }

  // Reset owned state in dependency order. Do not erase World resources from
  // here: this object itself is a World resource and the map must not be
  // mutated while its destructor is running.
  if (tracker)
    tracker->clear();
  if (seat)
    seat->seat = nullptr;
  if (auto* effects = this->world->try_resource<EffectRegistry>())
    effects->clear();
  if (auto* entities = this->world->try_resource<UraEntityRegistry>())
    entities->clear();
  if (auto* lua = this->world->try_resource<LuaState>())
    lua->lua.reset();

  output_context_store().contexts.clear();
  if (frame_clock)
    frame_clock->reset();
  if (frame_epoch)
    frame_epoch->value = 0;

  if (wayland && wayland->display) {
    wl_display_destroy(wayland->display);
    wayland->display = nullptr;
  }

  if (runtime) {
    runtime->dispatcher.reset();
    runtime->runtime.reset();
    runtime->logger.reset();
  }
}

} // namespace ura
