#include "render/planner.hpp"

#include <iostream>
#include <vector>
#include "core/wlr_headers.hpp"

namespace {

entt::entity fake_output(uintptr_t value) {
  return static_cast<entt::entity>(value);
}

ura::FrameSurface
frozen_at(uint64_t content_id, int x, int y, int width, int height) {
  return ura::FrameSurface {
    .surface = nullptr,
    .texture = reinterpret_cast<wlr_texture*>(content_id + 0x1000),
    .dst_box = { x, y, width, height },
    .seq = 0,
    .content_id = content_id,
    .output_name = {},
  };
}

ura::FrameSurface surface_at(
  uintptr_t surface,
  int x,
  int y,
  int width,
  int height,
  uint32_t seq
) {
  return ura::FrameSurface {
    .surface = reinterpret_cast<wlr_surface*>(surface),
    .texture = reinterpret_cast<wlr_texture*>(surface + 0x1000),
    .dst_box = { x, y, width, height },
    .seq = seq,
    .output_name = {},
  };
}

bool test_damage_and_commit_state() {
  auto output = fake_output(0x1000);
  ura::OutputCompositorState state;

  ura::OutputFrameState output_state {
    .output = output,
    .enabled = true,
    .name = "OUT-1",
    .logical_box = { 0, 0, 100, 100 },
  };

  ura::FrameScene world;
  world.surfaces.push_back(surface_at(0x2000, 10, 10, 40, 40, 1));
  world.operations.push_back({ ura::FrameOperationKind::Surface, 0 });

  auto first = ura::build_frame_plan(output_state, state, world);
  if (
    !first.full_redraw || first.surfaces.size() != 1 || first.damage.size() != 1
  )
    return false;
  ura::commit_frame_state(state, output_state);

  auto idle = ura::build_frame_plan(output_state, state, world);
  if (idle.full_redraw || !idle.damage.empty() || idle.surfaces.size() != 1)
    return false;
  ura::commit_frame_state(state, output_state);

  world.surfaces[0].seq = 2;
  auto committed = ura::build_frame_plan(output_state, state, world);
  if (committed.full_redraw || committed.damage.size() != 1)
    return false;
  ura::commit_frame_state(state, output_state);

  world.surfaces.push_back(surface_at(0x3000, 200, 200, 40, 40, 1));
  world.operations.push_back({ ura::FrameOperationKind::Surface, 1 });
  world.surfaces.push_back(surface_at(0x4000, 10, 10, 10, 10, 1));
  world.surfaces.back().output_name = "OTHER";
  world.operations.push_back({ ura::FrameOperationKind::Surface, 2 });

  auto filtered = ura::build_frame_plan(output_state, state, world);
  return filtered.surfaces.size() == 1
    && filtered.surfaces[0].surface == world.surfaces[0].surface;
}

bool test_capture_forces_full_redraw() {
  auto output = fake_output(0x5000);
  ura::OutputCompositorState state;

  ura::OutputFrameState output_state {
    .output = output,
    .enabled = true,
    .name = "OUT-1",
    .logical_box = { 0, 0, 100, 100 },
  };

  ura::FrameScene world;
  world.surfaces.push_back(surface_at(0x6000, 10, 10, 40, 40, 1));
  world.operations.push_back({ ura::FrameOperationKind::Surface, 0 });

  auto first = ura::build_frame_plan(output_state, state, world);
  if (!first.full_redraw)
    return false;
  ura::commit_frame_state(state, output_state);

  auto idle = ura::build_frame_plan(output_state, state, world);
  if (idle.full_redraw || !idle.damage.empty())
    return false;
  ura::commit_frame_state(state, output_state);

  output_state.attach_render_locks = 1;
  auto capture = ura::build_frame_plan(output_state, state, world);
  return capture.full_redraw && !capture.damage.empty();
}

bool test_frozen_surface_identity() {
  auto output = fake_output(0x12000);
  ura::OutputCompositorState state;

  ura::OutputFrameState output_state {
    .output = output,
    .enabled = true,
    .name = "OUT-1",
    .logical_box = { 0, 0, 200, 200 },
  };

  ura::FrameScene world;
  world.surfaces.push_back(frozen_at(1, 10, 10, 40, 40));
  world.surfaces.push_back(frozen_at(2, 80, 10, 40, 40));
  world.operations.push_back({ ura::FrameOperationKind::Surface, 0 });
  world.operations.push_back({ ura::FrameOperationKind::Surface, 1 });

  auto first = ura::build_frame_plan(output_state, state, world);
  if (!first.full_redraw || first.surfaces.size() != 2)
    return false;
  ura::commit_frame_state(state, output_state);

  world.surfaces[1].dst_box.x = 100;
  auto moved = ura::build_frame_plan(output_state, state, world);
  if (moved.full_redraw || moved.damage.empty() || moved.surfaces.size() != 2)
    return false;
  ura::commit_frame_state(state, output_state);

  auto idle = ura::build_frame_plan(output_state, state, world);
  if (idle.full_redraw || !idle.damage.empty() || idle.surfaces.size() != 2)
    return false;
  ura::commit_frame_state(state, output_state);

  return true;
}

bool test_locked_world_filters_scene_surfaces() {
  auto output = fake_output(0x15000);
  ura::OutputCompositorState state;

  ura::OutputFrameState output_state {
    .output = output,
    .enabled = true,
    .name = "OUT-1",
    .logical_box = { 0, 0, 100, 100 },
    .background_color = { 17.f / 255.f, 27.f / 255.f, 29.f / 255.f, 1.f },
  };

  ura::FrameScene world;
  world.locked = true;
  world.surfaces.push_back(surface_at(0x16000, 0, 0, 100, 100, 1));
  world.surfaces.push_back(surface_at(0x17000, 0, 0, 100, 100, 1));
  world.surfaces.back().lock_surface = true;
  world.operations.push_back({ ura::FrameOperationKind::Surface, 0 });
  world.operations.push_back({ ura::FrameOperationKind::Surface, 1 });

  auto plan = ura::build_frame_plan(output_state, state, world);
  return plan.locked && plan.full_redraw && plan.surfaces.size() == 1
    && plan.surfaces[0].surface == world.surfaces[1].surface
    && plan.background_color == std::array<float, 4> { { 0.f, 0.f, 0.f, 1.f } };
}

bool test_rect_damage() {
  auto output = fake_output(0x5000);
  ura::OutputCompositorState state;

  ura::OutputFrameState output_state {
    .output = output,
    .enabled = true,
    .name = "OUT-1",
    .logical_box = { 0, 0, 100, 100 },
  };

  ura::FrameScene world;
  world.append_rect(
    ura::FrameRect {
      .dst_box = { 4, 4, 10, 10 },
      .color = { 1.f, 0.f, 0.f, 1.f },
      .owner = 1,
      .index = 0,
      .output_name = {},
    }
  );

  auto first = ura::build_frame_plan(output_state, state, world);
  if (!first.full_redraw || first.rects.size() != 1)
    return false;
  ura::commit_frame_state(state, output_state);

  world.rects[0].color = { 0.f, 0.f, 1.f, 1.f };
  auto color = ura::build_frame_plan(output_state, state, world);
  return !color.full_redraw && !color.damage.empty();
}

bool damage_covers(
  const std::vector<wlr_box>& damage,
  const wlr_box& box
) {
  for (auto& item : damage) {
    wlr_box intersection;
    if (!wlr_box_intersection(&intersection, &item, &box))
      continue;
    if (
      intersection.x == box.x && intersection.y == box.y
      && intersection.width == box.width && intersection.height == box.height
    )
      return true;
  }
  return false;
}

bool test_z_order_damage() {
  auto output = fake_output(0x1A000);
  ura::OutputCompositorState state;

  ura::OutputFrameState output_state {
    .output = output,
    .enabled = true,
    .name = "OUT-1",
    .logical_box = { 0, 0, 200, 200 },
  };

  ura::FrameScene world;
  world.surfaces.push_back(surface_at(0x1B000, 0, 0, 200, 200, 1));
  world.operations.push_back({ ura::FrameOperationKind::Surface, 0 });

  auto first = ura::build_frame_plan(output_state, state, world);
  if (!first.full_redraw)
    return false;
  ura::commit_frame_state(state, output_state);

  // A floating window that appears on top of an existing fullscreen surface
  // must damage its complete bounding box, not only the client buffer damage.
  world.surfaces.push_back(surface_at(0x1C000, 40, 40, 80, 60, 1));
  world.operations.push_back({ ura::FrameOperationKind::Surface, 1 });
  auto floating = ura::build_frame_plan(output_state, state, world);
  if (floating.full_redraw)
    return false;
  if (!damage_covers(floating.damage, wlr_box { 40, 40, 80, 60 }))
    return false;
  ura::commit_frame_state(state, output_state);

  // Raising it above the other window repaints the old and the new position.
  std::swap(world.operations[0], world.operations[1]);
  auto raised = ura::build_frame_plan(output_state, state, world);
  if (raised.full_redraw)
    return false;
  return damage_covers(raised.damage, wlr_box { 0, 0, 200, 200 })
    && damage_covers(raised.damage, wlr_box { 40, 40, 80, 60 });
}

bool test_software_cursor_damage() {
  auto output = fake_output(0x1D000);
  ura::OutputCompositorState state;

  ura::OutputFrameState output_state {
    .output = output,
    .enabled = true,
    .name = "OUT-1",
    .logical_box = { 0, 0, 100, 100 },
  };

  ura::FrameScene world;
  world.surfaces.push_back(surface_at(0x1E000, 10, 10, 40, 40, 1));
  world.operations.push_back({ ura::FrameOperationKind::Surface, 0 });

  auto first = ura::build_frame_plan(output_state, state, world);
  if (!first.full_redraw)
    return false;
  ura::commit_frame_state(state, output_state);

  // Switching to a software cursor repaints the output once.
  output_state.software_cursor = true;
  auto switched = ura::build_frame_plan(output_state, state, world);
  if (!switched.full_redraw)
    return false;
  ura::commit_frame_state(state, output_state);

  // A steady software cursor must not force a full redraw: cursor motion is
  // delivered through the damage ring instead.
  auto steady = ura::build_frame_plan(output_state, state, world);
  if (steady.full_redraw || !steady.damage.empty())
    return false;
  ura::commit_frame_state(state, output_state);

  // Switching back to a hardware cursor repaints once again.
  output_state.software_cursor = false;
  auto restored = ura::build_frame_plan(output_state, state, world);
  if (!restored.full_redraw)
    return false;
  ura::commit_frame_state(state, output_state);

  auto idle = ura::build_frame_plan(output_state, state, world);
  return !idle.full_redraw && idle.damage.empty();
}

bool test_abort_frame_retry() {
  auto output = fake_output(0x9000);
  ura::OutputCompositorState state;

  ura::OutputFrameState output_state {
    .output = output,
    .enabled = true,
    .name = "OUT-1",
    .logical_box = { 0, 0, 100, 100 },
  };

  ura::FrameScene world;
  world.surfaces.push_back(surface_at(0xA000, 10, 10, 40, 40, 1));
  world.operations.push_back({ ura::FrameOperationKind::Surface, 0 });

  auto first = ura::build_frame_plan(output_state, state, world);
  if (!first.full_redraw)
    return false;
  ura::commit_frame_state(state, output_state);

  auto* associated = reinterpret_cast<wlr_surface*>(0xB000);
  state.entered_surfaces.insert(associated);
  state.notified_scales[associated] = 1;

  // A frame was planned but its render failed, so its candidate state must not
  // be committed. abort_frame() keeps the protocol association but asks for a
  // full repaint on the retry.
  auto failed = ura::build_frame_plan(output_state, state, world);
  if (failed.full_redraw || !failed.damage.empty())
    return false;
  ura::abort_frame(state);

  if (!state.entered_surfaces.contains(associated))
    return false;
  if (!state.notified_scales.contains(associated))
    return false;

  auto retry = ura::build_frame_plan(output_state, state, world);
  if (!retry.full_redraw || retry.damage.size() != 1)
    return false;
  ura::commit_frame_state(state, output_state);

  auto idle = ura::build_frame_plan(output_state, state, world);
  return !idle.full_redraw && idle.damage.empty() && idle.surfaces.size() == 1;
}

} // namespace

