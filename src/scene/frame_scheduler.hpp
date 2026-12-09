#pragma once

#include <memory>
#include <unordered_map>

#include "core/world_context.hpp"
#include "scene/frame_plan.hpp"
#include "scene/frame_world.hpp"
#include "scene/frame_planner.hpp"

namespace ura {

class UraOutput;
class UraFrameProfiler;

// Single-threaded frame stages:
//   main: build the world snapshot when the scene is dirty
//   main: lazily build one FramePlan per output on demand
//   main: enter/leave, primary-output and frame-done bookkeeping
//   main/GPU: render and commit one output plan
class UraFrameScheduler {
public:
  UraFrameScheduler(UraFramePlanner& planner, UraFrameProfiler& profiler);
  ~UraFrameScheduler();

  FramePlan take(UraOutput* output);
  void commit(UraOutput* output);
  // Returns a consumed plan to the per-output spare slot so its vectors can be
  // reused by the next build.
  void recycle(UraOutput* output, FramePlan&& plan);
  // A transient render failure: keep enter/leave state, force full damage and
  // retry after a short backoff.
  void abort_frame(UraOutput* output);
  void invalidate();
  void mark_output_dirty(UraOutput* output);
  // Kept for callers that only want a repaint without rebuilding the scene
  // world. The output is already scheduled by the caller.
  void mark_output_damage(UraOutput* output);
  void invalidate_output(UraOutput* output);
  void remove(UraOutput* output);
  // Stops retry timers before the Wayland event loop is destroyed.
  void shutdown();

private:
  struct RetryState {
    UraOutput* output = nullptr;
    wl_event_source* source = nullptr;
    uint32_t failures = 0;
  };

  UraFramePlanner& planner;
  UraFrameProfiler& profiler;
  UraFrameWorldBuilder world_builder;
  FrameScene world;

  bool all_dirty = true;
  bool world_dirty = true;
  std::unordered_map<UraOutput*, FramePlan> spare_plans;
  std::unordered_map<UraOutput*, UraFramePlanner::OutputState> pending_states;
  std::unordered_map<UraOutput*, std::shared_ptr<RetryState>> retries;

  void ensure_world();
  FramePlan take_spare(UraOutput* output);
  void schedule_retry(UraOutput* output);
  void cancel_retry(UraOutput* output);
  static int handle_retry(void* data);
};

inline UraFrameScheduler& frame_scheduler() {
  return resource<UraFrameScheduler>();
}

} // namespace ura
