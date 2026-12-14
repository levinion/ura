#include "view/output.hpp"
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdlib>
#include <ranges>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include "view/protocols.hpp"
#include "core/entity.hpp"
#include "core/log.hpp"
#include "core/wlr.hpp"
#include "core/app.hpp"
#include "view/ext_workspace.hpp"
#include "core/wlr_headers.hpp"
extern "C" {
#include <wlr/render/swapchain.h>
}
#include "scene/components.hpp"
#include "render/compositor.hpp"
#include "render/renderer.hpp"
#include "render/planner.hpp"
#include "render/plan.hpp"
#include "scene/scene.hpp"
#include "seat/seat.hpp"
#include "seat/cursor.hpp"
#include "util/rect.hpp"
#include "util/tag.hpp"
#include "render/plugin.hpp"
#include "view/frozen_surface_store.hpp"
#include "view/layer_shell.hpp"
#include "view/session_lock.hpp"
#include "view/surface_extensions.hpp"
#include "view/toplevel.hpp"
#include "view/client.hpp"
#include "script/events.hpp"
#include "script/plugin.hpp"

namespace ura {

namespace {

  void handle_output_frame(hierro::World& world, entt::entity entity);
  void handle_output_request_state(
    hierro::World& world,
    entt::entity entity,
    wlr_output_event_request_state* event
  );
  void handle_output_damage(
    hierro::World& world,
    entt::entity entity,
    wlr_output_event_damage* event
  );

  void send_frame_done(wlr_surface* surface, const timespec& now) {
    wlr_surface_send_frame_done(surface, &now);
  }

  // Releases the wp_linux_drm_syncobj_v1 release timeline of every surface the
  // frame sampled (or skipped). Clients reuse their buffers on this signal;
  // without it DMA-BUF clients block forever.
  void signal_release_timelines(const FramePlan& plan) {
    for (const auto& frame_surface : plan.surfaces) {
      auto* surface = frame_surface.surface;
      if (!surface)
        continue;
      auto* sync = wlr_linux_drm_syncobj_v1_get_surface_state(surface);
      if (
        sync && surface->buffer && surface->buffer->base.n_locks > 0
        && !wlr_linux_drm_syncobj_v1_state_signal_release_with_buffer(
          sync,
          &surface->buffer->base
        )
      )
        ura::log::error("Failed to signal surface release timeline");
    }
  }

  // Opt-in slow-frame diagnostics. Read once; unset means zero overhead on
  // the hot path (a single predictable branch).
  bool frame_trace_enabled() {
    static const bool enabled = [] {
      const auto* value = std::getenv("URA_FRAME_TRACE");
      return value && std::string_view(value) == "1";
    }();
    return enabled;
  }

  void handle_output_needs_frame(hierro::World& world, entt::entity entity);
  void handle_output_destroy(hierro::World& world, entt::entity entity);

  bool has_software_cursor(wlr_output* output) {
    bool found = false;
    wlr::for_each<wlr_output_cursor>(
      &output->cursors,
      &wlr_output_cursor::link,
      [&](wlr_output_cursor& cursor) {
        if (
          cursor.enabled && cursor.visible && &cursor != output->hardware_cursor
        )
          found = true;
      }
    );
    return found;
  }

  std::optional<OutputFrameState>
  make_output_state(hierro::World& world, entt::entity entity) {
    auto& registry = world;
    auto* out = registry.try_get_mut<Output>(entity);
    auto* render = registry.try_get_mut<OutputRenderState>(entity);
    if (!out || !out->handle || !render)
      return {};
    auto geometry = output::logical_geometry(world, entity);
    if (geometry.width <= 0 || geometry.height <= 0)
      return {};
    return OutputFrameState {
      .output = entity,
      .native = out->handle,
      .enabled = out->handle->enabled,
      .name = out->name,
      .logical_box = wlr::to_wlr_box(geometry),
      .scale = out->handle->scale,
      .transform = out->handle->transform,
      .software_cursor = has_software_cursor(out->handle),
      .damage_ring = render->damage_ring.get(),
      .background_color = out->background_color,
      .attach_render_locks = out->handle->attach_render_locks,
    };
  }

  std::vector<entt::entity>
  layer_shells_for_output(hierro::World& world, entt::entity output_entity) {
    std::vector<entt::entity> result;
    auto view = world.view<LayerShell>();
    for (auto entity : view) {
      auto& shell = view.get<LayerShell>(entity);
      if (shell.output == output_entity)
        result.push_back(entity);
    }
    return result;
  }

  std::vector<entt::entity> layer_shells_for_layer(
    hierro::World& world,
    entt::entity output_entity,
    LayerShellLayer layer
  ) {
    std::vector<entt::entity> result;
    auto& registry = world;
    for (auto entity : layer_shells_for_output(world, output_entity)) {
      if (registry.get_mut<LayerShell>(entity).layer != layer)
        continue;
      result.push_back(entity);
    }
    std::ranges::sort(result, [&](entt::entity lhs, entt::entity rhs) {
      auto* left = registry.try_get_mut<ZOrder>(lhs);
      auto* right = registry.try_get_mut<ZOrder>(rhs);
      auto left_order = left ? left->order : 0;
      auto right_order = right ? right->order : 0;
      if (left_order != right_order)
        return left_order < right_order;
      return to_id(lhs) < to_id(rhs);
    });
    return result;
  }