// A toplevel pinned to output A (its only tag-visible output) must not
// appear in output B's plan even when its geometry extends past A's
// right edge into B's box; an unpinned surface overlapping B still does.
bool test_toplevel_output_clipping() {
  auto output_a = fake_output(0x6000);
  auto output_b = fake_output(0x7000);
  ura::OutputCompositorState state_a;
  ura::OutputCompositorState state_b;
  ura::OutputFrameState out_a {
    .output = output_a,
    .enabled = true,
    .name = "OUT-A",
    .logical_box = { 0, 0, 100, 100 },
  };
  ura::OutputFrameState out_b {
    .output = output_b,
    .enabled = true,
    .name = "OUT-B",
    .logical_box = { 100, 0, 100, 100 },
  };

  ura::FrameScene scene;
  auto pinned = surface_at(0x8000, 90, 10, 40, 40, 1);
  pinned.output_name = "OUT-A";
  scene.surfaces.push_back(pinned);
  scene.operations.push_back({ ura::FrameOperationKind::Surface, 0 });
  scene.rects.push_back(ura::FrameRect {
    .dst_box = { 120, 10, 10, 10 },
    .output_name = "OUT-A",
  });
  scene.operations.push_back({ ura::FrameOperationKind::Rect, 0 });
  scene.rects.push_back(ura::FrameRect {
    .dst_box = { 10, 80, 10, 10 },
    .output_name = "OUT-A",
  });
  scene.operations.push_back({ ura::FrameOperationKind::Rect, 1 });
  scene.surfaces.push_back(surface_at(0x9000, 110, 10, 10, 10, 1));
  scene.operations.push_back({ ura::FrameOperationKind::Surface, 1 });

  auto plan_a = ura::build_frame_plan(out_a, state_a, scene);
  auto plan_b = ura::build_frame_plan(out_b, state_b, scene);
  // Rect 0 lies fully inside B's box: box-culled from A, name-culled
  // from B, so it appears in neither plan. Rect 1 is inside A.
  if (plan_a.surfaces.size() != 1 || plan_a.rects.size() != 1
      || plan_a.rects[0].dst_box.x != 10)
    return false;
  return plan_b.surfaces.size() == 1
    && plan_b.surfaces[0].surface == scene.surfaces[1].surface
    && plan_b.rects.empty();
}

