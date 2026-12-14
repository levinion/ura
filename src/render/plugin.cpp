#include "render/plugin.hpp"
#include <algorithm>
#include <vector>
#include "core/log.hpp"
#include "core/wlr.hpp"
#include "core/wlr_headers.hpp"
#include "render/compositor.hpp"
#include "render/plan.hpp"
#include "render/planner.hpp"
#include "render/renderer.hpp"
#include "scene/animator.hpp"
#include "scene/components.hpp"
#include "scene/extract.hpp"
#include "view/frozen_surface_store.hpp"
#include "view/output.hpp"
#include "view/surface_extensions.hpp"
#include "view/toplevel.hpp"
#include "seat/seat.hpp"

namespace ura {

std::string_view HierroRenderPlugin::name() const {
  return "ura_hierro_render";
}

std::vector<hierro::PluginId> HierroRenderPlugin::requires_plugins() const {
  return { hierro::plugin_id<WaylandPlugin>() };
}

hierro::Status HierroRenderPlugin::build(hierro::App& app) {
  auto* wayland = app.world().try_resource<WaylandState>();
  if (!wayland || !wayland->display || !wayland->backend)
    return hierro::FailedPrecondition("Wayland plugin must be built first");

  auto& state = app.world().ensure_resource<RenderState>();
  state.renderer = ura_renderer_create(wayland->backend);
  if (!state.renderer)
    return hierro::DeviceError("failed to create hierro Vulkan renderer");

  state.allocator = wlr_allocator_autocreate(wayland->backend, state.renderer);
  if (!state.allocator)
    return hierro::ResourceExhausted("failed to create wlroots allocator");

  bind_render_event_loop(state, wl_display_get_event_loop(wayland->display));

  wayland->compositor =
    wlr_compositor_create(wayland->display, 5, state.renderer);
  wlr_subcompositor_create(wayland->display);
  wlr_drm_lease_v1_manager_create(wayland->display, wayland->backend);

  auto drm_fd = wlr_renderer_get_drm_fd(state.renderer);
  if (drm_fd > 0 && state.renderer->features.timeline)
    wlr_linux_drm_syncobj_manager_v1_create(wayland->display, 1, drm_fd);
  if (wlr_renderer_get_texture_formats(state.renderer, WLR_BUFFER_CAP_DMABUF))
    wlr_linux_dmabuf_v1_create_with_renderer(
      wayland->display,
      4,
      state.renderer
    );
  wlr_shm_create_with_renderer(wayland->display, 2, state.renderer);
  wlr_presentation_create(wayland->display, wayland->backend, 2);

  app
    .add_system(
      hierro::Stage::Shutdown,
      [](hierro::World& world) -> hierro::Status {
        auto* state = world.try_resource<RenderState>();
        if (!state)
          return hierro::Ok();
        destroy_logo_texture(state->renderer);
        if (state->allocator) {
          wlr_allocator_destroy(state->allocator);
          state->allocator = nullptr;
        }
        if (state->renderer) {
          wlr_renderer_destroy(state->renderer);
          state->renderer = nullptr;
        }
        return hierro::Ok();
      }
    )
    .named("render_destroy_resources")
    .after_system("core_clear_state");

  log::info("Using hierro/Vulkan renderer backend");
  return hierro::Ok();
}

std::string_view FramePlugin::name() const {
  return "ura_frame";
}

std::vector<hierro::PluginId> FramePlugin::requires_plugins() const {
  return {
    hierro::plugin_id<ScenePlugin>(),
    hierro::plugin_id<HierroRenderPlugin>(),
  };
}

hierro::Status FramePlugin::build(hierro::App& app) {
  auto& world = app.world();
  world.register_required<Output, OutputCompositorState>();

  app.main_schedule_order().insert_after(
    hierro::Stage::PostUpdate,
    hierro::schedule_id<FrameExtract>()
  );
  app.main_schedule_order().insert_after(
    hierro::schedule_id<FrameExtract>(),
    hierro::schedule_id<FrameRender>()
  );

  app
    .add_system<FrameExtract>([](hierro::World& w) -> hierro::Status {
      auto view = w.view<Output, OutputCompositorState>();
      bool needs_extract = false;
      std::vector<entt::entity> extracted;
      for (auto entity : view) {
        auto& state = view.get<OutputCompositorState>(entity);
        if (state.needs_render && state.scene_dirty) {
          needs_extract = true;
          extracted.push_back(entity);
          state.scene_dirty = false;
        }
      }
      if (needs_extract) {
        auto& scene = w.ensure_resource<RenderScene>();
        extract_render_scene(w, scene);
        for (auto entity : extracted)
          view.get<OutputCompositorState>(entity).surfaces_dirty = true;
      }
      return hierro::Ok();
    })
    .named("extract_render_scene_system");

  app
    .add_system<FrameRender>([](hierro::World& w) -> hierro::Status {
      auto& scene = w.ensure_resource<RenderScene>();
      auto view = w.view<Output, OutputCompositorState>();
      for (auto entity : view) {
        auto& state = view.get<OutputCompositorState>(entity);
        if (!state.needs_render)
          continue;
        state.needs_render = false;
        output::commit(w, entity, scene);
      }
      return hierro::Ok();
    })
    .named("render_outputs_system");

  app
    .add_system<FrameRender>([](hierro::World& w) -> hierro::Status {
      auto* events =
        w.try_resource<hierro::Events<CloseAnimationFinishedEvent>>();
      if (!events)
        return hierro::Ok();
      bool finished = false;
      for (auto& event : events->previous()) {
        (void)event;
        finished = true;
      }
      if (finished) {
        if (auto* animations = w.try_resource<Animator>()) {
          auto pending = animations->take_pending_destroys();
          auto* store = w.try_resource<FrozenSurfaceStore>();
          for (auto entity : pending) {
            if (store)
              store->destroy_scene_entity(w, entity);
            else if (w.valid(entity))
              w.despawn(entity);
          }
        }
      }
      return hierro::Ok();
    })
    .named("cleanup_closed_nodes_system")
    .after_system("render_outputs_system");

  app
    .add_system(
      hierro::Stage::Shutdown,
      [](hierro::World& world) -> hierro::Status {
        std::vector<entt::entity> outputs;
        for (auto entity : world.view<Output>()) outputs.push_back(entity);
        for (auto entity : outputs) {
          if (world.valid(entity))
            output::destroy(world, entity);
        }
        return hierro::Ok();
      }
    )
    .named("frame_destroy_outputs")
    .after_system("seat_shutdown");

  return hierro::Ok();
}

void request_output_frame(hierro::World& world, entt::entity output) {
  auto* out = world.try_get_mut<Output>(output);
  if (!out || !out->handle || !out->handle->enabled)
    return;
  if (auto* compositor = world.try_get_mut<OutputCompositorState>(output)) {
    compositor->damage_dirty = true;
    compositor->scene_dirty = true;
  }
  world.send_event(OutputFrameRequestedEvent { .output = output });
}

void request_all_output_frames(hierro::World& world, bool invalidate_world) {
  (void)invalidate_world;
  for (auto entity : world.view<Output>()) request_output_frame(world, entity);
}

void schedule_surface(hierro::World& world, wlr_surface* surface) {
  if (!surface || !surface->mapped)
    return;
  // Cursor and drag-icon surfaces have no protocol role object and are
  // repainted via output->events.damage rather than RenderScene extraction.
  if (surface->role && surface->role->no_object)
    return;

  auto* root = wlr_surface_get_root_surface(surface);
  if (!root)
    root = surface;
  if (auto* seat = world.try_resource<SeatState>(); seat && seat->locked) {
    if (!wlr_session_lock_surface_v1_try_from_wlr_surface(root))
      return;
  }
  if (auto* toplevel = toplevel::from_surface(world, root)) {
    if (!toplevel->mapped() || !toplevel->is_tag_matched())
      return;
  }

  bool scheduled = false;
  auto schedule_outputs = [&](wlr_surface* target) {
    wlr::for_each<wlr_surface_output>(
      &target->current_outputs,
      &wlr_surface_output::link,
      [&](wlr_surface_output& surface_output) {
        auto entity = output::find_by_wlr(world, surface_output.output);
        if (entity == entt::null)
          return;
        request_output_frame(world, entity);
        scheduled = true;
      }
    );
  };
  schedule_outputs(surface);
  if (!scheduled && root != surface)
    schedule_outputs(root);

  if (!scheduled) {
    // A newly created surface (or popup) has no current_outputs until its
    // first frame is presented and enter is sent. Do not lose that first
    // commit.
    auto entity = output::current(world);
    if (entity != entt::null)
      request_output_frame(world, entity);
    else
      request_all_output_frames(world, true);
  }
}

void schedule_visual_change(
  hierro::World& world,
  const Rect<double>& previous,
  const Rect<double>& current
) {
  auto view = world.view<Output>();
  for (auto entity : view) {
    auto geometry = output::logical_geometry(world, entity);
    if (!previous.intersects(geometry) && !current.intersects(geometry))
      continue;
    request_output_frame(world, entity);
  }
}

void wake_outputs(hierro::World& world) {
  output::wake_all(world);
}

void drain_output_frame_requests(hierro::World& world) {
  auto* events =
    world.try_resource<hierro::Events<OutputFrameRequestedEvent>>();
  if (!events)
    return;

  std::vector<entt::entity> pending;
  events->for_each([&](const OutputFrameRequestedEvent& event) {
    if (event.output == entt::null)
      return;
    if (std::ranges::find(pending, event.output) == pending.end())
      pending.push_back(event.output);
  });
  events->clear();

  bool scheduled_any = false;
  for (auto entity : pending) {
    auto* out = world.try_get_mut<Output>(entity);
    if (out && out->handle && out->handle->enabled) {
      wlr_output_schedule_frame(out->handle);
      scheduled_any = true;
    }
  }
  // Idle outputs schedule their frame via wl_event_loop_add_idle(). Dispatch
  // those idle callbacks now so handle_output_frame() sets needs_render before
  // FrameExtract/FrameRender run in this same tick instead of waiting for the
  // next WaylandDispatch iteration.
  if (scheduled_any) {
    if (auto* wayland = world.try_resource<WaylandState>();
        wayland && wayland->display) {
      wl_event_loop_dispatch_idle(wl_display_get_event_loop(wayland->display));
    }
  }
}

void finish_frame_plan(
  hierro::World& world,
  entt::entity entity,
  const OutputFrameState& output,
  OutputCompositorState& state,
  FramePlan& plan
) {
  auto* out = world.try_get_mut<Output>(entity);
  if (!out || !out->handle)
    return;

  // Cursor-only frames reuse the last full pass's primary-output
  // assignments: the scene, output box, and scale are all unchanged
  // since then, so enter/leave and scale notifications are already
  // correct and only the per-surface flags need restoring.
  if (
    !state.surfaces_dirty && state.initialized
    && state.logical_box.x == plan.logical_box.x
    && state.logical_box.y == plan.logical_box.y
    && state.logical_box.width == plan.logical_box.width
    && state.logical_box.height == plan.logical_box.height
    && state.scale == output.scale
  ) {
    for (auto& surface : plan.surfaces)
      surface.primary_output =
        surface.surface && state.primary_surfaces.contains(surface.surface);
    return;
  }

  struct Candidate {
    entt::entity output;
    wlr_box box;
  };

  std::vector<Candidate> candidates;
  auto outputs = world.view<Output>();
  for (auto candidate_entity : outputs) {
    auto& candidate = outputs.get<Output>(candidate_entity);
    if (!candidate.handle || !candidate.handle->enabled)
      continue;
    candidates.push_back(
      Candidate {
        .output = candidate_entity,
        .box =
          wlr::to_wlr_box(output::logical_geometry(world, candidate_entity)),
      }
    );
  }

  auto primary_output_for_box = [&](const wlr_box& box) -> entt::entity {
    entt::entity best = entt::null;
    int best_area = 0;
    for (auto& candidate : candidates) {
      wlr_box intersection;
      if (!wlr_box_intersection(&intersection, &box, &candidate.box))
        continue;
      auto area = intersection.width * intersection.height;
      if (best == entt::null || area > best_area) {
        best = candidate.output;
        best_area = area;
      }
    }
    return best;
  };

  std::unordered_set<wlr_surface*> entered_surfaces;
  entered_surfaces.reserve(plan.surfaces.size());

  auto& tracker = world.resource<SurfaceExtensionsState>();
  auto scale = out->handle->scale;
  for (auto& surface : plan.surfaces) {
    surface.primary_output = primary_output_for_box(surface.dst_box) == entity;
    if (!surface.surface)
      continue;

    tracker.track_surface(surface.surface);

    bool newly_entered = !state.entered_surfaces.contains(surface.surface);
    if (newly_entered && out->handle)
      wlr_surface_send_enter(surface.surface, out->handle);

    if (surface.primary_output && out->handle) {
      auto scale_it = state.notified_scales.find(surface.surface);
      if (
        scale_it == state.notified_scales.end() || scale_it->second != scale
      ) {
        tracker.notify_scale(surface.surface, scale);
        state.notified_scales[surface.surface] = scale;
      }
    } else {
      state.notified_scales.erase(surface.surface);
    }

    entered_surfaces.insert(surface.surface);
  }

  if (out->handle) {
    for (auto* surface : state.entered_surfaces) {
      if (entered_surfaces.contains(surface))
        continue;
      wlr_surface_send_leave(surface, out->handle);
      state.notified_scales.erase(surface);
    }
  }
  state.entered_surfaces = std::move(entered_surfaces);
  state.primary_surfaces.clear();
  for (auto& surface : plan.surfaces)
    if (surface.primary_output && surface.surface)
      state.primary_surfaces.insert(surface.surface);
  state.surfaces_dirty = false;
  (void)output;
}

void cancel_output_retry(OutputCompositorState& state) {
  state.retry_source.reset();
  state.retry_failures = 0;
  state.retry_entity = entt::null;
}

namespace {

