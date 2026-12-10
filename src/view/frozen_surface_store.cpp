#include "view/frozen_surface_store.hpp"

#include "core/entity.hpp"
#include "render/renderer.hpp"
#include "scene/scene.hpp"
#include "scene/components.hpp"
#include "core/wlr_headers.hpp"

namespace ura {

namespace {

  struct CaptureContext {
    FrozenSurfaceStore* store = nullptr;
    RenderTargetResource* resource = nullptr;
    int window_x = 0;
    int window_y = 0;
  };

  void capture_surface_cb(wlr_surface* surface, int sx, int sy, void* data) {
    auto* context = static_cast<CaptureContext*>(data);
    // unmap() runs after wlr_surface.mapped has been cleared, so do not
    // filter on that flag here. The buffer is still attached during a close.
    if (!surface || !surface->buffer)
      return;

    auto* buffer = surface->buffer->source ? surface->buffer->source
                                           : &surface->buffer->base;
    auto* texture = wlr_texture_from_buffer(
      context->store->world->resource<RenderState>().renderer,
      buffer
    );
    if (!texture)
      return;

    auto* state = &surface->current;
    FrozenSurface frozen {
      .texture = texture,
      .dst_box = {
        sx - context->window_x,
        sy - context->window_y,
        state->width,
        state->height,
      },
      .transform = state->transform,
      .opacity = 1.f,
      .content_id = context->store->allocate_content_id(),
    };
    wlr_surface_get_buffer_source_box(surface, &frozen.src_box);

    if (auto* alpha = wlr_alpha_modifier_v1_get_surface_state(surface))
      frozen.opacity = alpha->multiplier;

    context->resource->surfaces.push_back(frozen);
  }

} // namespace

uint64_t FrozenSurfaceStore::capture_surface(
  wlr_surface* surface,
  int window_x,
  int window_y
) {
  if (!surface)
    return 0;

  RenderTargetResource resource;
  CaptureContext context {
    .store = this,
    .resource = &resource,
    .window_x = window_x,
    .window_y = window_y,
  };
  wlr_surface_for_each_surface(surface, capture_surface_cb, &context);
  if (resource.surfaces.empty())
    return 0;

  auto handle = this->next_render_target++;
  this->render_targets[handle] = std::move(resource);
  return handle;
}

uint64_t FrozenSurfaceStore::allocate_content_id() {
  return this->next_content_id++;
}

const RenderTargetResource*
FrozenSurfaceStore::render_target(uint64_t handle) const {
  auto it = this->render_targets.find(handle);
  return it == this->render_targets.end() ? nullptr : &it->second;
}

void FrozenSurfaceStore::release_render_target(uint64_t handle) {
  auto it = this->render_targets.find(handle);
  if (it == this->render_targets.end())
    return;
  for (auto& surface : it->second.surfaces) {
    if (surface.texture)
      wlr_texture_destroy(surface.texture);
  }
  this->render_targets.erase(it);
}

void FrozenSurfaceStore::clear() {
  for (auto& [handle, resource] : this->render_targets) {
    for (auto& surface : resource.surfaces) {
      if (surface.texture)
        wlr_texture_destroy(surface.texture);
    }
  }
  this->render_targets.clear();
}

void FrozenSurfaceStore::destroy_scene_entity(
  hierro::World& world,
  entt::entity entity
) {
  auto& registry = world.registry();
  if (!registry.valid(entity))
    return;
  if (auto* target = registry.try_get<RenderTarget>(entity))
    this->release_render_target(target->resource);
  if (auto* scene = world.try_resource<Scene>()) {
    scene->destroy(entity);
    return;
  }
  registry.destroy(entity);
  world.trigger(SceneDirtyEvent {});
}

} // namespace ura
