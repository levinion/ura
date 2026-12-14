#include "scene/animator.hpp"
#include <algorithm>
#include <cmath>
#include <vector>
#include "scene/scene.hpp"
#include "scene/components.hpp"

namespace ura {

Animator::Animator(Scene& scene) : scene(scene) {}

Rect<double> Animator::layout_target(entt::entity entity) const {
  auto* layout = this->scene.try_get<WindowLayout>(entity);
  auto* content = this->scene.try_get<SurfaceContent>(entity);
  if (!layout || !content)
    return {};
  return layout->resolve(*content);
}

void Animator::apply_bounds(entt::entity entity, const Rect<double>& bounds) {
  // Interpolating toward a negative-size `from` rect (or with an overshooting
  // easing) can otherwise leave SceneNode with negative dimensions.
  Rect<double> clamped = bounds;
  if (!(clamped.width >= 0))
    clamped.width = 0;
  if (!(clamped.height >= 0))
    clamped.height = 0;
  this->scene.set_node_bounds(entity, clamped);
}

void Animator::finish_transition(entt::entity entity) {
  auto* transition = this->scene.try_get<WindowTransition>(entity);
  if (transition && transition->phase == WindowTransitionPhase::Animating)
    transition->phase = WindowTransitionPhase::Idle;
}

void Animator::start_timed_out_transition(
  entt::entity entity,
  WindowTransition& transition,
  AnimationTimePoint now
) {
  auto target = this->layout_target(entity);
  if (target.empty())
    target = transition.requested_target;

  transition.resolved_target = target;
  transition.phase = WindowTransitionPhase::Animating;
  this->animate_from(entity, transition.from, target, transition.options, now);
}

void Animator::animate(
  entt::entity entity,
  const Rect<double>& to,
  const AnimationOptions& options,
  AnimationTimePoint now
) {
  this->settle(entity, now);
  this->animate_from(entity, this->scene.node_bounds(entity), to, options, now);
}

void Animator::animate_from(
  entt::entity entity,
  const Rect<double>& from,
  const Rect<double>& to,
  const AnimationOptions& options,
  AnimationTimePoint now
) {
  auto& animation = this->scene.ensure_window_animation(entity);
  auto was_animating_opacity = animation.carry_opacity
    || (animation.running && animation.options.animate_opacity);
  auto previous_to_opacity = animation.to_opacity;
  animation.carry_opacity = false;
  auto was_animating_rotation = animation.carry_rotation
    || (animation.running && animation.options.animate_rotation);
  auto previous_to_rotation = animation.to_rotation;
  animation.carry_rotation = false;

  animation.generation++;
  animation.from = from;
  animation.to = to;
  animation.start = now;
  animation.options = options;

  if (auto* opacity = this->scene.try_get<Opacity>(entity)) {
    animation.from_opacity = opacity->value;
    if (options.animate_opacity) {
      animation.to_opacity = std::clamp(options.opacity, 0.f, 1.f);
    } else if (was_animating_opacity) {
      // A layout retarget during a window-open/close effect must not cancel
      // the independent opacity part of the animation.
      animation.options.animate_opacity = true;
      animation.to_opacity = previous_to_opacity;
    } else {
      animation.to_opacity = opacity->value;
    }
  } else {
    animation.from_opacity = 1.f;
    animation.to_opacity = 1.f;
    animation.options.animate_opacity = false;
  }

  if (auto* node = this->scene.try_get<SceneNode>(entity)) {
    animation.from_rotation = node->rotation;
    if (options.animate_rotation) {
      animation.to_rotation = options.rotation;
    } else if (was_animating_rotation) {
      animation.options.animate_rotation = true;
      animation.to_rotation = previous_to_rotation;
    } else {
      animation.to_rotation = node->rotation;
    }
  } else {
    animation.from_rotation = 0.f;
    animation.to_rotation = 0.f;
    animation.options.animate_rotation = false;
  }

  auto opacity_changes = animation.options.animate_opacity
    && std::abs(animation.to_opacity - animation.from_opacity) > 1e-6f;
  auto rotation_changes = animation.options.animate_rotation
    && std::abs(animation.to_rotation - animation.from_rotation) > 1e-6f;
  if (
    options.duration <= std::chrono::milliseconds::zero()
    || (from == to && !opacity_changes && !rotation_changes)
  ) {
    animation.running = false;
    this->apply_bounds(entity, to);
    if (animation.options.animate_opacity)
      this->scene.set_opacity(entity, animation.to_opacity);
    if (animation.options.animate_rotation)
      this->scene.set_node_rotation(entity, animation.to_rotation);
    this->finish_transition(entity);
    return;
  }

  animation.running = true;
  // Pin SceneNode.bounds to the captured old rectangle immediately. This is
  // what prevents a jump when a new client size was just committed.
  this->apply_bounds(entity, from);
}

void Animator::settle(entt::entity entity, AnimationTimePoint now) {
  auto* animation = this->scene.try_get<WindowAnimation>(entity);
  if (!animation || !animation->running)
    return;

  auto duration =
    std::chrono::duration_cast<AnimationDuration>(animation->options.duration);
  double progress = 1.0;
  if (duration > AnimationDuration::zero()) {
    auto elapsed = now - animation->start;
    progress = std::clamp(
      static_cast<double>(elapsed.count())
        / static_cast<double>(duration.count()),
      0.0,
      1.0
    );
  }

  if (progress >= 1.0) {
    // Snap to the exact targets: sample curves do not necessarily end at
    // 1.0, so lerping at eased(1) could strand bounds at an arbitrary value.
    this->apply_bounds(entity, animation->to);
    if (animation->options.animate_opacity)
      this->scene.set_opacity(entity, animation->to_opacity);
    if (animation->options.animate_rotation)
      this->scene.set_node_rotation(entity, animation->to_rotation);
  } else {
    auto eased = static_cast<double>(animation->options.easing.sample(progress));
    this->apply_bounds(entity, lerp(animation->from, animation->to, eased));
    if (animation->options.animate_opacity) {
      auto opacity = animation->from_opacity
        + (animation->to_opacity - animation->from_opacity)
          * static_cast<float>(eased);
      this->scene.set_opacity(entity, opacity);
    }
    if (animation->options.animate_rotation) {
      auto rotation = animation->from_rotation
        + (animation->to_rotation - animation->from_rotation)
          * static_cast<float>(eased);
      this->scene.set_node_rotation(entity, rotation);
    }
  }

  animation->carry_opacity = animation->options.animate_opacity;
  animation->carry_rotation = animation->options.animate_rotation;
  animation->running = false;
  this->finish_transition(entity);
}

void Animator::snap(entt::entity entity, const Rect<double>& to) {
  auto* animation = this->scene.try_get<WindowAnimation>(entity);
  if (animation) {
    animation->running = false;
    animation->carry_opacity = false;
  }
  this->apply_bounds(entity, to);
  this->finish_transition(entity);
}

void Animator::cancel(entt::entity entity) {
  auto* animation = this->scene.try_get<WindowAnimation>(entity);
  if (!animation)
    return;
  animation->running = false;
  animation->carry_opacity = false;
  animation->carry_rotation = false;
  animation->generation++;
}

bool Animator::running(entt::entity entity) const {
  auto* animation = this->scene.try_get<WindowAnimation>(entity);
  return animation && animation->running;
}

bool Animator::active(entt::entity entity) const {
  if (this->running(entity))
    return true;
  auto* transition = this->scene.try_get<WindowTransition>(entity);
  return transition
    && transition->phase == WindowTransitionPhase::WaitingForCommit;
}

Rect<double>
Animator::sample(entt::entity entity, AnimationTimePoint now) const {
  auto* animation = this->scene.try_get<WindowAnimation>(entity);
  if (!animation || !animation->running)
    return this->scene.node_bounds(entity);

  auto duration =
    std::chrono::duration_cast<AnimationDuration>(animation->options.duration);
  double progress = 1.0;
  if (duration > AnimationDuration::zero()) {
    auto elapsed = now - animation->start;
    progress = std::clamp(
      static_cast<double>(elapsed.count())
        / static_cast<double>(duration.count()),
      0.0,
      1.0
    );
  }
  if (progress >= 1.0)
    return animation->to;
  auto eased = static_cast<double>(animation->options.easing.sample(progress));
  return lerp(animation->from, animation->to, eased);
}

std::optional<AnimationTimePoint> Animator::next_commit_deadline() const {
  std::optional<AnimationTimePoint> earliest;
  auto transitions = this->scene.world().view<WindowTransition>();
  for (auto [entity, transition] : transitions.each()) {
    (void)entity;
    if (transition.phase != WindowTransitionPhase::WaitingForCommit)
      continue;
    if (!earliest || transition.deadline < *earliest)
      earliest = transition.deadline;
  }
  return earliest;
}

void Animator::sync_commit_deadline(
  wl_event_loop* loop,
  AnimationTimePoint now
) {
  auto earliest = this->next_commit_deadline();
  if (!earliest) {
    if (this->armed_deadline) {
      this->commit_timer.disarm();
      this->armed_deadline.reset();
    }
    return;
  }
  if (!loop)
    return;
  if (!this->commit_timer) {
    if (!this->commit_timer.create(loop, [this] {
          this->deadline_hits++;
          // Returning from the callback makes wl_event_loop_dispatch() return,
          // so the systems (tick_animations_system -> tick()) run immediately
          // instead of waiting for unrelated input.
          this->armed_deadline.reset();
        }))
      return;
  }
  if (this->armed_deadline == earliest)
    return;
  auto delay = std::chrono::duration_cast<std::chrono::milliseconds>(
    *earliest - now
  );
  if (delay < std::chrono::milliseconds::zero())
    delay = std::chrono::milliseconds::zero();
  if (this->commit_timer.arm(delay)) {
    this->armed_deadline = earliest;
  }
}

bool Animator::has_active() const {
  auto animations = this->scene.world().view<WindowAnimation>();
  for (auto [entity, animation] : animations.each()) {
    if (animation.running)
      return true;
  }

  auto transitions = this->scene.world().view<WindowTransition>();
  for (auto [entity, transition] : transitions.each()) {
    if (transition.phase == WindowTransitionPhase::WaitingForCommit)
      return true;
  }
  return false;
}

bool Animator::tick(AnimationTimePoint now) {
  bool changed = false;
  auto& world = this->scene.world();

  std::vector<entt::entity> timed_out;
  auto transitions = this->scene.world().view<WindowTransition>();
  for (auto [entity, transition] : transitions.each()) {
    if (
      transition.phase == WindowTransitionPhase::WaitingForCommit
      && now >= transition.deadline
    ) {
      timed_out.push_back(entity);
    }
  }
  for (auto entity : timed_out) {
    auto* transition = this->scene.try_get<WindowTransition>(entity);
    if (
      !transition
      || transition->phase != WindowTransitionPhase::WaitingForCommit
      || now < transition->deadline
    )
      continue;
    this->start_timed_out_transition(entity, *transition, now);
    changed = true;
  }

  std::vector<entt::entity> finished;
  auto animations = world.view<WindowAnimation>();
  for (auto [entity, animation] : animations.each()) {
    if (animation.destroy_pending && !animation.running) {
      finished.push_back(entity);
      // Mark it as queued so a second tick before the deferred flush does not
      // enqueue the same entity again.
      animation.destroy_pending = false;
      continue;
    }
    if (!animation.running)
      continue;

    auto duration =
      std::chrono::duration_cast<AnimationDuration>(animation.options.duration);
    double progress = 1.0;
    if (duration > AnimationDuration::zero()) {
      auto elapsed = now - animation.start;
      progress = std::clamp(
        static_cast<double>(elapsed.count())
          / static_cast<double>(duration.count()),
        0.0,
        1.0
      );
    }

    if (progress >= 1.0) {
      this->apply_bounds(entity, animation.to);
      if (animation.options.animate_opacity)
        this->scene.set_opacity(entity, animation.to_opacity);
      if (animation.options.animate_rotation)
        this->scene.set_node_rotation(entity, animation.to_rotation);
    } else {
      auto eased = static_cast<double>(
        animation.options.easing.sample(progress)
      );
      this->apply_bounds(entity, lerp(animation.from, animation.to, eased));
      if (animation.options.animate_opacity) {
        auto opacity = animation.from_opacity
          + (animation.to_opacity - animation.from_opacity)
            * static_cast<float>(eased);
        this->scene.set_opacity(entity, opacity);
      }
      if (animation.options.animate_rotation) {
        auto rotation = animation.from_rotation
          + (animation.to_rotation - animation.from_rotation)
            * static_cast<float>(eased);
        this->scene.set_node_rotation(entity, rotation);
      }
    }
    changed = true;

    if (progress >= 1.0) {
      animation.running = false;
      animation.carry_opacity = false;
      animation.carry_rotation = false;
      this->finish_transition(entity);
      if (animation.destroy_on_finish) {
        animation.destroy_on_finish = false;
        animation.destroy_pending = true;
        this->scene.world().send_event(
          CloseAnimationFinishedEvent { .entity = entity }
        );
      }
    }
  }

  this->pending_destroy
    .insert(this->pending_destroy.end(), finished.begin(), finished.end());

  return changed;
}

void Animator::flush_pending_destroys() {
  if (this->pending_destroy.empty())
    return;

  auto pending = std::move(this->pending_destroy);
  this->pending_destroy.clear();
  for (auto entity : pending) {
    if (!this->scene.world().valid(entity))
      continue;
    if (this->destroy_callback) {
      this->destroy_callback(entity);
      continue;
    }
    this->scene.world().despawn(entity);
    this->scene.invalidate();
  }
}

std::vector<entt::entity> Animator::take_pending_destroys() {
  auto pending = std::move(this->pending_destroy);
  this->pending_destroy.clear();
  return pending;
}

void Animator::set_destroy_callback(
  std::function<void(entt::entity)> callback
) {
  this->destroy_callback = std::move(callback);
}

} // namespace ura
