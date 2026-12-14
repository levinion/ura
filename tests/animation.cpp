#include <array>
#include <chrono>
#include <cmath>
#include <iostream>
#include <string>

#include "core/entity.hpp"
#include "scene/animation.hpp"
#include "scene/animator.hpp"
#include "scene/components.hpp"
#include "view/toplevel.hpp"
#include "scene/components.hpp"
#include "scene/scene.hpp"
#include <hierro/core/world.hpp>

#include "core/wlr_headers.hpp"

namespace {

ura::Tag tag(std::string_view value) {
  return *ura::Tag::parse_or_default(value);
}

constexpr auto epsilon = 1e-6;

bool near(double lhs, double rhs) {
  return std::abs(lhs - rhs) < epsilon;
}

bool near(const ura::Rect<double>& lhs, const ura::Rect<double>& rhs) {
  return near(lhs.x, rhs.x) && near(lhs.y, rhs.y) && near(lhs.width, rhs.width)
    && near(lhs.height, rhs.height);
}

struct Fixture {
  hierro::World world;
  ura::Scene scene { world };
  ura::Animator animations { scene };
  entt::entity entity { entt::null };

  Fixture() {
    this->entity = ura::spawn_entity(this->world);
    (this->world).registry().emplace<ura::Toplevel>(this->entity);
    this->scene.attach_toplevel(
      this->entity,
      ura::Rect<double> { .x = 10, .y = 20, .width = 100, .height = 100 },
      ura::WindowTags { { tag("1") } },
      ura::ZOrder { ura::SceneLayer::Normal, 0 }
    );
    this->scene.set_visible(this->entity, true);
  }
};

bool test_easing_curve() {
  auto linear = ura::EasingCurve::linear();
  auto cubic = ura::EasingCurve::ease_in_out_cubic();
  auto ease_out = ura::EasingCurve::ease_out_cubic();
  auto bezier = ura::EasingCurve::cubic_bezier(0.25f, 0.1f, 0.25f, 1.f);

  if (!near(linear.sample(0.0), 0.0) || !near(linear.sample(1.0), 1.0))
    return false;
  if (!near(linear.sample(0.25), 0.25))
    return false;
  if (!near(cubic.sample(0.0), 0.0) || !near(cubic.sample(1.0), 1.0))
    return false;
  if (!near(ease_out.sample(0.0), 0.0) || !near(ease_out.sample(1.0), 1.0))
    return false;
  if (!near(bezier.sample(0.0), 0.0) || !near(bezier.sample(1.0), 1.0))
    return false;
  if (bezier.sample(0.25) <= linear.sample(0.25))
    return false;

  const std::array<float, 3> custom_samples { 0.f, 0.25f, 1.f };
  auto custom = ura::EasingCurve::from_samples(custom_samples);
  if (!near(custom.sample(0.0), 0.0) || !near(custom.sample(1.0), 1.0))
    return false;
  if (std::abs(custom.sample(0.5) - 0.25f) > 0.01f)
    return false;

  return cubic.sample(0.5) > 0.49f && cubic.sample(0.5) < 0.51f;
}

bool test_layout_content_and_node_are_separate() {
  Fixture fixture;
  auto* layout = fixture.scene.try_get<ura::WindowLayout>(fixture.entity);
  auto* content = fixture.scene.try_get<ura::SurfaceContent>(fixture.entity);
  auto* node = fixture.scene.try_get<ura::SceneNode>(fixture.entity);
  if (!layout || !content || !node || content->geometry.width != 100)
    return false;

  // Changing the layout target must not move the visible SceneNode.
  auto before = fixture.scene.node_bounds(fixture.entity);
  fixture.scene.set_layout_target(
    fixture.entity,
    ura::Rect<double> { .x = 10, .y = 20, .width = 200, .height = 50 }
  );
  auto after = fixture.scene.node_bounds(fixture.entity);
  if (!near(before, after) || after.width != 100 || after.height != 100)
    return false;

  // A committed content size does not move SceneNode by itself either. The
  // transition/animation layer decides when the new content becomes visible.
  fixture.scene.set_surface_content(
    fixture.entity,
    ura::SurfaceContent { .geometry = { .width = 200, .height = 100 } }
  );
  auto content_changed = fixture.scene.node_bounds(fixture.entity);
  if (!near(content_changed, after))
    return false;

  // SceneNode.bounds is the authority for hit testing, even when the client
  // content still has a different size.
  auto visual_old = ura::Rect<double> {};
  auto visual_new = ura::Rect<double> {};
  auto visual_updates = 0;
  fixture.world.observe<ura::VisualBoundsChangedEvent>(
    [&](hierro::World&, const ura::VisualBoundsChangedEvent& event) {
      visual_old = event.previous;
      visual_new = event.current;
      visual_updates++;
    }
  );
  fixture.scene.set_node_bounds(
    fixture.entity,
    ura::Rect<double> { .x = 40.0, .y = 50.0, .width = 200.0, .height = 150.0 }
  );
  if (
    visual_updates != 1 || !near(visual_old, after)
    || !near(visual_new, { 40.0, 50.0, 200.0, 150.0 })
  )
    return false;
  auto bounds = fixture.scene.node_bounds(fixture.entity);
  auto hit_inside = fixture.scene.topmost_at(45, 55);
  auto hit_outside = fixture.scene.topmost_at(39, 55);
  return near(bounds, { 40.0, 50.0, 200.0, 150.0 }) && hit_inside
    && *hit_inside == ura::to_id(fixture.entity) && !hit_outside;
}

bool test_flip_interpolation_and_finish() {
  Fixture fixture;
  auto start = ura::AnimationClock::now();
  auto options = ura::AnimationOptions {
    .duration = std::chrono::milliseconds(100),
    .easing = ura::EasingCurve::linear(),
  };

  // Simulate a committed client size change. The animation still starts from
  // the old visible rectangle, so there is no jump when the new texture lands.
  fixture.scene.set_surface_content(
    fixture.entity,
    ura::SurfaceContent { .geometry = { .width = 200, .height = 100 } }
  );
  fixture.animations.animate_from(
    fixture.entity,
    ura::Rect<double> { .x = 10, .y = 20, .width = 100, .height = 100 },
    ura::Rect<double> { .x = 50, .y = 70, .width = 200, .height = 100 },
    options,
    start
  );

  if (!fixture.animations.running(fixture.entity))
    return false;
  if (!near(fixture.scene.node_bounds(fixture.entity), { 10, 20, 100, 100 }))
    return false;

  fixture.animations.tick(start + std::chrono::milliseconds(50));
  auto halfway = fixture.scene.node_bounds(fixture.entity);
  if (!near(halfway, { 30, 45, 150, 100 }))
    return false;

  fixture.animations.tick(start + std::chrono::milliseconds(100));
  auto finished = fixture.scene.node_bounds(fixture.entity);
  return near(finished, { 50, 70, 200, 100 })
    && !fixture.animations.running(fixture.entity);
}

bool test_settle_snaps_to_target() {
  Fixture fixture;
  auto start = ura::AnimationClock::now();
  // A sample curve whose endpoint is nowhere near 1, plus a negative-size
  // `from` rect: neither may leak into settled SceneNode bounds.
  auto options = ura::AnimationOptions {
    .duration = std::chrono::milliseconds(100),
    .easing = ura::EasingCurve::from_samples(std::array<float, 2> { 0.f, 1e9f }),
  };
  fixture.animations.animate_from(
    fixture.entity,
    ura::Rect<double> { .x = 0, .y = 0, .width = -100, .height = -100 },
    ura::Rect<double> { .x = 50, .y = 60, .width = 200, .height = 120 },
    options,
    start
  );

  auto initial = fixture.scene.node_bounds(fixture.entity);
  if (initial.width < 0 || initial.height < 0)
    return false;

  fixture.animations.tick(start + std::chrono::milliseconds(50));
  auto halfway = fixture.scene.node_bounds(fixture.entity);
  if (halfway.width < 0 || halfway.height < 0)
    return false;

  fixture.animations.tick(start + std::chrono::milliseconds(100));
  auto finished = fixture.scene.node_bounds(fixture.entity);
  if (!near(finished, { 50, 60, 200, 120 }) || fixture.animations.running(fixture.entity))
    return false;

  // Layout targets clamp negative sizes to zero at the scene boundary.
  fixture.scene.set_layout_target(
    fixture.entity, ura::Rect<double> { .x = 0, .y = 0, .width = -5, .height = -5 }
  );
  auto& layout = fixture.world.get<ura::WindowLayout>(fixture.entity);
  return layout.target.width == 0 && layout.target.height == 0;
}

bool test_retarget_from_current_visual() {
  Fixture fixture;
  auto start = ura::AnimationClock::now();
  auto options = ura::AnimationOptions {
    .duration = std::chrono::milliseconds(100),
    .easing = ura::EasingCurve::linear(),
  };

  fixture.animations.animate_from(
    fixture.entity,
    ura::Rect<double> { .x = 0, .y = 0, .width = 100, .height = 100 },
    ura::Rect<double> { .x = 100, .y = 0, .width = 100, .height = 100 },
    options,
    start
  );
  fixture.animations.tick(start + std::chrono::milliseconds(50));
  auto current = fixture.scene.node_bounds(fixture.entity);
  if (!near(current.x, 50.0))
    return false;

  auto retarget = start + std::chrono::milliseconds(50);
  fixture.animations.animate(
    fixture.entity,
    ura::Rect<double> { .x = 200, .y = 0, .width = 100, .height = 100 },
    options,
    retarget
  );
  fixture.animations.tick(retarget + std::chrono::milliseconds(50));
  auto halfway = fixture.scene.node_bounds(fixture.entity);
  // 50 + (200 - 50) / 2, not a jump to the old target (100).
  return near(halfway, { 125, 0, 100, 100 });
}

bool test_resize_timeout_uses_committed_size() {
  Fixture fixture;
  auto now = ura::AnimationClock::now();
  fixture.scene.set_layout_target(
    fixture.entity,
    ura::Rect<double> { .x = 200, .y = 100, .width = 400, .height = 300 }
  );

  auto& transition = fixture.scene.ensure_window_transition(fixture.entity);
  transition.phase = ura::WindowTransitionPhase::WaitingForCommit;
  transition.from = { 10, 20, 100, 100 };
  transition.requested_target = { 200, 100, 400, 300 };
  transition.generation = 1;
  transition.deadline = now - std::chrono::milliseconds(1);
  transition.options = ura::AnimationOptions {
    .duration = std::chrono::milliseconds(100),
    .easing = ura::EasingCurve::linear(),
  };

  fixture.animations.tick(now);
  if (transition.phase != ura::WindowTransitionPhase::Animating)
    return false;
  // The client never committed the requested size, so the fallback animates
  // to the target anchor using the last valid content size (100x100).
  if (!near(transition.resolved_target, { 200, 100, 100, 100 }))
    return false;

  fixture.animations.tick(now + std::chrono::milliseconds(100));
  auto finished = fixture.scene.node_bounds(fixture.entity);
  return transition.phase == ura::WindowTransitionPhase::Idle
    && near(finished, { 200, 100, 100, 100 })
    && !fixture.animations.running(fixture.entity);
}

bool test_opacity_only_animation() {
  Fixture fixture;
  auto start = ura::AnimationClock::now();
  auto bounds = fixture.scene.node_bounds(fixture.entity);
  fixture.scene.set_opacity(fixture.entity, 0.f);

  auto options = ura::AnimationOptions {
    .duration = std::chrono::milliseconds(100),
    .easing = ura::EasingCurve::linear(),
    .animate_opacity = true,
    .opacity = 1.f,
  };
  fixture.animations
    .animate_from(fixture.entity, bounds, bounds, options, start);
  if (!fixture.animations.running(fixture.entity))
    return false;

  fixture.animations.tick(start + std::chrono::milliseconds(50));
  auto halfway = fixture.scene.get<ura::Opacity>(fixture.entity).value;
  fixture.animations.tick(start + std::chrono::milliseconds(100));
  auto finished = fixture.scene.get<ura::Opacity>(fixture.entity).value;
  return near(halfway, 0.5) && near(finished, 1.0)
    && !fixture.animations.running(fixture.entity);
}

bool test_opacity_survives_retarget() {
  Fixture fixture;
  auto start = ura::AnimationClock::now();
  auto bounds = fixture.scene.node_bounds(fixture.entity);
  fixture.scene.set_opacity(fixture.entity, 0.f);

  auto open_options = ura::AnimationOptions {
    .duration = std::chrono::milliseconds(100),
    .easing = ura::EasingCurve::linear(),
    .animate_opacity = true,
    .opacity = 1.f,
  };
  fixture.animations
    .animate_from(fixture.entity, bounds, bounds, open_options, start);
  fixture.animations.tick(start + std::chrono::milliseconds(50));

  // A layout move interrupts the open animation. The bounds retarget must not
  // cancel the independent opacity target.
  auto move_options = ura::AnimationOptions {
    .duration = std::chrono::milliseconds(100),
    .easing = ura::EasingCurve::linear(),
  };
  auto retarget = start + std::chrono::milliseconds(50);
  fixture.animations.animate(
    fixture.entity,
    ura::Rect<double> { .x = 30, .y = 0, .width = 100, .height = 100 },
    move_options,
    retarget
  );
  fixture.animations.tick(retarget + std::chrono::milliseconds(50));
  auto halfway = fixture.scene.get<ura::Opacity>(fixture.entity).value;
  fixture.animations.tick(retarget + std::chrono::milliseconds(100));
  auto finished = fixture.scene.get<ura::Opacity>(fixture.entity).value;
  return near(halfway, 0.75) && near(finished, 1.0);
}

bool test_rotation_animation() {
  Fixture fixture;
  auto start = ura::AnimationClock::now();
  auto bounds = fixture.scene.node_bounds(fixture.entity);
  auto options = ura::AnimationOptions {
    .duration = std::chrono::milliseconds(100),
    .easing = ura::EasingCurve::linear(),
    .animate_rotation = true,
    .rotation = 1.57079632679f,
  };
  fixture.animations
    .animate_from(fixture.entity, bounds, bounds, options, start);
  if (!fixture.animations.running(fixture.entity))
    return false;

  fixture.animations.tick(start + std::chrono::milliseconds(50));
  auto halfway = fixture.scene.get<ura::SceneNode>(fixture.entity).rotation;
  fixture.animations.tick(start + std::chrono::milliseconds(100));
  auto finished = fixture.scene.get<ura::SceneNode>(fixture.entity).rotation;
  return near(halfway, 0.78539816339) && near(finished, 1.57079632679);
}

bool test_transition_inherits_move_animation() {
  ura::WindowTransition transition;
  transition.options.duration = std::chrono::milliseconds(0);

  auto move = ura::AnimationOptions {
    .duration = std::chrono::milliseconds(200),
    .easing = ura::EasingCurve::ease_out_cubic(),
  };
  transition.inherit(move);
  if (transition.options.duration != std::chrono::milliseconds(200))
    return false;

  auto shorter = ura::AnimationOptions {
    .duration = std::chrono::milliseconds(50),
    .easing = ura::EasingCurve::linear(),
  };
  transition.inherit(shorter);
  return transition.options.duration == std::chrono::milliseconds(200)
    && transition.options.easing.sample(0.5) == move.easing.sample(0.5);
}

bool test_destroy_on_animation_finish() {
  Fixture fixture;
  auto start = ura::AnimationClock::now();

  auto options = ura::AnimationOptions {
    .duration = std::chrono::milliseconds(20),
    .easing = ura::EasingCurve::linear(),
  };
  fixture.animations.animate_from(
    fixture.entity,
    ura::Rect<double> { .x = 0, .y = 0, .width = 100, .height = 100 },
    ura::Rect<double> { .x = 20, .y = 0, .width = 100, .height = 100 },
    options,
    start
  );
  auto* animation = fixture.scene.try_get<ura::WindowAnimation>(fixture.entity);
  if (!animation)
    return false;
  animation->destroy_on_finish = true;

  fixture.animations.tick(start + std::chrono::milliseconds(20));
  // Entity must stay alive during the finishing frame so FramePlan can present
  // its final state; CloseAnimationFinishedEvent carries it for next-tick
  // cleanup even when no other animation runs.
  if (!fixture.world.registry().valid(fixture.entity))
    return false;
  if (fixture.animations.has_active())
    return false;

  auto* events =
    fixture.world.try_resource<hierro::Events<ura::CloseAnimationFinishedEvent>>();
  if (!events)
    return false;
  events->update();
  int count = 0;
  for (const auto& event : events->previous()) {
    if (event.entity == fixture.entity) {
      ++count;
      fixture.scene.destroy(event.entity);
    }
  }
  return count == 1 && !fixture.world.registry().valid(fixture.entity);
}

} // namespace

