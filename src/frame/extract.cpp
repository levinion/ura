#include "frame/extract.hpp"

#include <array>
#include <cmath>
#include <string_view>
#include <vector>

#include "seat/seat_state.hpp"
#include "core/entity.hpp"
#include "scene/scene.hpp"
#include "seat/seat.hpp"
#include "seat/text_input.hpp"
#include "util/rgb.hpp"
#include "view/layer_shell.hpp"
#include "view/output.hpp"
#include "view/session_lock.hpp"
#include "view/toplevel.hpp"
#include "view/frozen_surface_store.hpp"
#include "core/world_context.hpp"
#include "internal/wlr_headers.hpp"

namespace ura {

void extract_render_scene(hierro::World& world, FrameScene& out) {
  (void)world;
  RenderSceneExtractor extractor;
  extractor.build(out);
}

namespace {

  int scaled_edge(double origin, double local, double scale) {
    return static_cast<int>(std::lround(origin + local * scale));
  }

  const EffectInstance& empty_effect() {
    static const EffectInstance empty;
    return empty;
  }

  const EffectInstance& effect_of(const Scene& scene, entt::entity entity) {
    auto* effect = scene.try_get<ShaderEffect>(entity);
    return effect ? effect->effect : empty_effect();
  }

} // namespace

void RenderSceneExtractor::collect_surface_cb(
  wlr_surface* surface,
  int sx,
  int sy,
  void* data
) {
  auto* context = static_cast<EmitContext*>(data);
  if (!surface->mapped)
    return;

  auto* state = &surface->current;
  if (state->width <= 0 || state->height <= 0)
    return;

  auto* texture = wlr_surface_get_texture(surface);
  if (!texture)
    return;

  auto local_x = static_cast<double>(sx) + context->offset_x;
  auto local_y = static_cast<double>(sy) + context->offset_y;
  auto left = scaled_edge(context->bounds_x, local_x, context->scale_x);
  auto top = scaled_edge(context->bounds_y, local_y, context->scale_y);
  auto right = scaled_edge(
    context->bounds_x,
    local_x + static_cast<double>(state->width),
    context->scale_x
  );
  auto bottom = scaled_edge(
    context->bounds_y,
    local_y + static_cast<double>(state->height),
    context->scale_y
  );

  FrameSurface item {
    .surface = surface,
    .texture = texture,
    .dst_box = {
      left,
      top,
      std::max(1, right - left),
      std::max(1, bottom - top),
    },
    .transform = state->transform,
    .opacity = 1.f,
    .seq = state->seq,
    .effect = context->effect ? *context->effect : empty_effect(),
    .rotation = context->rotation,
    .rotation_center_x = context->rotation_center_x,
    .rotation_center_y = context->rotation_center_y,
    .owner = context->owner,
  };
  wlr_surface_get_buffer_source_box(surface, &item.src_box);

  if (auto* alpha = wlr_alpha_modifier_v1_get_surface_state(surface))
    item.opacity = alpha->multiplier;

  if (auto* sync = wlr_linux_drm_syncobj_v1_get_surface_state(surface)) {
    item.wait_timeline = sync->acquire_timeline;
    item.wait_point = sync->acquire_point;
  }

  context->scene->append_surface(std::move(item));
}

void RenderSceneExtractor::emit_toplevel_borders(
  FrameScene& out,
  const Toplevel& toplevel,
  const SceneNode& node,
  const EffectInstance& effect
) {
  auto color = util::hex2rgba(toplevel.border_color);
  if (!color || (*color)[3] <= 0.f)
    return;

  auto width = static_cast<int>(toplevel.border_width());
  if (width <= 0)
    return;

  auto x = static_cast<int>(std::lround(node.bounds.x));
  auto y = static_cast<int>(std::lround(node.bounds.y));
  auto w = static_cast<int>(std::lround(node.bounds.width));
  auto h = static_cast<int>(std::lround(node.bounds.height));
  auto owner = toplevel.id();
  auto add = [&](int bx, int by, int bw, int bh, int index) {
    out.append_rect(
      FrameRect {
        .dst_box = { x + bx, y + by, bw, bh },
        .color = *color,
        .owner = owner,
        .index = index,
        .effect = effect,
        .rotation = node.rotation,
        .rotation_center_x = node.bounds.x + node.bounds.width / 2.0,
        .rotation_center_y = node.bounds.y + node.bounds.height / 2.0,
      }
    );
  };

  add(-width, -width, w + 2 * width, width, 0);
  add(w, -width, width, h + 2 * width, 1);
  add(-width, h, w + 2 * width, width, 2);
  add(-width, -width, width, h + 2 * width, 3);
}

void RenderSceneExtractor::emit_toplevel(
  FrameScene& out,
  const Scene& scene,
  entt::entity entity
) {
  auto* toplevel = world().registry().try_get<Toplevel>(entity);
  if (!toplevel || !toplevel->mapped())
    return;

  auto surface_start = out.surfaces.size();
  auto& node = scene.get<SceneNode>(entity);
  auto& content = scene.get<SurfaceContent>(entity);
  auto& effect = effect_of(scene, entity);
  auto& bounds = node.bounds;
  auto scale_x = content.geometry.width > 0
    ? bounds.width / static_cast<double>(content.geometry.width)
    : 1.0;
  auto scale_y = content.geometry.height > 0
    ? bounds.height / static_cast<double>(content.geometry.height)
    : 1.0;

  EmitContext context {
    .scene = &out,
    .bounds_x = bounds.x,
    .bounds_y = bounds.y,
    .scale_x = scale_x,
    .scale_y = scale_y,
    .offset_x = -static_cast<double>(content.geometry.x),
    .offset_y = -static_cast<double>(content.geometry.y),
    .effect = &effect,
    .rotation = node.rotation,
    .rotation_center_x = bounds.x + bounds.width / 2.0,
    .rotation_center_y = bounds.y + bounds.height / 2.0,
    .owner = toplevel->id(),
  };
  wlr_surface_for_each_surface(
    toplevel->handle->base->surface,
    collect_surface_cb,
    &context
  );
  emit_toplevel_borders(out, *toplevel, node, effect);
  wlr_xdg_surface_for_each_popup_surface(
    toplevel->handle->base,
    collect_surface_cb,
    &context
  );

  // Input method popups sit above the regular xdg surface tree.
  for (auto* popup : text_input_state().popups) {
    if (popup->parent != toplevel->entity)
      continue;
    auto* surface = popup->popup_surface->surface;
    if (!surface->mapped)
      continue;
    EmitContext popup_context {
      .scene = &out,
      .bounds_x = bounds.x,
      .bounds_y = bounds.y,
      .scale_x = scale_x,
      .scale_y = scale_y,
      .offset_x = static_cast<double>(popup->geometry.x),
      .offset_y = static_cast<double>(popup->geometry.y),
      .effect = &effect,
      .rotation = node.rotation,
      .rotation_center_x = bounds.x + bounds.width / 2.0,
      .rotation_center_y = bounds.y + bounds.height / 2.0,
      .owner = toplevel->id(),
    };
    wlr_surface_for_each_surface(surface, collect_surface_cb, &popup_context);
  }

  auto fullscreen = toplevel->is_fullscreen();
  for (std::size_t i = surface_start; i < out.surfaces.size(); ++i)
    out.surfaces[i].allow_direct_scanout = fullscreen;
}

void RenderSceneExtractor::emit_layer_shell(
  FrameScene& out,
  const Scene& scene,
  entt::entity entity
) {
  auto* layer_shell = world().registry().try_get<LayerShell>(entity);
  if (!layer_shell || !layer_shell->surface || !layer_shell->surface->surface)
    return;
  if (!layer_shell->surface->surface->mapped)
    return;

  auto previous_size = out.surfaces.size();
  auto& node = scene.get<SceneNode>(entity);
  auto& content = scene.get<SurfaceContent>(entity);
  auto& effect = effect_of(scene, entity);
  auto& bounds = node.bounds;
  auto scale_x = content.geometry.width > 0
    ? bounds.width / static_cast<double>(content.geometry.width)
    : 1.0;
  auto scale_y = content.geometry.height > 0
    ? bounds.height / static_cast<double>(content.geometry.height)
    : 1.0;
  EmitContext context {
    .scene = &out,
    .bounds_x = bounds.x,
    .bounds_y = bounds.y,
    .scale_x = scale_x,
    .scale_y = scale_y,
    .effect = &effect,
    .rotation = node.rotation,
    .rotation_center_x = bounds.x + bounds.width / 2.0,
    .rotation_center_y = bounds.y + bounds.height / 2.0,
    .owner = EntityRegistry::to_id(entity),
  };
  wlr_layer_surface_v1_for_each_surface(
    layer_shell->surface,
    collect_surface_cb,
    &context
  );
  for (std::size_t i = previous_size; i < out.surfaces.size(); ++i) {
    out.surfaces[i].output_name = layer_shell->output_name;
    out.surfaces[i].allow_direct_scanout = true;
  }
}

void RenderSceneExtractor::emit_session_lock(
  FrameScene& out,
  const Scene& scene,
  entt::entity entity
) {
  auto* session_lock = world().registry().try_get<SessionLockSurface>(entity);
  if (
    !session_lock || session_lock->output == entt::null
    || !session_lock->surface || !session_lock->surface->surface->mapped
  )
    return;

  auto previous_size = out.surfaces.size();
  auto* node = scene.try_get<SceneNode>(entity);
  auto bounds = node ? node->bounds : Rect<double> {};
  EmitContext context {
    .scene = &out,
    .bounds_x = bounds.x,
    .bounds_y = bounds.y,
    .effect = nullptr,
  };
  wlr_surface_for_each_surface(
    session_lock->surface->surface,
    collect_surface_cb,
    &context
  );
  auto* output = world().registry().try_get<Output>(session_lock->output);
  for (std::size_t i = previous_size; i < out.surfaces.size(); ++i) {
    out.surfaces[i].output_name = output ? output->name : std::string_view {};
    out.surfaces[i].lock_surface = true;
    out.surfaces[i].allow_direct_scanout = true;
  }
}

void RenderSceneExtractor::emit_frozen(
  FrameScene& out,
  const Scene& scene,
  entt::entity entity,
  uint64_t resource_id
) {
  auto* resource = frozen_surface_store().render_target(resource_id);
  if (!resource)
    return;

  auto& node = scene.get<SceneNode>(entity);
  auto& content = scene.get<SurfaceContent>(entity);
  auto& effect = effect_of(scene, entity);
  auto* opacity = scene.try_get<Opacity>(entity);
  auto& bounds = node.bounds;
  auto scale_x = content.geometry.width > 0
    ? bounds.width / static_cast<double>(content.geometry.width)
    : 1.0;
  auto scale_y = content.geometry.height > 0
    ? bounds.height / static_cast<double>(content.geometry.height)
    : 1.0;

  for (auto& frozen : resource->surfaces) {
    if (!frozen.texture)
      continue;

    auto left = scaled_edge(bounds.x, frozen.dst_box.x, scale_x);
    auto top = scaled_edge(bounds.y, frozen.dst_box.y, scale_y);
    auto right = scaled_edge(
      bounds.x,
      static_cast<double>(frozen.dst_box.x + frozen.dst_box.width),
      scale_x
    );
    auto bottom = scaled_edge(
      bounds.y,
      static_cast<double>(frozen.dst_box.y + frozen.dst_box.height),
      scale_y
    );

    out.append_surface(
      FrameSurface {
        .surface = nullptr,
        .texture = frozen.texture,
        .src_box = frozen.src_box,
        .dst_box = {
          left,
          top,
          std::max(1, right - left),
          std::max(1, bottom - top),
        },
        .transform = frozen.transform,
        .opacity = frozen.opacity * (opacity ? opacity->value : 1.f),
        .seq = 0,
        .content_id = frozen.content_id,
        .effect = effect,
        .rotation = node.rotation,
        .rotation_center_x = bounds.x + bounds.width / 2.0,
        .rotation_center_y = bounds.y + bounds.height / 2.0,
        .owner = EntityRegistry::to_id(entity),
      }
    );
  }
}

void RenderSceneExtractor::emit_entity(
  FrameScene& out,
  const Scene& scene,
  entt::entity entity,
  SceneRole role
) {
  auto* target = scene.try_get<RenderTarget>(entity);
  if (target && target->resource != 0) {
    emit_frozen(out, scene, entity, target->resource);
    return;
  }

  if (role == SceneRole::Toplevel)
    emit_toplevel(out, scene, entity);
  else if (role == SceneRole::LayerShell)
    emit_layer_shell(out, scene, entity);
  else if (role == SceneRole::SessionLock)
    emit_session_lock(out, scene, entity);
}

void RenderSceneExtractor::build(FrameScene& out) {
  out.clear();

  out.locked = seat_state().locked;

  auto* scene = world().try_resource<Scene>();
  if (!scene)
    return;
  auto& order = scene->ordered_entities();
  out.surfaces.reserve(out.surfaces.size() + order.size());
  out.rects.reserve(out.rects.size() + order.size());
  out.operations.reserve(out.operations.size() + order.size());
  for (auto entity : order) {
    auto role = scene->role_of(entity);
    auto is_lock = role == SceneRole::SessionLock;
    // A locked seat renders lock surfaces only. Keeping this gate in the
    // planner/world boundary prevents any normal scene node from leaking
    // through during or after a lock transition.
    if (out.locked != is_lock)
      continue;
    auto* visibility = scene->try_get<Visibility>(entity);
    if (!visibility || !visibility->visible || visibility->occluded)
      continue;
    ++out.items;
    emit_entity(out, *scene, entity, role);
  }
}

} // namespace ura
