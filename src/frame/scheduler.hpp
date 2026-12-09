#pragma once

#include <memory>
#include <unordered_map>

#include "core/world_context.hpp"
#include "frame/plan.hpp"
#include "frame/extract.hpp"
#include "frame/planner.hpp"

namespace ura {

class FrameProfiler;

// Single-threaded frame stages:
//   main: build the world snapshot when the scene is dirty
//   main: lazily build one FramePlan per output on demand
//   main: enter/leave, primary-output and frame-done bookkeeping
//   main/GPU: render and commit one output plan
class FrameScheduler {
public:
  FrameScheduler(FramePlanner& planner, FrameProfiler& profiler);
  ~FrameScheduler();

  FramePlan take(entt::entity output);
  void commit(entt::entity output);
  // Returns a consumed plan to the per-output spare slot so its vectors can be
  // reused by the next build.
  void recycle(entt::entity output, FramePlan&& plan);
  // A transient render failure: keep enter/leave state, force full damage and
  // retry after a short backoff.
  void abort_frame(entt::entity output);
  void invalidate();
  void mark_output_dirty(entt::entity output);
  // Kept for callers that only want a repaint without rebuilding the scene
  // world. The output is already scheduled by the caller.
  void mark_output_damage(entt::entity output);
  void invalidate_output(entt::entity output);
  void remove(entt::entity output);
  // Stops retry timers before the Wayland event loop is destroyed.
  void shutdown();

private:
  struct RetryState {
    entt::entity output = entt::null;
    wl_event_source* source = nullptr;
    uint32_t failures = 0;
  };

  FramePlanner& planner;
  FrameProfiler& profiler;
  RenderSceneExtractor world_builder;
  FrameScene world;

  bool all_dirty = true;
  bool world_dirty = true;
  std::unordered_map<entt::entity, FramePlan> spare_frames;
  std::unordered_map<entt::entity, FramePlanner::OutputState> pending_outputs;
  std::unordered_map<entt::entity, std::shared_ptr<RetryState>> retries;

  void ensure_world();
  FramePlan take_spare(entt::entity output);
  void schedule_retry(entt::entity output);
  void cancel_retry(entt::entity output);
  static int handle_retry(void* data);
};

inline FrameScheduler& frame_scheduler() {
  return resource<FrameScheduler>();
}

} // namespace ura
