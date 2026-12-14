#include "render/planner.hpp"
#include <algorithm>
#include <cmath>
#include <optional>
#include <utility>
#include <vector>
#include "core/wlr_headers.hpp"

namespace ura {

namespace {

  uint64_t surface_identity(wlr_surface* surface, uint64_t content_id) {
    return content_id != 0
      ? content_id
      : static_cast<uint64_t>(reinterpret_cast<uintptr_t>(surface));
  }

  bool same_box(const wlr_box& lhs, const wlr_box& rhs) {
    return lhs.x == rhs.x && lhs.y == rhs.y && lhs.width == rhs.width
      && lhs.height == rhs.height;
  }

  wlr_box rotated_box(
    const wlr_box& box,
    float rotation,
    double center_x,
    double center_y
  ) {
    if (rotation == 0.f)
      return box;

    auto c = std::cos(rotation);
    auto s = std::sin(rotation);
    auto rotate = [&](double x, double y) {
      auto dx = x - center_x;
      auto dy = y - center_y;
      auto rx = center_x + dx * c - dy * s;
      auto ry = center_y + dx * s + dy * c;
      return std::array<double, 2> { rx, ry };
    };
    auto p0 = rotate(box.x, box.y);
    auto p1 = rotate(box.x + box.width, box.y);
    auto p2 = rotate(box.x + box.width, box.y + box.height);
    auto p3 = rotate(box.x, box.y + box.height);
    auto left = std::min({ p0[0], p1[0], p2[0], p3[0] });
    auto top = std::min({ p0[1], p1[1], p2[1], p3[1] });
    auto right = std::max({ p0[0], p1[0], p2[0], p3[0] });
    auto bottom = std::max({ p0[1], p1[1], p2[1], p3[1] });
    int x = static_cast<int>(std::floor(left));
    int y = static_cast<int>(std::floor(top));
    int w = static_cast<int>(std::ceil(right)) - x;
    int h = static_cast<int>(std::ceil(bottom)) - y;
    return { x, y, w, h };
  }

  void add_damage(FramePlan& plan, const wlr_box& box) {
    wlr_box clipped;
    if (wlr_box_intersection(&clipped, &box, &plan.logical_box))
      plan.damage.push_back(clipped);
  }

  wlr_box surface_damage_box(const FrameSurface& surface) {
    auto box = rotated_box(
      surface.dst_box,
      surface.rotation,
      surface.rotation_center_x,
      surface.rotation_center_y
    );
    return box;
  }

  void append_surface(FramePlan& plan, FrameSurface surface) {
    plan.operations.push_back(
      FrameOperation {
        .kind = FrameOperationKind::Surface,
        .index = plan.surfaces.size(),
      }
    );
    plan.surfaces.push_back(std::move(surface));
  }

