#include "core/teardown.hpp"

#include "core/entity.hpp"
#include "core/ipc_state.hpp"
#include "core/lua_state.hpp"
#include "core/runtime_state.hpp"
#include "internal/wlr_headers.hpp"
#include "render/effect_registry.hpp"
#include "render_state.hpp"
#include "seat/seat.hpp"
#include "seat/seat_state.hpp"
#include "shell_state.hpp"
#include "view/output.hpp"
#include "view/scene_state.hpp"
#include "view/view.hpp"
#include "wayland_state.hpp"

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
  auto* scene = this->world->try_resource<SceneState>();
  auto* seat = this->world->try_resource<SeatState>();
  auto* runtime = this->world->try_resource<RuntimeState>();

  if (scene && scene->view && scene->view->frame_scheduler)
    scene->view->frame_scheduler->shutdown();

  if (wayland && wayland->display)
    wl_display_destroy_clients(wayland->display);

  if (scene && scene->view) {
    scene->view->clear_render_targets();
    while (!scene->view->outputs.empty()) {
      auto* output = scene->view->outputs.begin()->second;
      output->destroy();
      delete output;
    }
  }

  if (wayland)
    wayland->ext_workspace.reset();

  if (seat && seat->seat && seat->seat->cursor)
    seat->seat->cursor->destroy();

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
  if (scene)
    scene->view.reset();
  if (seat)
    seat->seat.reset();
  if (auto* effects = this->world->try_resource<EffectRegistry>())
    effects->clear();
  if (auto* entities = this->world->try_resource<UraEntityRegistry>())
    entities->clear();
  if (auto* lua = this->world->try_resource<LuaState>())
    lua->lua.reset();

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
