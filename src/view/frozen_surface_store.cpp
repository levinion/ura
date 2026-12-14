#include "view/frozen_surface_store.hpp"
#include "core/entity.hpp"
#include "core/wlr_headers.hpp"
#include "render/renderer.hpp"
#include "scene/animator.hpp"
#include "scene/components.hpp"
#include "scene/scene.hpp"
#include "view/toplevel.hpp"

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

    auto* render_state = context->store->world
      ? context->store->world->try_resource<RenderState>()
      : nullptr;
    if (!render_state || !render_state->renderer)
      return;
    auto* buffer = surface->buffer->source ? surface->buffer->source
                                           : &surface->buffer->base;
    auto* texture = wlr_texture_from_buffer(render_state->renderer, buffer);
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

bool FrozenSurfaceStore::spawn_close_animation(
  hierro::World& world,
  Toplevel& toplevel,
  const Rect<double>& to,
  const AnimationOptions& options
) {
  if (
    options.duration.count() <= 0 || !toplevel.mapped() || !toplevel.handle
    || !toplevel.handle->base || !toplevel.handle->base->surface
  )
    return false;

  auto* scene = world.try_resource<Scene>();
  auto* animations = world.try_resource<Animator>();
  if (!scene || !animations)
    return false;

  animations->settle(toplevel.entity);
  auto content = toplevel.content();
  auto target = this->capture_surface(
    toplevel.handle->base->surface,
    content.geometry.x,
    content.geometry.y
  );
  if (target == 0)
    return false;

  auto node = toplevel.node();
  auto ghost = spawn_entity(world);
  world.emplace_or_replace<WindowLayout>(ghost, toplevel.layout());
  world.emplace_or_replace<SurfaceContent>(ghost, content);
  world.emplace_or_replace<SceneNode>(ghost, node);
  world.emplace_or_replace<Visibility>(ghost, Visibility { .visible = true });
  world.emplace_or_replace<ZOrder>(ghost, toplevel.z_order());
  world.emplace_or_replace<Opacity>(ghost, toplevel.opacity());
  world.emplace_or_replace<RenderTarget>(
    ghost,
    RenderTarget { .resource = target }
  );
  world.emplace_or_replace<WindowTransition>(ghost, WindowTransition {});
  world.emplace_or_replace<WindowAnimation>(ghost, WindowAnimation {});
  scene->invalidate();

  animations->animate_from(ghost, node.bounds, to, options);
  if (
    auto* animation = world.try_get_mut<WindowAnimation>(ghost);
    animation && animation->running
  ) {
    animation->destroy_on_finish = true;
    return true;
  }
  this->destroy_scene_entity(world, ghost);
  return false;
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
  auto& registry = world;
  if (!registry.valid(entity))
    return;
  if (auto* target = registry.try_get_mut<RenderTarget>(entity))
    this->release_render_target(target->resource);
  if (auto* scene = world.try_resource<Scene>()) {
    scene->destroy(entity);
    return;
  }
  registry.despawn(entity);
  world.trigger(SceneDirtyEvent {});
}

} // namespace ura
