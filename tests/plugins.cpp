#include <cstdio>
#include <cstdlib>
#include <string>
#include <sys/stat.h>

#include "plugins/plugins.hpp"

#include <hierro/core/app.hpp>

#include "core/entity.hpp"
#include "core/ipc_state.hpp"
#include "core/lua_state.hpp"
#include "core/runtime_state.hpp"
#include "core/teardown.hpp"
#include "core/world_context.hpp"
#include "scene/animation_system.hpp"
#include "scene/events.hpp"
#include "scene/frame_clock.hpp"
#include "scene/frame_planner.hpp"
#include "scene/frame_profile.hpp"
#include "scene/frame_scheduler.hpp"
#include "scene/scene.hpp"
#include "view/frozen_surface_store.hpp"
#include "view/layer_shell.hpp"
#include "view/output.hpp"
#include "view/popup.hpp"
#include "view/session_lock.hpp"
#include "view/surface_tracker.hpp"
#include "render/effect_registry.hpp"
#include "render/render_state.hpp"
#include "seat/cursor.hpp"
#include "seat/keyboard.hpp"
#include "seat/pointer.hpp"
#include "seat/seat_state.hpp"
#include "seat/tablet.hpp"
#include "seat/text_input.hpp"
#include "view/toplevel.hpp"
#include "view/shell_state.hpp"
#include "core/wayland_state.hpp"

namespace {

class StopPlugin final: public hierro::Plugin {
public:
  std::string_view name() const override {
    return "ura_test_stop";
  }

  std::vector<hierro::PluginId> requires_plugins() const override {
    return { hierro::plugin_id<ura::LuaPlugin>() };
  }

