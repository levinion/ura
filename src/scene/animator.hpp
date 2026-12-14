#pragma once

#include <entt/entt.hpp>
#include <functional>
#include <optional>
#include <vector>
#include "core/entity.hpp"
#include "core/wlr.hpp"
#include "scene/animation.hpp"
#include "scene/components.hpp"

namespace ura {

class Scene;

class Animator {
public:
  explicit Animator(Scene& scene);

  // Animate from the current visible rectangle to `to`.
  void animate(
    entt::entity entity,
    const Rect<double>& to,
    const AnimationOptions& options,
    AnimationTimePoint now = AnimationClock::now()
  );

  void animate_from(
    entt::entity entity,
    const Rect<double>& from,
    const Rect<double>& to,
    const AnimationOptions& options,
    AnimationTimePoint now = AnimationClock::now()
  );

  // Freeze a running animation at its current sampled value.
  void
  settle(entt::entity entity, AnimationTimePoint now = AnimationClock::now());

  // Stop immediately and place the visual state at `to`.
  void snap(entt::entity entity, const Rect<double>& to);

  // Drop the animation without touching the visual state.
  void cancel(entt::entity entity);

  bool running(entt::entity entity) const;
  bool active(entt::entity entity) const;
  // Current sampled rectangle of a running animation, or the current
  // SceneNode bounds when no animation is active.
  Rect<double> sample(
    entt::entity entity,
    AnimationTimePoint now = AnimationClock::now()
  ) const;
  bool has_active() const;

  // Called for detached content nodes whose animation is marked
  // destroy_on_finish. The view uses it to release the render target and then
  // destroy the scene entity.
  void set_destroy_callback(std::function<void(entt::entity)> callback);

  // Samples running animations and starts timed-out commit-first transitions.
  // Returns true when scene state was changed. destroy_on_finish entities are
  // only queued here; the caller flushes them after the frame plan/render is
  // finished.
  bool tick(AnimationTimePoint now);

  // Executes queued destroy_on_finish work. Must run outside the lifetime of
  // the FramePlan that is currently being committed.
  void flush_pending_destroys();
  std::vector<entt::entity> take_pending_destroys();

  // Earliest deadline of any WindowTransition waiting for its configure ack,
  // or nullopt when nothing is waiting.
  std::optional<AnimationTimePoint> next_commit_deadline() const;

  // Arms a Wayland event-loop timer for the earliest WaitingForCommit
  // deadline (and disarms it when nothing waits). Without it the main loop
  // sleeps in wl_event_loop_dispatch(-1) until unrelated input arrives, which
  // is what made window open/switch/fullscreen hiccup for 300-2000 ms.
  void sync_commit_deadline(wl_event_loop* loop, AnimationTimePoint now);

  // Diagnostics/tests: number of times the deadline timer fired.
  [[nodiscard]] uint64_t commit_deadline_hits() const {
    return this->deadline_hits;
  }
  [[nodiscard]] bool commit_deadline_armed() const {
    return this->armed_deadline.has_value();
  }

private:
  Scene& scene;
  wlr::Timer commit_timer;
  std::optional<AnimationTimePoint> armed_deadline;
  uint64_t deadline_hits = 0;
  std::function<void(entt::entity)> destroy_callback;
  std::vector<entt::entity> pending_destroy;

  Rect<double> layout_target(entt::entity entity) const;
  void apply_bounds(entt::entity entity, const Rect<double>& bounds);
  void start_timed_out_transition(
    entt::entity entity,
    WindowTransition& transition,
    AnimationTimePoint now
  );
  void finish_transition(entt::entity entity);
};

} // namespace ura
