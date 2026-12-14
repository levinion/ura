#include "core/app.hpp"
#include "core/entity.hpp"
#include "scene/animator.hpp"
#include "scene/components.hpp"
#include "scene/scene.hpp"
#include "render/plugin.hpp"
#include "view/frozen_surface_store.hpp"
#include "view/layer_shell.hpp"
#include "view/output.hpp"
#include "view/popup.hpp"
#include "view/toplevel.hpp"
#include "view/session_lock.hpp"
#include "view/surface_extensions.hpp"

namespace ura {

std::string_view ScenePlugin::name() const {
  return "ura_scene";
}

std::vector<hierro::PluginId> ScenePlugin::requires_plugins() const {
  return { hierro::plugin_id<CorePlugin>() };
}

hierro::Status ScenePlugin::build(hierro::App& app) {
  auto& world = app.world();

  // Required components are the single source of truth for scene archetypes.
  // Spawning an entity with WindowLayout now creates the complete renderable
  // node automatically.
  world.register_required<SceneNode, Visibility>();
  world.register_required<SceneNode, ZOrder>();
  world.register_required<SceneNode, Opacity>();
  world.register_required<WindowLayout, SceneNode>();
  world.register_required<WindowLayout, SurfaceContent>();
  world.register_required<WindowLayout, WindowTags>();
  world.register_required<Output, OutputTags>();
  world.register_required<Output, OutputRenderState>();
  world.register_required<LayerShell, WindowLayout>();
  world.register_required<SessionLockSurface, SceneNode>();
  world.register_required<Toplevel, WindowLayout>();

  app.add_event<SceneDirtyEvent>();
  app.add_event<VisualBoundsChangedEvent>();
  app.add_event<CloseAnimationFinishedEvent>();
  app.add_event<SurfaceCommittedEvent>();

  auto& scene = world.ensure_resource<Scene>(world);
  world.ensure_resource<Animator>(scene);
  auto& frozen_store = world.ensure_resource<FrozenSurfaceStore>();
  frozen_store.world = &world;
  world.ensure_resource<SavedOutputConfigs>();

  world.observe<SceneDirtyEvent>([](hierro::World& w, const SceneDirtyEvent&) {
    request_all_output_frames(w);
  });
  world.observe<VisualBoundsChangedEvent>(
    [](hierro::World& w, const VisualBoundsChangedEvent& event) {
      schedule_visual_change(w, event.previous, event.current);
    }
  );

  app
    .add_system(
      hierro::Stage::PreUpdate,
      [](hierro::World& w) -> hierro::Status {
        auto* events = w.try_resource<hierro::Events<SurfaceCommittedEvent>>();
        if (events) {
          events->for_each([&](const SurfaceCommittedEvent& event) {
            schedule_surface(w, event.surface);
          });
          events->clear();
        }
        return hierro::Ok();
      }
    )
    .named("process_surface_commits_system");

  app
    .add_system(
      hierro::Stage::Update,
      [](hierro::World& w) -> hierro::Status {
        auto* animations = w.try_resource<Animator>();
        if (!animations)
          return hierro::NotInitialized("scene plugin is not initialized");

        const bool active = animations->has_active();
        if (!active && !animations->commit_deadline_armed())
          return hierro::Ok();

        auto now = AnimationClock::now();
        if (active && animations->tick(now)) {
          // Bounds, opacity and rotation updates already emit
          // VisualBoundsChangedEvent for overlapping outputs; ensure outputs
          // carrying any still-running animation keep advancing even across
          // flat easing plateaus without waking unrelated monitors.
          if (auto* scene = w.try_resource<Scene>()) {
            for (auto [entity, animation] : w.view<WindowAnimation>().each()) {
              if (!animation.running)
                continue;
              auto* node = scene->try_get<SceneNode>(entity);
              auto bounds = node ? rotated_bounds(node->bounds, node->rotation)
                                 : Rect<double> {};
              schedule_visual_change(w, bounds, bounds);
            }
          }
        }
        // Wake the main loop at the earliest WindowTransition deadline:
        // otherwise a transition waiting for a client configure sleeps in
        // wl_event_loop_dispatch(-1) until unrelated input arrives.
        auto* wayland = w.try_resource<WaylandState>();
        auto* loop =
          wayland && wayland->display ? wl_display_get_event_loop(wayland->display)
                                      : nullptr;
        animations->sync_commit_deadline(loop, now);
        return hierro::Ok();
      }
    )
    .named("tick_animations_system");

  app
    .add_system(
      hierro::Stage::PostUpdate,
      [](hierro::World& w) -> hierro::Status {
        drain_output_frame_requests(w);
        return hierro::Ok();
      }
    )
    .named("wake_dirty_outputs_system");

  app
    .add_system(
      hierro::Stage::Shutdown,
      [](hierro::World& world) -> hierro::Status {
        std::vector<entt::entity> role_entities;
        for (auto entity : world.view<Toplevel>())
          role_entities.push_back(entity);
        for (auto entity : world.view<LayerShell>())
          role_entities.push_back(entity);
        for (auto entity : world.view<Popup>()) role_entities.push_back(entity);
        for (auto entity : world.view<SessionLockSurface>())
          role_entities.push_back(entity);
        for (auto entity : role_entities) {
          if (world.valid(entity))
            world.despawn(entity);
        }
        if (auto* frozen = world.try_resource<FrozenSurfaceStore>())
          frozen->clear();
        world.resource<SavedOutputConfigs>().contexts.clear();
        return hierro::Ok();
      }
    )
    .named("scene_shutdown")
    .after_system("frame_destroy_outputs");

  return hierro::Ok();
}

} // namespace ura