  Output* output_component(hierro::World& world, entt::entity entity) {
    return world.try_get_mut<Output>(entity);
  }

  // Publishes the compositor's current output state to the output manager
  // clients. The configuration is rebuilt from the Output components, so it
  // never carries a stale or empty client request (for example wlr-randr's
  // `--on` with an empty mode).
  void publish_output_manager_config(hierro::World& world) {
    auto* state = world.try_resource<OutputProtocolState>();
    if (!state || !state->output_manager)
      return;
    auto* configuration = wlr_output_configuration_v1_create();
    if (!configuration)
      return;
    for (auto output_entity : world.view<Output>()) {
      auto* candidate = output_component(world, output_entity);
      if (candidate && candidate->handle)
        wlr_output_configuration_head_v1_create(
          configuration,
          candidate->handle
        );
    }
    // Takes ownership of the configuration.
    wlr_output_manager_v1_set_configuration(
      state->output_manager,
      configuration
    );
  }

} // namespace

OutputRenderState::OutputRenderState() = default;

OutputRenderState::~OutputRenderState() {
  this->cleanup();
}

OutputRenderState::OutputRenderState(OutputRenderState&& other) noexcept :
  damage_ring(std::move(other.damage_ring)),
  retained_buffers(other.retained_buffers),
  render_timeline(other.render_timeline),
  render_point(other.render_point),
  timeline_supported(other.timeline_supported) {
  other.retained_buffers = { nullptr, nullptr };
  other.render_timeline = nullptr;
  other.render_point = 0;
  other.timeline_supported = std::nullopt;
}

OutputRenderState&
OutputRenderState::operator=(OutputRenderState&& other) noexcept {
  if (this != &other) {
    this->cleanup();
    this->damage_ring = std::move(other.damage_ring);
    this->retained_buffers = other.retained_buffers;
    this->render_timeline = other.render_timeline;
    this->render_point = other.render_point;
    this->timeline_supported = other.timeline_supported;
    other.retained_buffers = { nullptr, nullptr };
    other.render_timeline = nullptr;
    other.render_point = 0;
    other.timeline_supported = std::nullopt;
  }
  return *this;
}

void OutputRenderState::cleanup() {
  if (this->render_timeline) {
    wlr_drm_syncobj_timeline_signal(this->render_timeline, UINT64_MAX);
    wlr_drm_syncobj_timeline_unref(this->render_timeline);
    this->render_timeline = nullptr;
  }
  for (auto*& buffer : this->retained_buffers) {
    if (buffer) {
      wlr_buffer_unlock(buffer);
      buffer = nullptr;
    }
  }
  this->render_point = 0;
  this->timeline_supported = std::nullopt;
}

namespace output {

