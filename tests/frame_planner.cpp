#include "render/frame_planner.hpp"

#include <iostream>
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
    .effect = {},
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
    .effect = {},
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

  // Changing an effect invalidates the surface's damage even when its
  // geometry and texture sequence are unchanged.
  auto pipeline = std::make_shared<ura::EffectPipeline>();
  pipeline->handle = ura::EffectHandle { .id = 200, .generation = 1 };
  pipeline->max_outset = { .left = 4, .top = 4, .right = 4, .bottom = 4 };
  world.surfaces[0].effect = ura::EffectInstance {
    .pipeline = pipeline,
    .version = 1,
    .outset = pipeline->max_outset,
    .uniforms = {},
  };
  auto effect = ura::build_frame_plan(output_state, state, world);
  if (
    effect.full_redraw || effect.damage.empty() || effect.surfaces.size() != 2
  )
    return false;
  ura::commit_frame_state(state, output_state);

  auto effect_idle = ura::build_frame_plan(output_state, state, world);
  return !effect_idle.full_redraw && effect_idle.damage.empty()
    && effect_idle.surfaces.size() == 2;
}

bool test_locked_world_filters_scene_surfaces() {
  auto output = fake_output(0x15000);
  ura::OutputCompositorState state;

  ura::OutputFrameState output_state {
    .output = output,
    .enabled = true,
    .name = "OUT-1",
    .logical_box = { 0, 0, 100, 100 },
  };

  ura::FrameScene world;
  world.locked = true;
  world.surfaces.push_back(surface_at(0x16000, 0, 0, 100, 100, 1));
  world.surfaces.push_back(surface_at(0x17000, 0, 0, 100, 100, 1));
  world.surfaces.back().lock_surface = true;
  world.operations.push_back({ ura::FrameOperationKind::Surface, 0 });
  world.operations.push_back({ ura::FrameOperationKind::Surface, 1 });

  auto plan = ura::build_frame_plan(output_state, state, world);
  return plan.full_redraw && plan.surfaces.size() == 1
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
      .effect = {},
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

bool test_effect_outset_damage() {
  auto output = fake_output(0x5200);
  ura::OutputCompositorState state;

  ura::OutputFrameState output_state {
    .output = output,
    .enabled = true,
    .name = "OUT-1",
    .logical_box = { 0, 0, 200, 200 },
  };

  auto pipeline = std::make_shared<ura::EffectPipeline>();
  pipeline->handle = ura::EffectHandle { .id = 7, .generation = 1 };
  pipeline->max_outset = { .left = 5, .top = 5, .right = 5, .bottom = 5 };

  ura::EffectInstance instance;
  instance.pipeline = pipeline;
  instance.version = 1;
  instance.outset = { .left = 10, .top = 0, .right = 5, .bottom = 0 };

  ura::FrameScene world;
  world.surfaces.push_back(frozen_at(1, 50, 50, 20, 20));
  world.operations.push_back({ ura::FrameOperationKind::Surface, 0 });

  auto first = ura::build_frame_plan(output_state, state, world);
  if (!first.full_redraw)
    return false;
  ura::commit_frame_state(state, output_state);

  world.surfaces[0].effect = instance;
  auto effect = ura::build_frame_plan(output_state, state, world);
  auto expanded = wlr_box { .x = 40, .y = 50, .width = 35, .height = 20 };
  auto found_expanded =
    std::ranges::any_of(effect.damage, [&](const wlr_box& box) {
      return box.x == expanded.x && box.y == expanded.y
        && box.width == expanded.width && box.height == expanded.height;
    });
  if (effect.full_redraw || !found_expanded)
    return false;
  ura::commit_frame_state(state, output_state);

  // A uniform/version change must invalidate the expanded bounds even when the
  // surface rectangle and sequence are unchanged.
  world.surfaces[0].effect.version = 2;
  auto uniform = ura::build_frame_plan(output_state, state, world);
  auto expanded_count =
    std::ranges::count_if(uniform.damage, [&](const wlr_box& box) {
      return box.x == expanded.x && box.y == expanded.y
        && box.width == expanded.width && box.height == expanded.height;
    });
  return !uniform.full_redraw && expanded_count == 2;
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
  if (!test_effect_outset_damage()) {
    std::cerr << "effect outset damage test failed\n";
    return 1;
  }
  if (!test_abort_frame_retry()) {
    std::cerr << "abort frame retry test failed\n";
    return 1;
  }
  return 0;
}
