#include "scene/frame_scheduler.hpp"

#include <algorithm>
#include <optional>
#include <utility>

#include "core/wayland_state.hpp"
#include "internal/wlr_headers.hpp"
#include "scene/frame_profile.hpp"
#include "scene/frame_world.hpp"
#include "view/output.hpp"

namespace ura {

namespace {

  bool has_software_cursor(wlr_output* output) {
    wlr_output_cursor* cursor;
    wl_list_for_each(cursor, &output->cursors, link) {
      if (
        cursor->enabled && cursor->visible && cursor != output->hardware_cursor
      )
        return true;
    }
    return false;
  }

  std::optional<OutputFrameState>
  make_output_state(hierro::World& world, entt::entity entity) {
    auto& registry = world.registry();
    auto* out = registry.try_get<Output>(entity);
    auto* render = registry.try_get<OutputRenderState>(entity);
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
      .logical_box = geometry.to_wlr_box(),
      .scale = out->handle->scale,
      .transform = out->handle->transform,
      .software_cursor = has_software_cursor(out->handle),
      .damage_ring = render->damage_ring.get(),
      .background_color = out->background_color,
      .attach_render_locks = out->handle->attach_render_locks,
    };
  }

} // namespace

UraFrameScheduler::UraFrameScheduler(
  UraFramePlanner& planner,
  UraFrameProfiler& profiler
) :
  planner(planner),
  profiler(profiler) {}

UraFrameScheduler::~UraFrameScheduler() {
  this->shutdown();
}

void UraFrameScheduler::shutdown() {
  for (auto& [output, retry] : this->retries) {
    (void)output;
    if (retry->source)
      wl_event_source_remove(retry->source);
    retry->source = nullptr;
  }
  this->retries.clear();
}

int UraFrameScheduler::handle_retry(void* data) {
  auto* retry = static_cast<RetryState*>(data);
  auto* out = ura::world().registry().try_get<Output>(retry->output);
  if (out && out->handle && out->handle->enabled)
    wlr_output_schedule_frame(out->handle);
  return 0;
}

void UraFrameScheduler::schedule_retry(entt::entity output) {
  auto* out = ura::world().registry().try_get<Output>(output);
  if (!out || !out->handle || !out->handle->enabled)
    return;

  auto it = this->retries.find(output);
  if (it == this->retries.end()) {
    auto retry = std::make_shared<RetryState>();
    retry->output = output;
    it = this->retries.emplace(output, std::move(retry)).first;
  }

  auto& retry = *it->second;
  retry.failures = std::min<uint32_t>(retry.failures + 1, 5);
  auto delay = std::min<uint32_t>(16u << (retry.failures - 1), 250u);

  if (!retry.source) {
    if (!wayland_state().display) {
      wlr_output_schedule_frame(out->handle);
      return;
    }
    auto* loop = wl_display_get_event_loop(wayland_state().display);
    retry.source = wl_event_loop_add_timer(loop, handle_retry, &retry);
    if (!retry.source) {
      wlr_output_schedule_frame(out->handle);
      return;
    }
  }
  wl_event_source_timer_update(retry.source, static_cast<int>(delay));
}

void UraFrameScheduler::cancel_retry(entt::entity output) {
  auto it = this->retries.find(output);
  if (it == this->retries.end())
    return;
  if (it->second->source)
    wl_event_source_remove(it->second->source);
  this->retries.erase(it);
}

void UraFrameScheduler::invalidate() {
  this->all_dirty = true;
  this->world_dirty = true;
}

void UraFrameScheduler::mark_output_dirty(entt::entity output) {
  (void)output;
  this->world_dirty = true;
}

void UraFrameScheduler::mark_output_damage(entt::entity output) {
  (void)output;
}

void UraFrameScheduler::invalidate_output(entt::entity output) {
  this->cancel_retry(output);
  this->pending_states.erase(output);
  this->spare_plans.erase(output);
  this->planner.reset_output(output);
  this->all_dirty = true;
  this->world_dirty = true;
}

void UraFrameScheduler::ensure_world() {
  if (!this->world_dirty)
    return;
  this->world_builder.build(this->world);
  this->world_dirty = false;
}

FramePlan UraFrameScheduler::take_spare(entt::entity output) {
  auto it = this->spare_plans.find(output);
  if (it == this->spare_plans.end())
    return {};
  auto plan = std::move(it->second);
  this->spare_plans.erase(it);
  return plan;
}

void UraFrameScheduler::recycle(entt::entity output, FramePlan&& plan) {
  if (output == entt::null)
    return;
  plan.output = nullptr;
  plan.damage_ring = nullptr;
  plan.render_timeline = nullptr;
  plan.render_point = 0;
  plan.logical_box = {};
  plan.background_color = { { 0.f, 0.f, 0.f, 1.f } };
  plan.surfaces.clear();
  plan.rects.clear();
  plan.operations.clear();
  plan.damage.clear();
  plan.full_redraw = false;
  plan.retained_buffers = nullptr;
  plan.allow_direct_scanout = false;
  this->spare_plans[output] = std::move(plan);
}

FramePlan UraFrameScheduler::take(entt::entity output) {
  auto start = UraFrameProfiler::Clock::now();
  if (this->all_dirty || this->world_dirty) {
    this->ensure_world();
    this->all_dirty = false;
  }
  auto after_world = UraFrameProfiler::Clock::now();

  auto state = make_output_state(ura::world(), output);
  if (!state || !state->enabled) {
    this->planner.reset_output(output);
    this->spare_plans.erase(output);
    return {};
  }

  auto* previous = this->planner.prepare_output(output);
  UraFramePlanner::OutputState next;
  auto plan =
    this->planner
      .build(*state, *previous, next, this->world, this->take_spare(output));
  auto after_plan = UraFrameProfiler::Clock::now();
  this->planner.finish_plan(output, plan);
  auto after_merge = UraFrameProfiler::Clock::now();

  this->pending_states[output] = std::move(next);

  this->profiler.record_frame(
    after_world - start,
    after_plan - after_world,
    after_merge - after_plan,
    1,
    this->world.items,
    this->world.surfaces.size(),
    this->world.rects.size(),
    this->world.operations.size()
  );
  return plan;
}

void UraFrameScheduler::commit(entt::entity output) {
  this->cancel_retry(output);
  auto it = this->pending_states.find(output);
  if (it == this->pending_states.end())
    return;
  this->planner.commit_state(output, std::move(it->second));
  this->pending_states.erase(it);
}

void UraFrameScheduler::abort_frame(entt::entity output) {
  auto* out = ura::world().registry().try_get<Output>(output);
  if (!out || !out->handle || !out->handle->enabled) {
    this->invalidate_output(output);
    return;
  }

  this->pending_states.erase(output);
  this->planner.abort_frame(output);
  this->schedule_retry(output);
}

void UraFrameScheduler::remove(entt::entity output) {
  this->cancel_retry(output);
  this->pending_states.erase(output);
  this->spare_plans.erase(output);
  this->planner.remove(output);
  this->all_dirty = true;
  this->world_dirty = true;
}

} // namespace ura