  entt::entity spawn(hierro::World& world, wlr_output* handle) {
    if (!handle)
      return entt::null;

    auto entity = world.spawn();
    auto& registry = world;
    Output component;
    component.handle = handle;
    component.name = handle->name;
    registry.emplace<Output>(entity, std::move(component));
    registry.emplace_or_replace<OutputTags>(entity);
    registry.emplace_or_replace<OutputRenderState>(entity);

    handle->data = entity_to_userdata(entity);

    auto* script = world.try_resource<ScriptState>();
    auto default_tags =
      script ? script->default_output_tags : std::vector<std::string> { ":1" };
    auto& tags = registry.get_mut<OutputTags>(entity).values;
    tags.clear();
    for (auto& value : default_tags) {
      if (auto tag = Tag::parse_or_default(value))
        tags.push_back(std::move(*tag));
    }
    if (tags.empty())
      tags.push_back(Tag { .name_space = "", .index = 1 });
    std::ranges::sort(tags, TagLess {});

    auto& out = registry.get_mut<Output>(entity);
    out.background_color = util::hex2rgba("#111B1D").value();

    if (
      !wlr_output_init_render(
        handle,
        world.resource<RenderState>().allocator,
        world.resource<RenderState>().renderer
      )
    )
      log::warn(
        "Failed to initialize the renderer for output '{}'",
        handle->name
      );

    auto& render = registry.get_mut<OutputRenderState>(entity);
    if (
      wlr_backend_is_drm(handle->backend) && handle->backend->features.timeline
      && world.resource<RenderState>().renderer->features.timeline
    ) {
      int drm_fd =
        wlr_renderer_get_drm_fd(world.resource<RenderState>().renderer);
      if (drm_fd >= 0) {
        render.render_timeline = wlr_drm_syncobj_timeline_create(drm_fd);
        if (render.render_timeline) {
          // Pre-signal point 1 as the reserved probe point for
          // should_use_timeline(): exporting a not-yet-signaled point
          // from wlr_output_test_state fails in the DRM backend
          // (drmSyncobjTransfer: Invalid argument), which would cache
          // timeline_supported=false for the whole session. Real frame
          // points therefore start at 2 via ++render->render_point.
          wlr_drm_syncobj_timeline_signal(render.render_timeline, 1);
          render.render_point = 1;
        }
      }
    }

    auto restored_context = restore_context(world, entity);
    auto resume = restored_context.has_value();
    auto restored_geometry =
      restored_context ? restored_context->logical_geometry : Rect<int> {};
    out.last_notified_scale = scale(world, entity);

    auto& signals = registry.get_mut<Output>(entity).listeners;
    signals.connect(&handle->events.frame, [&world, entity] {
      handle_output_frame(world, entity);
    });
    signals.connect<wlr_output_event_damage>(
      &handle->events.damage,
      [&world, entity](wlr_output_event_damage* event) {
        handle_output_damage(world, entity, event);
      }
    );
    signals.connect(&handle->events.needs_frame, [&world, entity] {
      handle_output_needs_frame(world, entity);
    });
    signals.connect<wlr_output_event_request_state>(
      &handle->events.request_state,
      [&world, entity](wlr_output_event_request_state* event) {
        handle_output_request_state(world, entity, event);
      }
    );
    signals.connect(&handle->events.destroy, [&world, entity] {
      handle_output_destroy(world, entity);
    });

    if (resume && restored_geometry.width > 0 && restored_geometry.height > 0) {
      wlr_output_layout_add(
        world.resource<WaylandState>().output_layout,
        handle,
        restored_geometry.x,
        restored_geometry.y
      );
    } else {
      wlr_output_layout_add_auto(
        world.resource<WaylandState>().output_layout,
        handle
      );
    }

    auto& current = registry.get_mut<Output>(entity);
    current.usable_area = logical_geometry(world, entity);
    current.last_logical_geometry = current.usable_area;
    current.last_geometry_enabled =
      current.usable_area.width > 0 && current.usable_area.height > 0;

    for (auto shell_entity : layer_shells_for_output(world, entity))
      layer_shell::refresh_visibility(world, shell_entity, true);

    refresh_geometry(world, entity);

    publish_output_manager_config(world);

    if (world.resource<WaylandState>().ext_workspace) {
      world.resource<WaylandState>().ext_workspace->add_output(world, entity);
      world.resource<WaylandState>().ext_workspace->refresh();
    }

    auto args = glz::generic { { "id", id(world, entity) } };
    if (resume)
      emit_compositor_event(world, "output.resume", args);
    else
      emit_compositor_event(world, "output.add", std::move(args));

    return entity;
  }

  entt::entity find_by_wlr(hierro::World& world, wlr_output* handle) {
    if (!handle)
      return entt::null;
    auto entity = entity_from_userdata(handle->data);
    if (entity != entt::null && world.has<Output>(entity))
      return entity;
    auto view = world.view<Output>();
    for (auto candidate : view) {
      if (view.get<Output>(candidate).handle == handle)
        return candidate;
    }
    return entt::null;
  }

  entt::entity find_by_name(hierro::World& world, std::string_view name) {
    auto view = world.view<Output>();
    for (auto entity : view) {
      if (view.get<Output>(entity).name == name)
        return entity;
    }
    return entt::null;
  }

  entt::entity find_by_id(hierro::World& world, uint64_t id) {
    auto entity = ura::from_id(id);
    return world.valid(entity) && world.has<Output>(entity) ? entity
                                                            : entt::null;
  }

  entt::entity current(hierro::World& world) {
    auto* seat = world.try_resource<SeatState>();
    auto* wayland = world.try_resource<WaylandState>();
    if (!seat || !seat->seat || !wayland || !wayland->output_layout)
      return entt::null;

    auto [px, py] = world.resource<CursorState>().position();
    auto* handle = wlr_output_layout_output_at(wayland->output_layout, px, py);
    if (!handle) {
      double x, y;
      wlr_output_layout_closest_point(
        wayland->output_layout,
        nullptr,
        px,
        py,
        &x,
        &y
      );
      handle = wlr_output_layout_output_at(wayland->output_layout, x, y);
    }
    return find_by_wlr(world, handle);
  }

  void wake_all(hierro::World& world) {
    auto view = world.view<Output>();
    for (auto entity : view) {
      auto& out = view.get<Output>(entity);
      if (out.dpms_off)
        set_dpms_mode(world, entity, true);
    }
  }