bool test_unlocked_background_and_plan_flag() {
  auto output = fake_output(0x18000);
  ura::OutputCompositorState state;
  constexpr std::array<float, 4> default_background {
    { 17.f / 255.f, 27.f / 255.f, 29.f / 255.f, 1.f }
  };
  ura::OutputFrameState output_state {
    .output = output,
    .enabled = true,
    .name = "OUT-1",
    .logical_box = { 0, 0, 100, 100 },
    .background_color = default_background,
  };

  ura::FrameScene world;
  auto plan = ura::build_frame_plan(output_state, state, world);
  return !plan.locked && plan.background_color == default_background;
}

bool test_corner_radius_damage_and_scanout() {
  auto output = fake_output(0xA000);
  ura::OutputCompositorState state;
  ura::OutputFrameState output_state {
    .output = output,
    .enabled = true,
    .name = "OUT-1",
    .logical_box = { 0, 0, 100, 100 },
  };

  ura::FrameScene world;
  auto surface = surface_at(0x2000, 10, 10, 40, 40, 1);
  surface.allow_direct_scanout = true;
  surface.corner_radius = 8.f;
  world.surfaces.push_back(surface);
  world.operations.push_back({ ura::FrameOperationKind::Surface, 0 });
  world.rects.push_back(ura::FrameRect {
    .dst_box = { 10, 10, 40, 40 },
    .corner_radius = 9.f,
    .border_width = 2.f,
    .owner = 7,
    .index = 0,
  });
  world.operations.push_back({ ura::FrameOperationKind::Rect, 0 });

  auto first = ura::build_frame_plan(output_state, state, world);
  // A rounded surface is never scanout-eligible, at either level.
  if (first.allow_direct_scanout || first.surfaces.size() != 1
      || first.surfaces[0].allow_direct_scanout
      || first.surfaces[0].corner_radius != 8.f)
    return false;
  if (first.rects.size() != 1 || first.rects[0].border_width != 2.f)
    return false;
  ura::commit_frame_state(state, output_state);

  auto idle = ura::build_frame_plan(output_state, state, world);
  if (idle.full_redraw || !idle.damage.empty())
    return false;
  ura::commit_frame_state(state, output_state);

  // Radius change damages the surface even with identical geometry/seq.
  world.surfaces[0].corner_radius = 12.f;
  auto changed = ura::build_frame_plan(output_state, state, world);
  if (changed.damage.empty())
    return false;
  ura::commit_frame_state(state, output_state);

  // Hollow-ring shape change damages the rect the same way.
  world.rects[0].border_width = 3.f;
  auto ring_changed = ura::build_frame_plan(output_state, state, world);
  if (ring_changed.damage.empty())
    return false;
  ura::commit_frame_state(state, output_state);

  auto settled = ura::build_frame_plan(output_state, state, world);
  return settled.damage.empty();
}