  hierro::Status build(hierro::App& app) override {
    app
      .add_system(
        hierro::Stage::Startup,
        [](hierro::World& world) -> hierro::Status {
          auto* runtime = world.try_resource<ura::RuntimeState>();
          if (runtime)
            runtime->quit = true;
          return hierro::Ok();
        }
      )
      .after<ura::UraStartupSet::ReadyLua>();
    return hierro::Ok();
  }
};

bool has_default_resources(hierro::World& world) {
  return world.has_resource<ura::RuntimeState>()
    && world.has_resource<ura::UraEntityRegistry>()
    && world.has_resource<ura::EffectRegistry>()
    && world.has_resource<ura::WaylandState>()
    && world.has_resource<ura::RenderState>()
    && world.has_resource<ura::UraScene>()
    && world.has_resource<ura::UraAnimationSystem>()
    && world.has_resource<ura::UraFramePlanner>()
    && world.has_resource<ura::UraFrameProfiler>()
    && world.has_resource<ura::UraFrameScheduler>()
    && world.has_resource<ura::UraFrameClock>()
    && world.has_resource<ura::FrameEpoch>()
    && world.has_resource<ura::FrozenSurfaceStore>()
    && world.has_resource<ura::OutputContextStore>()
    && world.has_resource<ura::SurfaceTracker>()
    && world.has_resource<ura::ShellState>()
    && world.has_resource<ura::SeatState>()
    && world.has_resource<ura::CursorState>()
    && world.has_resource<ura::TextInputState>()
    && world.has_resource<ura::IpcState>()
    && world.has_resource<ura::LuaState>();
}

bool test_required_components(hierro::World& world) {
  auto window = world.spawn(
    ura::WindowLayout {
      .target = ura::Rect<double> { .width = 320, .height = 200 },
    }
  );
  auto toplevel = world.spawn(ura::Toplevel {});
  auto keyboard_entity = world.spawn(ura::Keyboard {});
  auto pointer_entity = world.spawn(ura::Pointer {});
  auto tablet_entity = world.spawn(ura::Tablet {});
  ura::Output output_component;
  output_component.name = "test-output";
  auto output = world.spawn(output_component);
  auto layer = world.spawn(ura::LayerShell {});
  auto lock = world.spawn(ura::SessionLockSurface {});

  auto& registry = world.registry();
  bool complete = registry.all_of<
                    ura::WindowLayout,
                    ura::SceneNode,
                    ura::SurfaceContent,
                    ura::Visibility,
                    ura::ZOrder,
                    ura::Opacity,
                    ura::DirtyState,
                    ura::WindowTags>(window)
    && registry.all_of<
      ura::Toplevel,
      ura::WindowLayout,
      ura::SceneNode,
      ura::SurfaceContent,
      ura::Visibility,
      ura::ZOrder,
      ura::Opacity,
      ura::DirtyState,
      ura::WindowTags,
      ura::ToplevelMeta,
      ura::ToplevelBorder,
      ura::ToplevelFullscreen,
      ura::LuaUserdata>(toplevel)
    && registry.all_of<ura::Output, ura::OutputTags, ura::OutputRenderState>(
      output
    )
    && registry.all_of<
      ura::LayerShell,
      ura::WindowLayout,
      ura::SceneNode,
      ura::Visibility,
      ura::ZOrder>(layer)
    && registry.all_of<
      ura::SessionLockSurface,
      ura::SceneNode,
      ura::Visibility,
      ura::ZOrder>(lock)
    && registry.all_of<ura::Keyboard>(keyboard_entity)
    && registry.all_of<ura::Pointer>(pointer_entity)
    && registry.all_of<ura::Tablet>(tablet_entity);

  registry.destroy(window);
  registry.destroy(toplevel);
  registry.destroy(keyboard_entity);
  registry.destroy(pointer_entity);
  registry.destroy(tablet_entity);
  registry.destroy(output);
  registry.destroy(layer);
  registry.destroy(lock);
  return complete;
}

bool test_scene_observers(hierro::World& world) {
  int dirty_events = 0;
  int visual_events = 0;
  world.observe<ura::SceneDirtyEvent>(
    [&](hierro::World&, const ura::SceneDirtyEvent&) { ++dirty_events; }
  );
  world.observe<ura::VisualBoundsChangedEvent>(
    [&](hierro::World&, const ura::VisualBoundsChangedEvent&) {
      ++visual_events;
    }
  );

  auto entity = world.spawn();
  auto& scene = world.resource<ura::UraScene>();
  scene.attach_toplevel(
    entity,
    ura::Rect<double> { .width = 100, .height = 100 },
    ura::WindowTags {},
    ura::ZOrder { ura::UraSceneLayer::Normal, 0 }
  );
  if (dirty_events == 0)
    return false;

  auto dirty_before_visibility = dirty_events;
  scene.set_visible(entity, true);
  if (dirty_events <= dirty_before_visibility)
    return false;

  auto previous = scene.node_bounds(entity);
  scene.set_node_bounds(
    entity,
    ura::Rect<double> { .x = 10, .y = 20, .width = 100, .height = 100 }
  );
  auto bound_changed = visual_events == 1
    && scene.node_bounds(entity)
      == ura::Rect<double> { .x = 10, .y = 20, .width = 100, .height = 100 };
  (void)previous;
  scene.destroy(entity);
  return bound_changed;
}

int run_app(bool stop_immediately) {
  hierro::App app;
  app.add_plugins(ura::UraDefaultPlugins {});
  if (stop_immediately)
    app.add_plugin<StopPlugin>();

  auto finish_status = app.finish();
  if (!finish_status) {
    fprintf(
      stderr,
      "plugin graph failed: %s: %s\n",
      hierro::to_string(finish_status.error().code),
      finish_status.error().message.c_str()
    );
    return 77;
  }

  if (stop_immediately) {
    auto status = app.run();
    if (!status) {
      fprintf(
        stderr,
        "plugin run failed: %s: %s\n",
        hierro::to_string(status.error().code),
        status.error().message.c_str()
      );
      return 1;
    }
  }

  if (!ura::WorldContext::bound()) {
    fprintf(stderr, "WorldContext is not bound while App is alive\n");
    return 1;
  }

  auto& entities = app.world().resource<ura::UraEntityRegistry>();
  if (&entities.raw() != &app.world().registry()) {
    fprintf(stderr, "entity registry is not the World registry\n");
    return 1;
  }

  if (!has_default_resources(app.world())) {
    fprintf(stderr, "default plugin resources are incomplete\n");
    return 1;
  }

  if (!test_required_components(app.world())) {
    fprintf(stderr, "required scene components are incomplete\n");
    return 1;
  }

  if (!test_scene_observers(app.world())) {
    fprintf(stderr, "scene events do not reach observers\n");
    return 1;
  }

  bool ok = app.has_plugin<ura::CorePlugin>()
    && app.has_plugin<ura::WaylandPlugin>()
    && app.has_plugin<ura::HierroRenderPlugin>()
    && app.has_plugin<ura::ScenePlugin>() && app.has_plugin<ura::ShellPlugin>()
    && app.has_plugin<ura::SeatPlugin>() && app.has_plugin<ura::IpcPlugin>()
    && app.has_plugin<ura::LuaPlugin>();
  if (!ok) {
    fprintf(stderr, "default plugin set is incomplete\n");
    return 1;
  }
  return 0;
}

} // namespace

int main() {
  char home_template[] = "/tmp/ura-plugin-home-XXXXXX";
  if (!mkdtemp(home_template)) {
    fprintf(stderr, "failed to create temporary HOME\n");
    return 1;
  }
  setenv("HOME", home_template, 1);
  std::string config_home = std::string(home_template) + "/.config";
  std::string config_dir = config_home + "/ura";
  (void)mkdir(config_home.c_str(), 0700);
  (void)mkdir(config_dir.c_str(), 0700);
  auto config_file = config_dir + "/init.lua";
  if (FILE* file = fopen(config_file.c_str(), "w")) {
    fputs("return\n", file);
    fclose(file);
  }
  setenv("XDG_CONFIG_HOME", config_home.c_str(), 1);
  setenv("WLR_BACKENDS", "headless", 1);
  setenv("WLR_HEADLESS_OUTPUTS", "1", 1);
  setenv("WLR_LIBINPUT_NO_DEVICES", "1", 1);

  {
    auto first = run_app(true);
    if (first != 0)
      return first;
  }

  if (ura::WorldContext::bound()) {
    fprintf(stderr, "WorldContext leaked after App destruction\n");
    return 1;
  }

  auto second = run_app(false);
  if (second != 0)
    return second;

  if (ura::WorldContext::bound()) {
    fprintf(stderr, "WorldContext leaked after second App destruction\n");
    return 1;
  }
  return 0;
}