  void refresh_geometry(hierro::World& world, entt::entity entity) {
    auto* out = output_component(world, entity);
    if (!out)
      return;
    if (auto* render = world.try_get_mut<OutputRenderState>(entity))
      render->timeline_supported = std::nullopt;
    if (auto* compositor = world.try_get_mut<OutputCompositorState>(entity))
      compositor->surfaces_dirty = true;
    auto geometry = logical_geometry(world, entity);
    bool enabled_geometry = geometry.width > 0 && geometry.height > 0;
    bool scale_changed = out->last_notified_scale != scale(world, entity)
      || (enabled_geometry && !out->last_geometry_enabled);
    out->last_notified_scale = scale(world, entity);
    out->last_geometry_enabled = enabled_geometry;
    if (enabled_geometry)
      out->last_logical_geometry = geometry;

    for (auto shell_entity : layer_shells_for_output(world, entity)) {
      layer_shell::refresh_visibility(world, shell_entity, enabled_geometry);
      if (enabled_geometry && scale_changed) {
        auto& shell = world.get_mut<LayerShell>(shell_entity);
        if (shell.surface && shell.surface->surface)
          world.resource<SurfaceExtensionsState>().notify_scale(
            shell.surface->surface,
            scale(world, entity)
          );
      }
    }
    if (out->session_lock_surface != entt::null) {
      auto lock_entity = out->session_lock_surface;
      auto* lock = world.try_get_mut<SessionLockSurface>(lock_entity);
      if (lock && lock->surface) {
        if (enabled_geometry) {
          wlr_session_lock_surface_v1_configure(
            lock->surface,
            geometry.width,
            geometry.height
          );
        }
        session_lock::update_scene_geometry(world, lock_entity);
        session_lock::update_visibility(world, lock_entity);
      }
    }
    configure_layers(world, entity);
    if (!enabled_geometry)
      reset_output_compositor(world, entity);
    request_all_output_frames(world, true);
  }

  void set_scale(hierro::World& world, entt::entity entity, float value) {
    auto* out = output_component(world, entity);
    if (!out || !out->handle || out->handle->scale == value)
      return;
    out->handle->scale = value;
    refresh_geometry(world, entity);
    for (auto* toplevel : toplevel::all(world)) {
      if (toplevel->output_entity() == entity)
        toplevel->set_scale(value);
    }
  }

  float scale(hierro::World& world, entt::entity entity) {
    auto* out = output_component(world, entity);
    return out && out->handle ? out->handle->scale : 1.f;
  }

  Rect<int> physical_geometry(hierro::World& world, entt::entity entity) {
    auto* out = output_component(world, entity);
    if (!out || !out->handle)
      return {};
    return { 0, 0, out->handle->width, out->handle->height };
  }

  Rect<int> logical_geometry(hierro::World& world, entt::entity entity) {
    auto* out = output_component(world, entity);
    if (!out || !out->handle)
      return {};
    wlr_box box {};
    if (!wlr_output_layout_get(
          world.resource<WaylandState>().output_layout,
          out->handle
        ))
      return {};
    wlr_output_layout_get_box(
      world.resource<WaylandState>().output_layout,
      out->handle,
      &box
    );
    return { box.x, box.y, box.width, box.height };
  }

  void set_dpms_mode(hierro::World& world, entt::entity entity, bool flag) {
    auto* out = output_component(world, entity);
    if (!out || !out->handle)
      return;
    if (flag) {
      if (out->handle->enabled) {
        out->dpms_off = false;
        return;
      }
    } else if (!out->handle->enabled) {
      out->dpms_off = true;
      return;
    }

    wlr_output_state state {};
    wlr_output_state_init(&state);
    wlr_output_state_set_enabled(&state, flag);
    bool committed = wlr_output_commit_state(out->handle, &state);
    wlr_output_state_finish(&state);
    if (!committed) {
      log::error("Failed to set DPMS {} for output {}", flag, out->name);
      return;
    }
    out->dpms_off = !flag;
    refresh_geometry(world, entity);
    reset_output_compositor(world, entity);
    request_all_output_frames(world, true);
  }

  void configure_layers(hierro::World& world, entt::entity entity) {
    auto* out = output_component(world, entity);
    if (!out)
      return;
    auto geometry = logical_geometry(world, entity);
    if (geometry.width <= 0 || geometry.height <= 0) {
      for (auto shell_entity : layer_shells_for_output(world, entity))
        layer_shell::refresh_visibility(world, shell_entity, false);
      if (out->usable_area.empty())
        return;
      out->usable_area = {};
      emit_compositor_event(
        world,
        "output.usable_geometry",
        glz::generic { { "id", id(world, entity) } }
      );
      return;
    }

    auto full_area = wlr::to_wlr_box(geometry);
    auto usable_area = full_area;
    for (auto exclusive : { true, false }) {
      for (auto layer : { LayerShellLayer::Overlay,
                          LayerShellLayer::Top,
                          LayerShellLayer::Bottom,
                          LayerShellLayer::Background }) {
        for (auto shell_entity : layer_shells_for_layer(world, entity, layer)) {
          auto* shell = world.try_get_mut<LayerShell>(shell_entity);
          if (!shell || !shell->surface || !shell->surface->initialized)
            continue;
          bool has_exclusive = shell->surface->current.exclusive_zone > 0;
          if (has_exclusive != exclusive)
            continue;
          layer_shell::configure(world, shell_entity, &full_area, &usable_area);
        }
      }
    }
    // Layer-shell exclusive-zone handling is performed by each surface's
    // configure() implementation; preserve the existing single pass order.
    if (
      out->usable_area.x != usable_area.x || out->usable_area.y != usable_area.y
      || out->usable_area.width != usable_area.width
      || out->usable_area.height != usable_area.height
    ) {
      out->usable_area = wlr::from_wlr_box<int>(usable_area);
      emit_compositor_event(
        world,
        "output.usable_geometry",
        glz::generic { { "id", id(world, entity) } }
      );
    }
  }