// The compositor main loop sleeps in wl_event_loop_dispatch(-1). A
// WindowTransition that is WaitingForCommit has a deadline; the Animator must
// arm an event-loop timer for it so the loop wakes up and settles the
// transition without waiting for unrelated input.
bool test_commit_deadline_timer_wakes_loop() {
  Fixture fixture;
  wl_display* display = wl_display_create();
  if (!display)
    return false;
  auto* loop = wl_display_get_event_loop(display);

  auto now = ura::AnimationClock::now();
  fixture.scene.set_layout_target(
    fixture.entity,
    ura::Rect<double> { .x = 200, .y = 100, .width = 400, .height = 300 }
  );

  auto& transition = fixture.scene.ensure_window_transition(fixture.entity);
  transition.phase = ura::WindowTransitionPhase::WaitingForCommit;
  transition.from = { 10, 20, 100, 100 };
  transition.requested_target = { 200, 100, 400, 300 };
  transition.generation = 1;
  transition.deadline = now + std::chrono::milliseconds(40);
  transition.options = ura::AnimationOptions {
    .duration = std::chrono::milliseconds(100),
    .easing = ura::EasingCurve::linear(),
  };

  fixture.animations.sync_commit_deadline(loop, now);
  if (!fixture.animations.commit_deadline_armed())
    return false;

  // Nothing else is pending on the loop: the only thing that can wake
  // dispatch is the deadline timer.
  auto start = std::chrono::steady_clock::now();
  wl_event_loop_dispatch(loop, 1000);
  auto woke_after = std::chrono::duration_cast<std::chrono::milliseconds>(
    std::chrono::steady_clock::now() - start
  );
  if (fixture.animations.commit_deadline_hits() != 1)
    return false;
  if (woke_after > std::chrono::milliseconds(500))
    return false;

  // The tick that follows the wake-up settles the transition.
  if (fixture.animations.next_commit_deadline() != transition.deadline)
    return false;
  fixture.animations.tick(ura::AnimationClock::now());
  if (transition.phase != ura::WindowTransitionPhase::Animating)
    return false;

  // Nothing waits any more, so the timer is disarmed.
  fixture.animations.sync_commit_deadline(loop, ura::AnimationClock::now());
  if (fixture.animations.commit_deadline_armed())
    return false;

  wl_display_destroy(display);
  return true;
}

