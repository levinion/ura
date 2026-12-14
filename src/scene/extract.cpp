#include "scene/extract.hpp"
#include <array>
#include <cmath>
#include <string_view>
#include <vector>
#include "seat/seat.hpp"
#include "core/entity.hpp"
#include "scene/scene.hpp"
#include "seat/text_input.hpp"
#include "util/rect.hpp"
#include "view/layer_shell.hpp"
#include "view/output.hpp"
#include "view/session_lock.hpp"
#include "view/toplevel.hpp"
#include "view/frozen_surface_store.hpp"
#include "core/wlr_headers.hpp"

namespace ura {

void extract_render_scene(hierro::World& world, FrameScene& out) {
  (void)world;
  RenderSceneExtractor extractor;
  extractor.build(world, out);
}

namespace {

  int scaled_edge(double origin, double local, double scale) {
    return static_cast<int>(std::lround(origin + local * scale));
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
    .rotation = context->rotation,
    .rotation_center_x = context->rotation_center_x,
    .rotation_center_y = context->rotation_center_y,
    .owner = context->owner,
  };
  wlr_surface_get_buffer_source_box(surface, &item.src_box);

  // Effective damage is in surface-local logical coordinates. A rotated
  // surface maps its damage through a rotated quad, so fall back to the
  // whole dst_box there instead of reporting a bogus local box.
  item.damage_origin_x = context->bounds_x + local_x * context->scale_x;
  item.damage_origin_y = context->bounds_y + local_y * context->scale_y;
  item.damage_scale_x = context->scale_x;
  item.damage_scale_y = context->scale_y;
  if (context->rotation == 0.f) {
    pixman_region32_t effective;
    pixman_region32_init(&effective);
    wlr_surface_get_effective_damage(surface, &effective);
    int damage_count = 0;
    const auto* damage_rects =
      pixman_region32_rectangles(&effective, &damage_count);
    item.has_surface_damage = true;
    item.surface_damage.reserve(static_cast<size_t>(damage_count));
    for (int i = 0; i < damage_count; i++) {
      const auto& rect = damage_rects[i];
      wlr_box box {
        .x = scaled_edge(
          context->bounds_x,
          local_x + static_cast<double>(rect.x1),
          context->scale_x
        ),
        .y = scaled_edge(
          context->bounds_y,
          local_y + static_cast<double>(rect.y1),
          context->scale_y
        ),
        .width = 0,
        .height = 0,
      };
      const int box_right = scaled_edge(
        context->bounds_x,
        local_x + static_cast<double>(rect.x2),
        context->scale_x
      );
      const int box_bottom = scaled_edge(
        context->bounds_y,
        local_y + static_cast<double>(rect.y2),
        context->scale_y
      );
      box.width = box_right - box.x;
      box.height = box_bottom - box.y;
      if (box.width <= 0 || box.height <= 0)
        continue;
      wlr_box clipped;
      if (wlr_box_intersection(&clipped, &box, &item.dst_box))
        item.surface_damage.push_back(clipped);
    }
    pixman_region32_fini(&effective);
  }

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
  float radius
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
  if (radius > 0.f) {
    // One hollow rounded rect instead of four square strips: a solid
    // backing rect would show through semi-transparent windows, and a
    // single quad keeps rotated borders crisp.
    out.append_rect(
      FrameRect {
        .dst_box = { x - width, y - width, w + 2 * width, h + 2 * width },
        .color = *color,
        .corner_radius = radius + static_cast<float>(width),
        .border_width = static_cast<float>(width),
        .owner = owner,
        .index = 0,
        .rotation = node.rotation,
        .rotation_center_x = node.bounds.x + node.bounds.width / 2.0,
        .rotation_center_y = node.bounds.y + node.bounds.height / 2.0,
      }
    );
    return;
  }
  auto add = [&](int bx, int by, int bw, int bh, int index) {
    out.append_rect(
      FrameRect {
        .dst_box = { x + bx, y + by, bw, bh },
        .color = *color,
        .owner = owner,
        .index = index,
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
  hierro::World& world,
  FrameScene& out,
  const Scene& scene,
  entt::entity entity
) {
  auto* toplevel = world.try_get_mut<Toplevel>(entity);
  if (!toplevel || !toplevel->mapped())
    return;

  auto surface_start = out.surfaces.size();
  auto& node = scene.get<SceneNode>(entity);
  auto& content = scene.get<SurfaceContent>(entity);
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
  const float corner_radius = toplevel->is_fullscreen()
    ? 0.f
    : std::max(0.f, toplevel->corner_radius());
  auto rect_start = out.rects.size();
  emit_toplevel_borders(out, *toplevel, node, corner_radius);
  wlr_xdg_surface_for_each_popup_surface(
    toplevel->handle->base,
    collect_surface_cb,
    &context
  );

  // Input method popups sit above the regular xdg surface tree.
  for (const auto& popup : world.resource<TextInputState>().popups) {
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

  if (corner_radius > 0.f && surface_start < out.surfaces.size()) {
    // Only the root surface is rounded; popups keep square corners.
    out.surfaces[surface_start].corner_radius = corner_radius;
    out.surfaces[surface_start].allow_direct_scanout = false;
  }

  // Pin this toplevel to its single visible output when its tags are
  // selected on exactly one output, so a window scrolled past that
  // output's edge can never bleed onto a neighboring monitor (the
  // planner's box intersection alone would draw the overlap there).
  // Windows visible on several outputs keep the empty name and are
  // culled per output by box intersection.
  std::string_view pinned_output {};
  std::size_t visible_outputs = 0;
  {
    auto outputs = world.view<Output, OutputTags>();
    for (auto output_entity : outputs) {
      auto& output_tags = outputs.get<OutputTags>(output_entity);
      bool selected = false;
      for (const auto& tag : output_tags.values)
        if (toplevel->tags().contains(tag)) {
          selected = true;
          break;
        }
      if (selected) {
        ++visible_outputs;
        pinned_output = outputs.get<Output>(output_entity).name;
      }
    }
  }
  if (visible_outputs == 1) {
    for (std::size_t i = surface_start; i < out.surfaces.size(); ++i)
      out.surfaces[i].output_name = pinned_output;
    for (std::size_t i = rect_start; i < out.rects.size(); ++i)
      out.rects[i].output_name = pinned_output;
  }
}

void RenderSceneExtractor::emit_layer_shell(
  hierro::World& world,
  FrameScene& out,
  const Scene& scene,
  entt::entity entity
) {
  auto* layer_shell = world.try_get_mut<LayerShell>(entity);
  if (!layer_shell || !layer_shell->surface || !layer_shell->surface->surface)
    return;
  if (!layer_shell->surface->surface->mapped)
    return;

  auto previous_size = out.surfaces.size();
  auto& node = scene.get<SceneNode>(entity);
  auto& content = scene.get<SurfaceContent>(entity);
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
    .rotation = node.rotation,
    .rotation_center_x = bounds.x + bounds.width / 2.0,
    .rotation_center_y = bounds.y + bounds.height / 2.0,
    .owner = to_id(entity),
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
  hierro::World& world,
  FrameScene& out,
  const Scene& scene,
  entt::entity entity
) {
  auto* session_lock = world.try_get_mut<SessionLockSurface>(entity);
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
  };
  wlr_surface_for_each_surface(
    session_lock->surface->surface,
    collect_surface_cb,
    &context
  );
  auto* output = world.try_get_mut<Output>(session_lock->output);
  for (std::size_t i = previous_size; i < out.surfaces.size(); ++i) {
    out.surfaces[i].output_name = output ? output->name : std::string_view {};
    out.surfaces[i].lock_surface = true;
    out.surfaces[i].allow_direct_scanout = true;
  }
}

void RenderSceneExtractor::emit_frozen(
  hierro::World& world,
  FrameScene& out,
  const Scene& scene,
  entt::entity entity,
  uint64_t resource_id
) {
  auto* resource =
    world.resource<FrozenSurfaceStore>().render_target(resource_id);
  if (!resource)
    return;

  auto& node = scene.get<SceneNode>(entity);
  auto& content = scene.get<SurfaceContent>(entity);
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
        .rotation = node.rotation,
        .rotation_center_x = bounds.x + bounds.width / 2.0,
        .rotation_center_y = bounds.y + bounds.height / 2.0,
        .owner = to_id(entity),
      }
    );
  }
}

void RenderSceneExtractor::emit_entity(
  hierro::World& world,
  FrameScene& out,
  const Scene& scene,
  entt::entity entity,
  SceneRole role
) {
  auto* target = scene.try_get<RenderTarget>(entity);
  if (target && target->resource != 0) {
    emit_frozen(world, out, scene, entity, target->resource);
    return;
  }

  if (role == SceneRole::Toplevel)
    emit_toplevel(world, out, scene, entity);
  else if (role == SceneRole::LayerShell)
    emit_layer_shell(world, out, scene, entity);
  else if (role == SceneRole::SessionLock)
    emit_session_lock(world, out, scene, entity);
}

void RenderSceneExtractor::build(hierro::World& world, FrameScene& out) {
  out.clear();

  out.locked = world.resource<SeatState>().locked;

  auto* scene = world.try_resource<Scene>();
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
    emit_entity(world, out, *scene, entity, role);
  }
}

} // namespace ura