  void
  commit(hierro::World& world, entt::entity entity, const RenderScene& scene) {
    auto* out = output_component(world, entity);
    auto* state = world.try_get_mut<OutputCompositorState>(entity);
    auto* render = world.try_get_mut<OutputRenderState>(entity);
    if (!out || !out->handle || !state || !render)
      return;

    auto frame_state = make_output_state(world, entity);
    if (!frame_state || !frame_state->enabled) {
      reset_output_compositor(world, entity);
      return;
    }

    const bool trace = frame_trace_enabled();
    const auto trace_start = trace ? std::chrono::steady_clock::now()
                                   : std::chrono::steady_clock::time_point {};
    auto plan = build_frame_plan(
      *frame_state,
      *state,
      scene,
      std::move(state->spare_plan)
    );
    finish_frame_plan(world, entity, *frame_state, *state, plan);
    const auto trace_planned = trace ? std::chrono::steady_clock::now()
                                     : std::chrono::steady_clock::time_point {};

    if (out->handle->attach_render_locks > 0 && !plan.full_redraw) {
      plan.full_redraw = true;
      plan.damage.push_back(plan.logical_box);
    }
    // Holding extra buffers forces a three-buffer rotation, which is only
    // useful for renderers that hand the scanout buffer straight to the GPU
    // (NVIDIA + DSC). The SHM readback path paints every buffer itself, so it
    // keeps the plain two-buffer rotation the damage ring expects.
    auto* renderer = world.try_resource<RenderState>();
    if (
      renderer && renderer->renderer
      && wlr_renderer_get_texture_formats(
        renderer->renderer,
        WLR_BUFFER_CAP_DMABUF
      )
    ) {
      plan.retained_buffers = &render->retained_buffers;
    } else {
      for (auto*& buffer : render->retained_buffers) {
        if (!buffer)
          continue;
        wlr_buffer_unlock(buffer);
        buffer = nullptr;
      }
    }
    if (render->render_timeline) {
      plan.render_timeline = render->render_timeline;
      plan.render_point = ++render->render_point;
    }
    plan.timeline_supported = &render->timeline_supported;

    if (plan.logical_box.width <= 0 || plan.logical_box.height <= 0) {
      reset_output_compositor(world, entity);
      return;
    }
    // Cursor movement and other output-level damage are collected in the
    // damage ring by handle_output_damage(). Those frames still need to be
    // rendered, but only for the damaged region, so an idle desktop keeps
    // skipping work while a moving cursor repaints just its own box.
    const auto* ring = render->damage_ring.get();
    const bool ring_dirty =
      ring && pixman_region32_not_empty(&ring->current);
    if (!plan.full_redraw && plan.damage.empty() && !ring_dirty) {
      // Skipping the present leaves wlroots' needs_frame flag set (it is
      // only cleared by a real commit), which would suppress every future
      // needs_frame emission -- including screencopy/ext-image-copy
      // capture requests, which rely on that signal alone to schedule
      // their frame. No capture can be waiting here (a held attach lock
      // forces a full redraw above), so clear the flag to keep the
      // protocol unstuck.
      out->handle->needs_frame = false;
      // No frame is submitted here, so nothing else would release GPU
      // resources that finished earlier or wake the clients whose buffers
      // this skipped frame did not sample.
      if (auto* render_state = world.try_resource<RenderState>())
        (void)collect_retired(*render_state);
      signal_release_timelines(plan);
      // The client that committed frame callbacks (or an empty update)
      // still waits for frame_done before drawing again; skipping the
      // present must not stall it.
      timespec now;
      clock_gettime(CLOCK_MONOTONIC, &now);
      deliver_frame_done(plan, now, send_frame_done);
      commit_frame_state(*state, *frame_state);
      state->spare_plan = std::move(plan);
      return;
    }

    FrameTimings timings;
    bool rendered = render_frame(
      world.resource<RenderState>().renderer,
      plan,
      trace ? &timings : nullptr
    );
    const auto trace_rendered = trace ? std::chrono::steady_clock::now()
                                      : std::chrono::steady_clock::time_point {};
    if (trace) {
      const auto total_ms = std::chrono::duration<double, std::milli>(
                              trace_rendered - trace_start
      )
                              .count();
      if (total_ms > 6.0) {
        const auto plan_ms = std::chrono::duration<double, std::milli>(
                               trace_planned - trace_start
        )
                               .count();
        const auto render_ms = std::chrono::duration<double, std::milli>(
                                 trace_rendered - trace_planned
        )
                                 .count();
        int64_t damage_px = 0;
        for (const auto& box : plan.damage)
          damage_px += static_cast<int64_t>(box.width) * box.height;
        ura::log::warn(
          "slow commit: output {} total {:.1f} ms (plan {:.1f}, render {:.1f}, "
          "commit_state {:.1f}), damage {} rects / {} px",
          out->handle->name,
          total_ms,
          plan_ms,
          render_ms,
          timings.commit_state_ms,
          plan.damage.size(),
          damage_px
        );
      }
    }
    if (!rendered) {
      log::error("Ura frame renderer failed");
      abort_frame(*state);
      schedule_output_retry(world, entity, *state);
      state->spare_plan = std::move(plan);
      return;
    }
    cancel_output_retry(*state);
    commit_frame_state(*state, *frame_state);

    timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    signal_release_timelines(plan);
    deliver_frame_done(plan, now, send_frame_done);
    state->spare_plan = std::move(plan);
  }