int main(int argc, char** argv) {
  auto test = argc > 1 ? std::string(argv[1]) : std::string {};
  if (test == "easing")
    return test_easing_curve() ? 0 : 1;
  if (test == "data-boundary")
    return test_layout_content_and_node_are_separate() ? 0 : 1;
  if (test == "flip")
    return test_flip_interpolation_and_finish() ? 0 : 1;
  if (test == "retarget")
    return test_retarget_from_current_visual() ? 0 : 1;
  if (test == "settle-snap")
    return test_settle_snaps_to_target() ? 0 : 1;
  if (test == "timeout")
    return test_resize_timeout_uses_committed_size() ? 0 : 1;
  if (test == "opacity")
    return test_opacity_only_animation() ? 0 : 1;
  if (test == "opacity-retarget")
    return test_opacity_survives_retarget() ? 0 : 1;
  if (test == "rotation")
    return test_rotation_animation() ? 0 : 1;
  if (test == "transition-move-merge")
    return test_transition_inherits_move_animation() ? 0 : 1;
  if (test == "destroy-on-finish")
    return test_destroy_on_animation_finish() ? 0 : 1;
  if (test == "commit-deadline-timer")
    return test_commit_deadline_timer_wakes_loop() ? 0 : 1;

  std::cerr << "unknown test: " << test << '\n';
  return 2;
}