// Partial surface damage: when only `seq` changes and the placement is
// identical, the plan must damage just the client's damaged sub-boxes instead
// of the whole dst_box. Geometry, opacity and corner-radius changes keep
// damaging the full box.
bool test_partial_surface_damage() {
  auto output = fake_output(0x22000);
  ura::OutputCompositorState state;
  ura::OutputFrameState output_state {
    .output = output,
    .enabled = true,
    .name = "OUT-1",
    .logical_box = { 0, 0, 200, 200 },
  };

  ura::FrameScene world;
  auto surface = surface_at(0x22100, 20, 30, 100, 100, 1);
  surface.has_surface_damage = true;
  world.surfaces.push_back(surface);
  world.operations.push_back({ ura::FrameOperationKind::Surface, 0 });

  auto first = ura::build_frame_plan(output_state, state, world);
  if (!first.full_redraw)
    return false;
  ura::commit_frame_state(state, output_state);

  // A cursor blink: two tiny boxes, same geometry.
  world.surfaces[0].seq = 2;
  world.surfaces[0].surface_damage = {
    wlr_box { 24, 40, 10, 18 },
    wlr_box { 40, 40, 10, 18 },
  };
  auto partial = ura::build_frame_plan(output_state, state, world);
  if (partial.full_redraw || partial.damage.size() != 2)
    return false;
  for (const auto& box : partial.damage) {
    if (
      box.x < 24 || box.y < 40 || box.x + box.width > 50
      || box.y + box.height > 58
    )
      return false;
  }
  ura::commit_frame_state(state, output_state);

  // An empty damage commit repaints nothing at all.
  world.surfaces[0].seq = 3;
  world.surfaces[0].surface_damage.clear();
  auto empty = ura::build_frame_plan(output_state, state, world);
  if (empty.full_redraw || !empty.damage.empty())
    return false;
  ura::commit_frame_state(state, output_state);

  // Unknown damage (e.g. a rotated surface) still repaints the whole box.
  world.surfaces[0].seq = 4;
  world.surfaces[0].has_surface_damage = false;
  auto unknown = ura::build_frame_plan(output_state, state, world);
  if (unknown.damage.size() != 1)
    return false;
  const auto& full = unknown.damage.front();
  if (
    full.x != 20 || full.y != 30 || full.width != 100 || full.height != 100
  )
    return false;
  ura::commit_frame_state(state, output_state);

  // A geometry change damages the old and the new box regardless of the
  // sub-box damage the client reported.
  world.surfaces[0].seq = 5;
  world.surfaces[0].has_surface_damage = true;
  world.surfaces[0].surface_damage = { wlr_box { 24, 40, 10, 18 } };
  world.surfaces[0].dst_box = { 40, 30, 100, 100 };
  auto moved = ura::build_frame_plan(output_state, state, world);
  if (moved.damage.size() != 2)
    return false;
  bool saw_old = false;
  bool saw_new = false;
  for (const auto& box : moved.damage) {
    if (box.x == 20 && box.y == 30 && box.width == 100)
      saw_old = true;
    if (box.x == 40 && box.y == 30 && box.width == 100)
      saw_new = true;
  }
  if (!saw_old || !saw_new)
    return false;
  ura::commit_frame_state(state, output_state);

  // Corner-radius changes are still full-box damage, never sub-box damage.
  world.surfaces[0].seq = 6;
  world.surfaces[0].corner_radius = 12.f;
  auto radius = ura::build_frame_plan(output_state, state, world);
  if (radius.damage.empty())
    return false;
  for (const auto& box : radius.damage) {
    if (box.width != 100 || box.height != 100)
      return false;
  }
  return true;
}