  void append_rect(FramePlan& plan, FrameRect rect) {
    plan.operations.push_back(
      FrameOperation {
        .kind = FrameOperationKind::Rect,
        .index = plan.rects.size(),
      }
    );
    plan.rects.push_back(std::move(rect));
  }

} // namespace

FramePlan build_frame_plan(
  const OutputFrameState& output,
  OutputCompositorState& state,
  const RenderScene& scene,
  FramePlan&& reuse
) {
  FramePlan plan = std::move(reuse);
  plan.output = output.native;
  plan.damage_ring = output.damage_ring;
  plan.render_timeline = nullptr;
  plan.render_point = 0;
  plan.logical_box = output.logical_box;
  // Never flash the desktop background color while a lock surface is waiting
  // for its first commit.
  plan.background_color = scene.locked
    ? std::array<float, 4> { { 0.f, 0.f, 0.f, 1.f } }
    : output.background_color;
  plan.locked = scene.locked;
  plan.surfaces.clear();
  plan.rects.clear();
  plan.operations.clear();
  plan.damage.clear();
  plan.full_redraw = false;
  plan.retained_buffers = nullptr;
  plan.allow_direct_scanout = false;
  if (
    !output.enabled || plan.logical_box.width <= 0
    || plan.logical_box.height <= 0
  )
    return plan;

  // A visible software cursor no longer forces a full redraw on every frame:
  // wlroots reports cursor movement through output->events.damage, so the
  // cursor is repainted from the damage ring like any other surface. Switching
  // between hardware and software cursors still repaints once.
  auto full_redraw = !state.initialized
    || !same_box(state.logical_box, plan.logical_box)
    || state.scale != output.scale || state.transform != output.transform
    || state.software_cursor != output.software_cursor
    || output.attach_render_locks > 0 || state.force_full_redraw;
  if (full_redraw) {
    plan.full_redraw = true;
    plan.damage.push_back(plan.logical_box);
  }

  for (auto& box : state.orphan_damage) add_damage(plan, box);

  for (auto& operation : scene.operations) {
    if (operation.kind == FrameOperationKind::Surface) {
      auto& source = scene.surfaces[operation.index];
      if (scene.locked && !source.lock_surface)
        continue;
      if (!source.output_name.empty() && source.output_name != output.name)
        continue;

      auto cull_box = rotated_box(
        source.dst_box,
        source.rotation,
        source.rotation_center_x,
        source.rotation_center_y
      );
      wlr_box intersection;
      if (!wlr_box_intersection(&intersection, &cull_box, &plan.logical_box))
        continue;

      auto surface = source;
      // A rounded surface can never be scanout-eligible: its corners
      // are transparent, so content behind them must stay composited.
      if (surface.corner_radius > 0.f)
        surface.allow_direct_scanout = false;
      plan.allow_direct_scanout |= surface.allow_direct_scanout;
      surface.primary_output = false;
      append_surface(plan, std::move(surface));
    } else {
      auto& source = scene.rects[operation.index];
      if (!source.output_name.empty() && source.output_name != output.name)
        continue;

      auto rect_box = rotated_box(
        source.dst_box,
        source.rotation,
        source.rotation_center_x,
        source.rotation_center_y
      );
      wlr_box intersection;
      if (!wlr_box_intersection(&intersection, &rect_box, &plan.logical_box))
        continue;

      append_rect(plan, source);
    }
  }

  auto& current = state.scratch_surfaces;
  current.clear();
  current.reserve(plan.surfaces.size());
  auto& surface_index = state.surface_index;
  surface_index.clear();
  surface_index.reserve(plan.surfaces.size());
  for (std::size_t i = 0; i < plan.surfaces.size(); ++i) {
    auto& surface = plan.surfaces[i];
    current.push_back(
      PreviousSurface {
        .surface = surface.surface,
        .content_id = surface.content_id,
        .dst_box = surface.dst_box,
        .transform = surface.transform,
        .opacity = surface.opacity,
        .corner_radius = surface.corner_radius,
        .seq = surface.seq,
        .order = i,
        .rotation = surface.rotation,
        .rotation_center_x = surface.rotation_center_x,
        .rotation_center_y = surface.rotation_center_y,
      }
    );
    surface_index.emplace_back(
      surface_identity(surface.surface, surface.content_id),
      i
    );
  }

  auto& current_rects = state.scratch_rects;
  current_rects.clear();
  current_rects.reserve(plan.rects.size());
  for (std::size_t i = 0; i < plan.rects.size(); ++i) {
    auto& rect = plan.rects[i];
    current_rects.push_back(
      PreviousRect {
        .dst_box = rect.dst_box,
        .color = rect.color,
        .corner_radius = rect.corner_radius,
        .border_width = rect.border_width,
        .owner = rect.owner,
        .index = rect.index,
        .order = i,
        .rotation = rect.rotation,
        .rotation_center_x = rect.rotation_center_x,
        .rotation_center_y = rect.rotation_center_y,
      }
    );
  }

  if (!full_redraw) {
    for (auto& previous : state.previous_surfaces) {
      auto identity = surface_identity(previous.surface, previous.content_id);
      auto current_it =
        std::ranges::find_if(surface_index, [&](const auto& entry) {
          return entry.first == identity;
        });
      if (current_it == surface_index.end()) {
        add_damage(
          plan,
          rotated_box(
            previous.dst_box,
            previous.rotation,
            previous.rotation_center_x,
            previous.rotation_center_y
          )
        );
        continue;
      }

      auto* surface = &plan.surfaces[current_it->second];
      auto order = current_it->second;
      if (
        !same_box(previous.dst_box, surface->dst_box)
        || previous.transform != surface->transform
        || previous.opacity != surface->opacity
        || previous.corner_radius != surface->corner_radius
        || previous.order != order
        || previous.rotation != surface->rotation
        || previous.rotation_center_x != surface->rotation_center_x
        || previous.rotation_center_y != surface->rotation_center_y
      ) {
        add_damage(
          plan,
          rotated_box(
            previous.dst_box,
            previous.rotation,
            previous.rotation_center_x,
            previous.rotation_center_y
          )
        );
        add_damage(plan, surface_damage_box(*surface));
      } else if (previous.seq != surface->seq) {
        // Same placement, only new content: repaint just what the client
        // actually damaged. Prefer the per-output accumulated commit damage
        // when available so rapid multi-commit bursts (streaming terminals)
        // never lose earlier commits' rectangles.
        if (surface->has_surface_damage) {
          auto pending_it = surface->surface
            ? state.pending_surface_damage.find(surface->surface)
            : state.pending_surface_damage.end();
          if (
            pending_it != state.pending_surface_damage.end()
            && pixman_region32_not_empty(&pending_it->second.region)
          ) {
            int count = 0;
            const auto* rects = pixman_region32_rectangles(
              &pending_it->second.region,
              &count
            );
            for (int i = 0; i < count; i++) {
              const auto& r = rects[i];
              const int x1 = static_cast<int>(std::lround(
                surface->damage_origin_x
                + static_cast<double>(r.x1) * surface->damage_scale_x
              ));
              const int y1 = static_cast<int>(std::lround(
                surface->damage_origin_y
                + static_cast<double>(r.y1) * surface->damage_scale_y
              ));
              const int x2 = static_cast<int>(std::lround(
                surface->damage_origin_x
                + static_cast<double>(r.x2) * surface->damage_scale_x
              ));
              const int y2 = static_cast<int>(std::lround(
                surface->damage_origin_y
                + static_cast<double>(r.y2) * surface->damage_scale_y
              ));
              if (x2 <= x1 || y2 <= y1)
                continue;
              wlr_box box { x1, y1, x2 - x1, y2 - y1 };
              wlr_box clipped;
              if (wlr_box_intersection(&clipped, &box, &surface->dst_box))
                add_damage(plan, clipped);
            }
          } else {
            for (const auto& box : surface->surface_damage)
              add_damage(plan, box);
          }
        } else {
          add_damage(plan, surface_damage_box(*surface));
        }
      }
    }

    for (auto& surface : current) {
      auto existed = std::ranges::any_of(
        state.previous_surfaces,
        [&](const PreviousSurface& previous) {
          return surface_identity(previous.surface, previous.content_id)
            == surface_identity(surface.surface, surface.content_id);
        }
      );
      if (!existed)
        add_damage(
          plan,
          rotated_box(
            surface.dst_box,
            surface.rotation,
            surface.rotation_center_x,
            surface.rotation_center_y
          )
        );
    }

    for (auto& previous : state.previous_rects) {
      auto current_it =
        std::ranges::find_if(current_rects, [&](const PreviousRect& rect) {
          return rect.owner == previous.owner && rect.index == previous.index;
        });
      if (current_it == current_rects.end()) {
        add_damage(
          plan,
          rotated_box(
            previous.dst_box,
            previous.rotation,
            previous.rotation_center_x,
            previous.rotation_center_y
          )
        );
        continue;
      }
      if (
        !same_box(previous.dst_box, current_it->dst_box)
        || previous.color != current_it->color
        || previous.corner_radius != current_it->corner_radius
        || previous.border_width != current_it->border_width
        || previous.order != current_it->order
        || previous.rotation != current_it->rotation
        || previous.rotation_center_x != current_it->rotation_center_x
        || previous.rotation_center_y != current_it->rotation_center_y
      ) {
        add_damage(
          plan,
          rotated_box(
            previous.dst_box,
            previous.rotation,
            previous.rotation_center_x,
            previous.rotation_center_y
          )
        );
        add_damage(
          plan,
          rotated_box(
            current_it->dst_box,
            current_it->rotation,
            current_it->rotation_center_x,
            current_it->rotation_center_y
          )
        );
      }
    }

    for (auto& rect : current_rects) {
      auto existed = std::ranges::any_of(
        state.previous_rects,
        [&](const PreviousRect& previous) {
          return previous.owner == rect.owner && previous.index == rect.index;
        }
      );
      if (!existed)
        add_damage(
          plan,
          rotated_box(
            rect.dst_box,
            rect.rotation,
            rect.rotation_center_x,
            rect.rotation_center_y
          )
        );
    }
  }

  return plan;
}

void commit_frame_state(
  OutputCompositorState& state,
  const OutputFrameState& output
) {
  std::swap(state.previous_surfaces, state.scratch_surfaces);
  std::swap(state.previous_rects, state.scratch_rects);
  state.initialized = true;
  state.logical_box = output.logical_box;
  state.scale = output.scale;
  state.transform = output.transform;
  state.software_cursor = output.software_cursor;
  state.force_full_redraw = false;
  state.damage_dirty = false;
  state.orphan_damage.clear();
  state.pending_surface_damage.clear();
}

void abort_frame(OutputCompositorState& state) {
  // Keep the last successfully presented history. Only force the next plan to
  // repaint the whole output so a failed frame cannot leave stale pixels.
  state.force_full_redraw = true;
}

} // namespace ura
