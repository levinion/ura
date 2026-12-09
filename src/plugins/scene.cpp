#include "plugins/plugins.hpp"

#include "core/entity.hpp"
#include "core/wl_listeners.hpp"
#include "scene/animation_system.hpp"
#include "scene/events.hpp"
#include "scene/scene.hpp"
#include "frame/scheduling.hpp"
#include "view/frozen_surface_store.hpp"
#include "view/layer_shell.hpp"
#include "view/output.hpp"
#include "view/popup.hpp"
#include "view/toplevel.hpp"
#include "view/session_lock.hpp"
#include "view/surface_tracker.hpp"

namespace ura {

std::string_view ScenePlugin::name() const {
  return "ura_scene";
}

std::vector<hierro::PluginId> ScenePlugin::requires_plugins() const {
  return { hierro::plugin_id<CorePlugin>() };
}

hierro::Status ScenePlugin::build(hierro::App& app) {
  auto& world = app.world();
  if (!world.try_resource<EntityRegistry>())
    return hierro::FailedPrecondition("core plugin must be built first");

  // Required components are the single source of truth for scene archetypes.
  // Spawning an entity with WindowLayout now creates the complete renderable
  // node automatically.
  world.register_required<SceneNode, Visibility>();
  world.register_required<SceneNode, ZOrder>();
  world.register_required<SceneNode, Opacity>();
  world.register_required<SceneNode, DirtyState>();
  world.register_required<WindowLayout, SceneNode>();
  world.register_required<WindowLayout, SurfaceContent>();
  world.register_required<WindowLayout, WindowTags>();
  world.register_required<Output, OutputTags>();
  world.register_required<Output, OutputRenderState>();
  world.register_required<LayerShell, WindowLayout>();
  world.register_required<SessionLockSurface, SceneNode>();
  world.register_required<Toplevel, WindowLayout>();
  world.register_required<Toplevel, ToplevelMeta>();
  world.register_required<Toplevel, ToplevelBorder>();
  world.register_required<Toplevel, ToplevelFullscreen>();
  world.register_required<Toplevel, LuaUserdata>();

  app.add_event<SceneDirtyEvent>();
  app.add_event<VisualBoundsChangedEvent>();
  app.add_event<OutputFrameRequestedEvent>();
  app.add_event<CloseAnimationFinishedEvent>();
  app.add_event<SurfaceCommittedEvent>();

  auto& scene = world.ensure_resource<Scene>(world);
  world.ensure_resource<AnimationSystem>(scene);
  world.ensure_resource<FrozenSurfaceStore>();
  world.ensure_resource<SurfaceTracker>(world);
  world.ensure_resource<OutputContextStore>();

  world.observe<SceneDirtyEvent>([](hierro::World& w, const SceneDirtyEvent&) {
    request_all_output_frames(w, true);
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
        auto* animations = w.try_resource<AnimationSystem>();
        if (!animations)
          return hierro::NotInitialized("scene plugin is not initialized");

        auto now = AnimationClock::now();
        if (animations->has_active() && animations->tick(now))
          request_all_output_frames(w, false);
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
        std::vector<entt::entity> toplevels;
        for (auto entity : world.registry().view<Toplevel>())
          toplevels.push_back(entity);
        for (auto entity : toplevels) {
          wl_listeners().remove(entity_to_userdata(entity));
          if (world.registry().valid(entity))
            world.registry().destroy(entity);
        }
        if (auto* frozen = world.try_resource<FrozenSurfaceStore>())
          frozen->clear();
        if (auto* tracker = world.try_resource<SurfaceTracker>())
          tracker->clear();
        output_context_store().contexts.clear();
        return hierro::Ok();
      }
    )
    .named("scene_shutdown")
    .after_system("frame_destroy_outputs");

  return hierro::Ok();
}

} // namespace ura