// Regression: rapid multi-commit bursts (e.g. streaming terminals) overwrite
// wlr_surface.buffer_damage before FrameExtract runs. OutputCompositorState's
// per-surface pending_surface_damage accumulates all intermediate commits so
// earlier rectangles are never dropped even if the final commit has empty
// damage, and commit_frame_state() clears the accumulator for that output.
bool test_accumulated_pending_surface_damage() {
  auto output = fake_output(0x24000);
  ura::OutputCompositorState state;
  ura::OutputFrameState output_state {
    .output = output,
    .enabled = true,
    .name = "OUT-1",
    .logical_box = { 0, 0, 200, 200 },
  };

  ura::FrameScene world;
  auto surface = surface_at(0x24100, 20, 30, 100, 100, 1);
  surface.has_surface_damage = true;
  surface.damage_origin_x = 20.0;
  surface.damage_origin_y = 30.0;
  surface.damage_scale_x = 1.0;
  surface.damage_scale_y = 1.0;
  world.surfaces.push_back(surface);
  world.operations.push_back({ ura::FrameOperationKind::Surface, 0 });

  auto first = ura::build_frame_plan(output_state, state, world);
  if (!first.full_redraw)
    return false;
  ura::commit_frame_state(state, output_state);

  // Commit #2 damaged (4, 10, 12, 16) in surface-local coordinates, then
  // commit #3 (e.g. a frame-callback-only commit) had empty surface_damage.
  auto* wlr_surf = world.surfaces[0].surface;
  auto& pending = state.pending_surface_damage[wlr_surf];
  pixman_region32_union_rect(&pending.region, &pending.region, 4, 10, 12, 16);
  world.surfaces[0].seq = 3;
  world.surfaces[0].surface_damage.clear();

  auto plan = ura::build_frame_plan(output_state, state, world);
  if (
    plan.full_redraw || plan.damage.size() != 1
    || !damage_covers(plan.damage, wlr_box { 24, 40, 12, 16 })
  )
    return false;
  ura::commit_frame_state(state, output_state);
  if (!state.pending_surface_damage.empty())
    return false;

  // Scaled surface-local coordinates map through damage_origin + damage_scale.
  auto& scaled_pending = state.pending_surface_damage[wlr_surf];
  pixman_region32_union_rect(
    &scaled_pending.region,
    &scaled_pending.region,
    5,
    5,
    10,
    10
  );
  world.surfaces[0].seq = 4;
  world.surfaces[0].damage_scale_x = 2.0;
  world.surfaces[0].damage_scale_y = 2.0;
  auto scaled_plan = ura::build_frame_plan(output_state, state, world);
  if (
    scaled_plan.full_redraw
    || !damage_covers(scaled_plan.damage, wlr_box { 30, 40, 20, 20 })
  )
    return false;
  ura::commit_frame_state(state, output_state);
  return state.pending_surface_damage.empty();
}