  void destroy(hierro::World& world, entt::entity entity) {
    auto* out = output_component(world, entity);
    if (!out)
      return;
    out->listeners = wlr::SignalGroup {};
    if (out->handle)
      out->handle->data = nullptr;
    if (world.resource<WaylandState>().ext_workspace)
      world.resource<WaylandState>().ext_workspace->remove_output(
        world,
        entity
      );
    for (auto* toplevel : toplevel::all(world))
      toplevel->output_destroyed(entity);
    for (auto shell_entity : layer_shells_for_output(world, entity)) {
      layer_shell::refresh_visibility(world, shell_entity, false);
      auto& shell = world.get_mut<LayerShell>(shell_entity);
      if (shell.surface)
        shell.surface->output = nullptr;
      shell.output = entt::null;
    }
    if (out->session_lock_surface != entt::null) {
      auto lock_entity = out->session_lock_surface;
      out->session_lock_surface = entt::null;
      auto* lock = world.try_get_mut<SessionLockSurface>(lock_entity);
      if (lock) {
        lock->output = entt::null;
        session_lock::update_visibility(world, lock_entity);
      }
    }
    save_context(world, entity);
    if (auto* state = world.try_get_mut<OutputRenderState>(entity))
      state->cleanup();
    remove_output_compositor(world, entity);
    if (world.resource<WaylandState>().ext_workspace)
      world.resource<WaylandState>().ext_workspace->refresh();
    destroy_entity(world, entity);
  }

  namespace {

    // Owns the state array returned by wlr_output_configuration_v1_build_state:
    // every entry has to be finished and the array itself released, on all
    // exit paths.
    struct OutputStates {
      struct wlr_backend_output_state* states = nullptr;
      size_t len = 0;

      OutputStates(struct wlr_backend_output_state* data, size_t states_len) :
        states(data),
        len(states_len) {}

      OutputStates(const OutputStates&) = delete;
      OutputStates& operator=(const OutputStates&) = delete;

      ~OutputStates() {
        if (!this->states)
          return;
        for (size_t i = 0; i < this->len; i++)
          wlr_output_state_finish(&this->states[i].base);
        std::free(this->states);
      }

      bool valid() const {
        return this->states && this->len > 0;
      }
    };

  } // namespace

  void apply(
    hierro::World& world,
    entt::entity entity,
    wlr_output_configuration_v1* config
  ) {
    auto* out = output_component(world, entity);
    if (!out || !out->handle || !config)
      return;
    size_t states_len = 0;
    OutputStates states {
      wlr_output_configuration_v1_build_state(config, &states_len),
      states_len,
    };
    if (!states.valid()) {
      wlr_output_configuration_v1_send_failed(config);
      wlr_output_configuration_v1_destroy(config);
      return;
    }

    // A disabled output does not know its resolution anymore: clients such as
    // wlr-randr send `--on` with an empty custom mode, which fails wlroots'
    // "enable an output with a zero mode" state test. Fall back to the
    // preferred mode whenever the requested state has no usable resolution.
    for (size_t i = 0; i < states.len; i++) {
      auto& state = states.states[i].base;
      if (!(state.committed & WLR_OUTPUT_STATE_ENABLED) || !state.enabled)
        continue;
      auto* output = states.states[i].output;
      // Clients such as wlr-randr send a stale zero scale after the output was
      // disabled; wlroots asserts when a surface is told to use scale 0.
      if (
        (state.committed & WLR_OUTPUT_STATE_SCALE) && !(state.scale > 0.f)
      )
        state.scale = 1.f;
      int32_t width = output->width;
      int32_t height = output->height;
      if (state.committed & WLR_OUTPUT_STATE_MODE) {
        width = 0;
        height = 0;
        if (state.mode_type == WLR_OUTPUT_STATE_MODE_FIXED) {
          if (state.mode) {
            width = state.mode->width;
            height = state.mode->height;
          }
        } else {
          width = state.custom_mode.width;
          height = state.custom_mode.height;
        }
      }
      if (width <= 0 || height <= 0) {
        if (auto* mode = wlr_output_preferred_mode(output))
          wlr_output_state_set_mode(&state, mode);
      }
      // wlr_backend_commit() does not attach a buffer for us, but the DRM
      // backend needs a primary frame buffer to light a connector back up.
      // Acquire one from the output swapchain; the compositor repaints into it
      // right after the commit.
      if (state.committed & WLR_OUTPUT_STATE_BUFFER)
        continue;
      if (
        !wlr_output_configure_primary_swapchain(
          output,
          &state,
          &output->swapchain
        )
      ) {
        log::warn(
          "Failed to configure a scanout swapchain for output '{}'",
          output->name
        );
        continue;
      }
      auto* buffer = wlr_swapchain_acquire(output->swapchain);
      if (!buffer) {
        log::warn(
          "Failed to acquire a scanout buffer for output '{}'",
          output->name
        );
        continue;
      }
      wlr_output_state_set_buffer(&state, buffer);
      wlr_buffer_unlock(buffer);
    }

    if (
      wlr_backend_commit(
        world.resource<WaylandState>().backend,
        states.states,
        states.len
      )
    ) {
      wlr::for_each<wlr_output_configuration_head_v1>(
        &config->heads,
        &wlr_output_configuration_head_v1::link,
        [&](wlr_output_configuration_head_v1& head) {
          if (!head.state.enabled) {
            wlr_output_layout_remove(
              world.resource<WaylandState>().output_layout,
              head.state.output
            );
            return;
          }
          wlr_output_layout_add(
            world.resource<WaylandState>().output_layout,
            head.state.output,
            head.state.x,
            head.state.y
          );
          auto output_entity = output::find_by_wlr(world, head.state.output);
          if (output_entity == entt::null)
            return;
          // A newly enabled output has no valid contents yet: repaint it in
          // full and ask for a frame right away.
          if (
            auto* compositor =
              world.try_get_mut<OutputCompositorState>(output_entity)
          )
            compositor->force_full_redraw = true;
          request_output_frame(world, output_entity);
        }
      );
      wlr_output_configuration_v1_send_succeeded(config);
      // The client configuration only describes the request; publish the
      // state the compositor actually applied instead.
      wlr_output_configuration_v1_destroy(config);
      publish_output_manager_config(world);
    } else {
      wlr_output_configuration_v1_send_failed(config);
      wlr_output_configuration_v1_destroy(config);
    }
  }