  void handle_output_retry(OutputCompositorState* state) {
    auto* out = state->world->try_get_mut<Output>(state->retry_entity);
    if (out && out->handle && out->handle->enabled)
      wlr_output_schedule_frame(out->handle);
  }

} // namespace

void schedule_output_retry(
  hierro::World& world,
  entt::entity entity,
  OutputCompositorState& state
) {
  auto* out = world.try_get_mut<Output>(entity);
  if (!out || !out->handle || !out->handle->enabled)
    return;

  state.world = &world;
  state.retry_entity = entity;
  state.retry_failures = std::min<uint32_t>(state.retry_failures + 1, 5);
  auto delay = std::min<uint32_t>(16u << (state.retry_failures - 1), 250u);

  if (!state.retry_source) {
    auto* display = world.resource<WaylandState>().display;
    if (!display) {
      wlr_output_schedule_frame(out->handle);
      return;
    }
    auto* loop = wl_display_get_event_loop(display);
    if (!state.retry_source.create(loop, [&state] {
          handle_output_retry(&state);
        })) {
      wlr_output_schedule_frame(out->handle);
      return;
    }
  }
  state.retry_source.arm(std::chrono::milliseconds(delay));
}

void reset_output_compositor(hierro::World& world, entt::entity entity) {
  auto* state = world.try_get_mut<OutputCompositorState>(entity);
  if (!state)
    return;
  auto* out = world.try_get_mut<Output>(entity);
  if (out && out->handle) {
    for (auto* surface : state->entered_surfaces)
      wlr_surface_send_leave(surface, out->handle);
  }
  cancel_output_retry(*state);
  state->initialized = false;
  state->logical_box = {};
  state->scale = 1.f;
  state->transform = WL_OUTPUT_TRANSFORM_NORMAL;
  state->software_cursor = false;
  state->force_full_redraw = true;
  state->damage_dirty = false;
  state->needs_render = false;
  state->entered_surfaces.clear();
  state->notified_scales.clear();
  state->previous_surfaces.clear();
  state->previous_rects.clear();
  state->surfaces_dirty = true;
  state->primary_surfaces.clear();
  state->orphan_damage.clear();
  state->pending_surface_damage.clear();
  state->scratch_surfaces.clear();
  state->scratch_rects.clear();
  state->surface_index.clear();
  state->spare_plan = {};
}

void remove_output_compositor(hierro::World& world, entt::entity entity) {
  reset_output_compositor(world, entity);
}

void forget_surface(hierro::World& world, wlr_surface* surface) {
  if (!surface)
    return;
  for (auto [entity, state] : world.view<OutputCompositorState>().each()) {
    (void)entity;
    state.entered_surfaces.erase(surface);
    state.notified_scales.erase(surface);
    state.primary_surfaces.erase(surface);
    state.pending_surface_damage.erase(surface);
    for (auto& previous : state.previous_surfaces) {
      if (previous.surface == surface)
        state.orphan_damage.push_back(previous.dst_box);
    }
    std::erase_if(
      state.previous_surfaces,
      [&](const PreviousSurface& previous) {
        return previous.surface == surface;
      }
    );
  }
}

} // namespace ura