// The skipped-present path must still answer frame callbacks: a surface that
// committed no damage would otherwise wait forever for frame_done.
bool test_skip_present_delivers_frame_done() {
  ura::FramePlan plan;
  plan.surfaces.push_back(surface_at(0x23100, 0, 0, 50, 50, 1));
  plan.surfaces.back().primary_output = true;
  plan.surfaces.push_back(surface_at(0x23200, 0, 0, 50, 50, 1));
  plan.surfaces.back().primary_output = false;
  // A frozen surface has no wlr_surface and must never be passed through.
  plan.surfaces.push_back(frozen_at(3, 0, 0, 50, 50));
  plan.surfaces.back().primary_output = true;

  timespec now { 12, 34 };
  std::vector<wlr_surface*> delivered;
  std::vector<timespec> stamps;
  ura::deliver_frame_done(
    plan,
    now,
    [&](wlr_surface* surface, const timespec& time) {
      delivered.push_back(surface);
      stamps.push_back(time);
    }
  );

  if (delivered.size() != 1 || stamps.size() != 1)
    return false;
  if (delivered[0] != plan.surfaces[0].surface)
    return false;
  return stamps[0].tv_sec == now.tv_sec && stamps[0].tv_nsec == now.tv_nsec;
}

// Regression: the per-surface damage check compared the OUTPUT transform
// against the surface transform, forcing damage (and a full repaint) on
// every surface every frame on rotated outputs. A steady surface on a
// 90-degree output must produce zero damage on the second frame.
bool test_rotated_output_steady_surface() {
  auto output = fake_output(0x1C000);
  ura::OutputCompositorState state;
  ura::OutputFrameState output_state {
    .output = output,
    .enabled = true,
    .name = "OUT-1",
    .logical_box = { 0, 0, 100, 100 },
    .transform = WL_OUTPUT_TRANSFORM_90,
  };

  ura::FrameScene world;
  world.surfaces.push_back(surface_at(0x1C100, 10, 10, 40, 40, 1));
  world.operations.push_back({ ura::FrameOperationKind::Surface, 0 });

  auto first = ura::build_frame_plan(output_state, state, world);
  if (!first.full_redraw || first.surfaces.size() != 1)
    return false;
  ura::commit_frame_state(state, output_state);

  auto second = ura::build_frame_plan(output_state, state, world);
  return !second.full_redraw && second.damage.empty()
    && second.surfaces.size() == 1;
}