  void
  set_tags(hierro::World& world, entt::entity entity, std::vector<Tag>&& tags) {
    auto* out = output_component(world, entity);
    if (!out)
      return;
    auto old_tags = world.get_mut<OutputTags>(entity).values;
    auto next_tags = std::move(tags);
    std::ranges::sort(next_tags, TagLess {});
    world.get_mut<OutputTags>(entity).values = std::move(next_tags);
    if (world.resource<WaylandState>().ext_workspace)
      world.resource<WaylandState>().ext_workspace->refresh();
    // Two passes so batch tag switches never stomp historical LRU:
    // unmaps suppress mid-loop refocus and maps suppress focus (the
    // single focus_lru below restores the true most-recent window).
    for (auto* toplevel :
         toplevel::all(world) | std::views::filter([entity](auto* value) {
           return value->output_entity() == entity;
         })) {
      if (!toplevel->is_tag_matched())
        toplevel->unmap(/*refocus_on_unmap=*/false, /*tag_switch=*/true);
    }
    for (auto* toplevel :
         toplevel::all(world) | std::views::filter([entity](auto* value) {
           return value->output_entity() == entity;
         })) {
      if (toplevel->is_tag_matched())
        toplevel->map(/*focus_on_map=*/false);
    }
    world.resource<SeatState>().focus_lru(entity);

    auto tag_names = [](const std::vector<Tag>& values) {
      glz::generic::array_t names;
      names.reserve(values.size());
      for (auto& tag : values) names.emplace_back(tag.name());
      return glz::generic(std::move(names));
    };
    emit_compositor_event(
      world,
      "output.tags",
      glz::generic {
        { "id", id(world, entity) },
        { "from", tag_names(old_tags) },
        { "to", tag_names(world.get_mut<OutputTags>(entity).values) },
      }
    );
  }

  uint64_t id(hierro::World& world, entt::entity entity) {
    (void)world;
    return to_id(entity);
  }

  bool enabled(hierro::World& world, entt::entity entity) {
    auto* out = output_component(world, entity);
    return out && out->handle && out->handle->enabled;
  }

  void save_context(hierro::World& world, entt::entity entity) {
    auto* out = output_component(world, entity);
    if (!out)
      return;
    OutputContext context;
    context.tags = world.get_mut<OutputTags>(entity).values;
    context.logical_geometry = out->last_logical_geometry;
    context.scale = scale(world, entity);
    world.resource<SavedOutputConfigs>().contexts[out->name] =
      std::move(context);
  }

  std::optional<OutputContext>
  restore_context(hierro::World& world, entt::entity entity) {
    auto* out = output_component(world, entity);
    if (!out)
      return {};
    auto it = world.resource<SavedOutputConfigs>().contexts.find(out->name);
    if (it == world.resource<SavedOutputConfigs>().contexts.end())
      return {};
    world.get_mut<OutputTags>(entity).values = it->second.tags;
    if (out->handle)
      out->handle->scale = it->second.scale;
    return it->second;
  }

} // namespace output

} // namespace ura

namespace ura {

namespace {

  void handle_new_output(hierro::World& world, wlr_output* output) {
    output::spawn(world, output);
  }

