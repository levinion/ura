#include "frame/plugin.hpp"

#include "frame/extract.hpp"
#include "frame/plan.hpp"
#include "frame/planner.hpp"
#include "frame/profiler.hpp"
#include "frame/scheduling.hpp"
#include "plugins/plugins.hpp"
#include "scene/events.hpp"
#include "scene/animation_system.hpp"
#include "view/frozen_surface_store.hpp"
#include "view/output.hpp"

namespace ura {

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
  world.ensure_resource<FrameProfiler>();

  app
    .add_system(
      hierro::Stage::PostUpdate,
      [](hierro::World& w) -> hierro::Status {
        auto view = w.registry().view<Output, OutputCompositorState>();
        bool needs_extract = false;
        for (auto entity : view) {
          auto& state = view.get<OutputCompositorState>(entity);
          if ((state.needs_render || state.damage_dirty) && state.scene_dirty) {
            needs_extract = true;
            state.scene_dirty = false;
          }
        }
        if (needs_extract) {
          auto& scene = w.ensure_resource<RenderScene>();
          extract_render_scene(w, scene);
        }
        return hierro::Ok();
      }
    )
    .named("extract_render_scene_system");

  app
    .add_system(
      hierro::Stage::PostUpdate,
      [](hierro::World& w) -> hierro::Status {
        auto& scene = w.ensure_resource<RenderScene>();
        auto view = w.registry().view<Output, OutputCompositorState>();
        for (auto entity : view) {
          auto& state = view.get<OutputCompositorState>(entity);
          if (!state.needs_render && !state.damage_dirty)
            continue;
          state.needs_render = false;
          output::commit(w, entity, scene);
        }
        return hierro::Ok();
      }
    )
    .named("render_outputs_system")
    .after_system("extract_render_scene_system");

  app
    .add_system(
      hierro::Stage::PostUpdate,
      [](hierro::World& w) -> hierro::Status {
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
          if (auto* animations = w.try_resource<AnimationSystem>()) {
            auto pending = animations->take_pending_destroys();
            auto* store = w.try_resource<FrozenSurfaceStore>();
            for (auto entity : pending) {
              if (store)
                store->destroy_scene_entity(w, entity);
              else if (w.registry().valid(entity))
                w.registry().destroy(entity);
            }
          }
        }
        return hierro::Ok();
      }
    )
    .named("cleanup_closed_nodes_system")
    .after_system("render_outputs_system");

  return hierro::Ok();
}

} // namespace ura