// URA_FRAME_TRACE: only gaps between one and ~15 frames are reported; idle
// and suspended stretches are filtered out.
bool test_frame_trace_thresholds() {
  using clock = std::chrono::steady_clock;
  ura::FrameTrace trace;
  const auto t0 = clock::time_point {};

  // Disabled: never reports, even for a huge gap.
  if (trace.observe(t0, false) != 0.0)
    return false;
  if (trace.observe(t0 + std::chrono::milliseconds(500), false) != 0.0)
    return false;

  // Enabled: the first sample only primes the window.
  if (trace.observe(t0, true) != 0.0)
    return false;
  // 8.3 ms (120 Hz) is not a hitch.
  if (trace.observe(t0 + std::chrono::milliseconds(8), true) != 0.0)
    return false;
  // 16 ms is exactly the threshold and stays silent.
  if (trace.observe(t0 + std::chrono::milliseconds(24), true) != 0.0)
    return false;
  // 26 ms is reported and carries the measured interval.
  auto reported = trace.observe(t0 + std::chrono::milliseconds(50), true);
  if (reported < 25.0 || reported > 27.0)
    return false;
  // An idle stretch is not a hitch.
  if (trace.observe(t0 + std::chrono::milliseconds(400), true) != 0.0)
    return false;
  return true;
}

int main() {
  if (!test_damage_and_commit_state()) {
    std::cerr << "damage and commit state test failed\n";
    return 1;
  }
  if (!test_capture_forces_full_redraw()) {
    std::cerr << "capture full redraw test failed\n";
    return 1;
  }
  if (!test_frozen_surface_identity()) {
    std::cerr << "frozen surface identity test failed\n";
    return 1;
  }
  if (!test_locked_world_filters_scene_surfaces()) {
    std::cerr << "locked world filter test failed\n";
    return 1;
  }
  if (!test_rect_damage()) {
    std::cerr << "rect damage test failed\n";
    return 1;
  }
  if (!test_z_order_damage()) {
    std::cerr << "z-order damage test failed\n";
    return 1;
  }
  if (!test_software_cursor_damage()) {
    std::cerr << "software cursor damage test failed\n";
    return 1;
  }
  if (!test_abort_frame_retry()) {
    std::cerr << "abort frame retry test failed\n";
    return 1;
  }
  if (!test_toplevel_output_clipping()) {
    std::cerr << "toplevel output clipping test failed\n";
    return 1;
  }
  if (!test_unlocked_background_and_plan_flag()) {
    std::cerr << "unlocked background test failed\n";
    return 1;
  }
  if (!test_rotated_output_steady_surface()) {
    std::cerr << "rotated output steady surface test failed\n";
    return 1;
  }
  if (!test_corner_radius_damage_and_scanout()) {
    std::cerr << "corner radius damage/scanout test failed\n";
    return 1;
  }
  if (!test_partial_surface_damage()) {
    std::cerr << "partial surface damage test failed\n";
    return 1;
  }
  if (!test_accumulated_pending_surface_damage()) {
    std::cerr << "accumulated pending surface damage test failed\n";
    return 1;
  }
  if (!test_skip_present_delivers_frame_done()) {
    std::cerr << "skip-present frame_done test failed\n";
    return 1;
  }
  if (!test_frame_trace_thresholds()) {
    std::cerr << "frame trace threshold test failed\n";
    return 1;
  }
  return 0;
}