  void handle_output_frame(hierro::World& world, entt::entity entity) {
    if (auto* state = (world).try_get_mut<OutputCompositorState>(entity)) {
      if (frame_trace_enabled()) {
        // `needs_render` is still set when the previous frame never reached
        // output::commit(): the compositor was behind, not idle.
        const bool pending = state->needs_render;
        const auto interval_ms = state->frame_trace.observe(
          std::chrono::steady_clock::now(),
          true
        );
        if (interval_ms > 0.0) {
          auto* out = world.try_get_mut<Output>(entity);
          ura::log::warn(
            "slow frame: output {} interval {:.1f} ms (previous frame "
            "still pending: {})",
            out && out->handle ? out->handle->name : std::string_view("?"),
            interval_ms,
            pending ? "yes" : "no"
          );
        }
      }
      state->needs_render = true;
      state->damage_dirty = true;
      // A client is reading the output back (screencopy / image copy capture).
      // The whole output has to be re-extracted and repainted, even when the
      // desktop scene did not change since the last frame.
      auto* out = world.try_get_mut<Output>(entity);
      if (out && out->handle && out->handle->attach_render_locks > 0) {
        state->scene_dirty = true;
        state->force_full_redraw = true;
      }
    }
  }

  void handle_output_request_state(
    hierro::World& world,
    entt::entity entity,
    wlr_output_event_request_state* event
  ) {
    auto* out = (world).try_get_mut<Output>(entity);
    if (out && out->handle)
      wlr_output_commit_state(out->handle, event->state);
  }

  void handle_output_damage(
    hierro::World& world,
    entt::entity entity,
    wlr_output_event_damage* event
  ) {
    auto& registry = (world);
    auto* out = registry.try_get_mut<Output>(entity);
    auto* state = registry.try_get_mut<OutputRenderState>(entity);
    if (
      !out || !out->handle || !out->handle->enabled || !event->damage || !state
    )
      return;
    if (auto* ring = state->damage_ring.get())
      wlr_damage_ring_add(ring, event->damage);
    if (auto* compositor = registry.try_get_mut<OutputCompositorState>(entity))
      compositor->damage_dirty = true;
    wlr_output_schedule_frame(out->handle);
  }

  void handle_output_needs_frame(hierro::World& world, entt::entity entity) {
    auto& registry = world;
    auto* out = registry.try_get_mut<Output>(entity);
    if (!out || !out->handle || !out->handle->enabled)
      return;
    if (auto* compositor = registry.try_get_mut<OutputCompositorState>(entity))
      compositor->damage_dirty = true;
    // `needs_frame` fires from wlr_output_schedule_frame() itself (once per
    // frame cycle) as well as from capture clients. Forcing a full redraw
    // here would make every scheduled frame full-screen; captures that
    // actually hold an attach lock already force one via the planner's
    // attach_render_locks check. Scheduling the output frame is enough:
    // handle_output_frame() sets needs_render/damage_dirty (and, under an
    // attach lock, scene_dirty + force_full_redraw itself), so calling
    // request_output_frame() here would only force a redundant
    // extract_render_scene() pass on every frame. (The skip-present path
    // in output::commit() clears wlroots' needs_frame flag so capture
    // requests are never suppressed by an earlier skip.)
    wlr_output_schedule_frame(out->handle);
  }

  void handle_output_destroy(hierro::World& world, entt::entity entity) {
    output::destroy(world, entity);
  }

  void handle_output_manager_apply(
    hierro::World& world,
    wlr_output_configuration_v1* config
  ) {
    auto view = (world).view<Output>();
    if (!view.empty()) {
      output::apply(world, *view.begin(), config);
      return;
    }
    wlr_output_configuration_v1_send_failed(config);
    wlr_output_configuration_v1_destroy(config);
  }

  void handle_output_layout_change(hierro::World& world) {
    auto view = (world).view<Output>();
    for (auto entity : view) output::refresh_geometry(world, entity);
    world.send_event(OutputLayoutChangedEvent {});
  }

  void handle_output_power_manager_set_mode(
    hierro::World& world,
    wlr_output_power_v1_set_mode_event* event
  ) {
    auto entity = output::find_by_wlr(world, event->output);
    if (entity != entt::null)
      output::set_dpms_mode(world, entity, event->mode);
  }

} // namespace

namespace output {

  void install_protocols(hierro::World& world, OutputProtocolState& state) {
    auto* wayland = world.try_resource<WaylandState>();
    if (!wayland || !wayland->backend || !wayland->output_layout)
      return;
    state.signals.connect<wlr_output>(
      &wayland->backend->events.new_output,
      [&world](wlr_output* output) { handle_new_output(world, output); }
    );
    state.signals.connect(&wayland->output_layout->events.change, [&world] {
      handle_output_layout_change(world);
    });
    state.signals.connect<wlr_output_configuration_v1>(
      &state.output_manager->events.apply,
      [&world](wlr_output_configuration_v1* config) {
        handle_output_manager_apply(world, config);
      }
    );
    state.signals.connect<wlr_output_power_v1_set_mode_event>(
      &state.output_power_manager->events.set_mode,
      [&world](wlr_output_power_v1_set_mode_event* event) {
        handle_output_power_manager_set_mode(world, event);
      }
    );
  }

} // namespace output

} // namespace ura
