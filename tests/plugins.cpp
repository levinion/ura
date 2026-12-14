#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <sys/stat.h>
#include <unistd.h>

#include "core/app.hpp"
#include "core/wlr_headers.hpp"
#include "render/plugin.hpp"
#include "render/plan.hpp"

#include <hierro/core/app.hpp>

#include "core/entity.hpp"
#include "core/ipc.hpp"
#include "script/plugin.hpp"
#include "scene/animator.hpp"
#include "scene/components.hpp"
#include "scene/scene.hpp"
#include "view/frozen_surface_store.hpp"
#include "view/layer_shell.hpp"
#include "view/output.hpp"
#include "view/popup.hpp"
#include "view/session_lock.hpp"
#include "view/surface_extensions.hpp"
#include "render/renderer.hpp"
#include "seat/cursor.hpp"
#include "seat/keyboard.hpp"
#include "seat/pointer.hpp"
#include "seat/seat.hpp"
#include "seat/tablet.hpp"
#include "seat/text_input.hpp"
#include "view/toplevel.hpp"

namespace {

class StopPlugin final: public hierro::Plugin {
public:
  std::string_view name() const override {
    return "ura_test_stop";
  }

  std::vector<hierro::PluginId> requires_plugins() const override {
    return { hierro::plugin_id<ura::ScriptPlugin>() };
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
      .after<ura::StartupSet::ReadyScript>();
    return hierro::Ok();
  }
};

bool has_default_resources(hierro::World& world) {
  return world.has_resource<ura::RuntimeState>()
    && world.has_resource<ura::WaylandState>()
    && world.has_resource<ura::RenderState>()
    && world.has_resource<ura::Scene>() && world.has_resource<ura::Animator>()
    && world.has_resource<ura::FrozenSurfaceStore>()
    && world.has_resource<ura::SavedOutputConfigs>()
    && world.has_resource<ura::OutputProtocolState>()
    && world.has_resource<ura::XdgShellProtocolState>()
    && world.has_resource<ura::LayerShellProtocolState>()
    && world.has_resource<ura::SessionLockProtocolState>()
    && world.has_resource<ura::SurfaceExtensionsState>()
    && world.has_resource<ura::InputProtocolsState>()
    && world.has_resource<ura::SeatState>()
    && world.has_resource<ura::CursorState>()
    && world.has_resource<ura::TextInputState>()
    && world.has_resource<ura::IpcState>()
    && world.has_resource<ura::ScriptState>();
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
  auto output = world.spawn(std::move(output_component));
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
      ura::ToplevelFullscreen>(toplevel)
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
  auto& scene = world.resource<ura::Scene>();
  scene.attach_toplevel(
    entity,
    ura::Rect<double> { .width = 100, .height = 100 },
    ura::WindowTags {},
    ura::ZOrder { ura::SceneLayer::Normal, 0 }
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
  app.add_plugins(ura::DefaultPlugins {});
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
    && app.has_plugin<ura::ScenePlugin>()
    && app.has_plugin<ura::XdgShellPlugin>()
    && app.has_plugin<ura::SeatPlugin>() && app.has_plugin<ura::IpcPlugin>()
    && app.has_plugin<ura::ScriptPlugin>();
  if (!ok) {
    fprintf(stderr, "default plugin set is incomplete\n");
    return 1;
  }

  auto* wayland = app.world().try_resource<ura::WaylandState>();
  if (!wayland || !wayland->compositor) {
    fprintf(stderr, "wayland compositor handle is not stored on WaylandState\n");
    return 1;
  }
  return 0;
}

// Regression: scheduling a frame on an idle output adds a wl_event_loop idle
// callback whose handle_output_frame() only sets OutputCompositorState::needs_render.
// Neither drain_output_frame_requests() nor WaylandDispatch may leave that
// pending frame stalled behind epoll_wait(-1).
class IdleFrameProbePlugin final: public hierro::Plugin {
public:
  struct State {
    bool dispatched_idle_scheduled = false;
    bool dispatched_idle_rendered = false;
    bool empty_needs_frame_committed = false;
    bool idle_skip_preserved_seq = false;
    bool drain_idle_requested = false;
    bool drain_idle_rendered = false;
    uint32_t seq_before_empty_commit = 0;
    uint32_t seq_after_empty_commit = 0;
  };

  std::string_view name() const override {
    return "ura_test_idle_frame_probe";
  }

  std::vector<hierro::PluginId> requires_plugins() const override {
    return {
      hierro::plugin_id<ura::FramePlugin>(),
      hierro::plugin_id<ura::ScriptPlugin>(),
    };
  }

  hierro::Status build(hierro::App& app) override {
    app.world().ensure_resource<State>();
    app
      .add_system(
        hierro::Stage::Startup,
        [](hierro::World& world) -> hierro::Status {
          // Enable the headless output at 1000 Hz so the initial commit and
          // subsequent skip-present transition to an idle output (frame_pending
          // == false, no armed timers) within a couple milliseconds.
          for (auto entity : world.view<ura::Output>()) {
            auto& out = world.get<ura::Output>(entity);
            if (!out.handle)
              continue;
            wlr_output_state state {};
            wlr_output_state_init(&state);
            wlr_output_state_set_enabled(&state, true);
            wlr_output_state_set_custom_mode(&state, 320, 200, 1000000);
            (void)wlr_output_commit_state(out.handle, &state);
            wlr_output_state_finish(&state);
            ura::output::refresh_geometry(world, entity);
          }
          return hierro::Ok();
        }
      )
      .after<ura::StartupSet::ReadyScript>();
    app
      .add_system(
        hierro::Stage::Update,
        [](hierro::World& world) -> hierro::Status {
          auto& state = world.resource<State>();
          if (state.idle_skip_preserved_seq && !state.drain_idle_requested) {
            // Phase 2: output is idle (frame_pending == false) and needs_render
            // is false. Request a frame via ECS; drain_output_frame_requests()
            // in PostUpdate must dispatch idle callbacks in this same tick.
            ura::request_all_output_frames(world, false);
            state.drain_idle_requested = true;
          }
          return hierro::Ok();
        }
      );
    app
      .add_system<ura::FrameRender>([](hierro::World& world) -> hierro::Status {
        auto& state = world.resource<State>();
        for (auto entity :
             world.view<ura::Output, ura::OutputCompositorState>()) {
          if (!world.get<ura::OutputCompositorState>(entity).needs_render)
            continue;
          if (
            state.dispatched_idle_scheduled && !state.dispatched_idle_rendered
          ) {
            state.dispatched_idle_rendered = true;
          } else if (state.drain_idle_requested && !state.drain_idle_rendered) {
            state.drain_idle_rendered = true;
            if (auto* runtime = world.try_resource<ura::RuntimeState>())
              runtime->quit = true;
          }
          break;
        }
        return hierro::Ok();
      })
      .before_system("render_outputs_system");
    app
      .add_system<ura::WaylandFlush>([](hierro::World& world) -> hierro::Status {
        auto& state = world.resource<State>();
        if (!state.dispatched_idle_scheduled) {
          // Wait until the output has completed its first frame and skipped a
          // clean frame so it is genuinely idle (initialized && !frame_pending)
          // with no backend timers armed. Then schedule an idle frame right
          // before WaylandDispatch with NO wakeup_fd write: without dispatching
          // idle sources before epoll_wait(-1), the next tick deadlocks until
          // SIGALRM.
          for (auto entity :
               world.view<ura::Output, ura::OutputCompositorState>()) {
            auto& out = world.get<ura::Output>(entity);
            auto& comp = world.get<ura::OutputCompositorState>(entity);
            if (
              out.handle && out.handle->enabled && comp.initialized
              && !out.handle->frame_pending
            ) {
              state.seq_before_empty_commit = out.handle->commit_seq;
              wlr_output_schedule_frame(out.handle);
              state.dispatched_idle_scheduled = true;
              break;
            }
          }
        } else if (
          state.dispatched_idle_rendered && !state.empty_needs_frame_committed
        ) {
          // Regression: an empty-damage frame with needs_frame=true (such as a
          // hardware cursor move on a static desktop) must still call
          // wlr_output_commit_state(), advancing commit_seq and clearing
          // needs_frame.
          for (auto entity : world.view<ura::Output>()) {
            auto& out = world.get<ura::Output>(entity);
            if (
              out.handle && !out.handle->needs_frame
              && out.handle->commit_seq == state.seq_before_empty_commit + 1
            ) {
              state.empty_needs_frame_committed = true;
              state.seq_after_empty_commit = out.handle->commit_seq;
              break;
            }
          }
        } else if (
          state.empty_needs_frame_committed && !state.idle_skip_preserved_seq
        ) {
          // Once the vblank after that empty commit completes with no new
          // cursor/scene changes, output::commit() must NOT commit again,
          // returning cleanly to idle (frame_pending == false).
          for (auto entity : world.view<ura::Output>()) {
            auto& out = world.get<ura::Output>(entity);
            if (
              out.handle && !out.handle->frame_pending
              && !out.handle->needs_frame
              && out.handle->commit_seq == state.seq_after_empty_commit
            ) {
              state.idle_skip_preserved_seq = true;
              if (auto* runtime = world.try_resource<ura::RuntimeState>())
                runtime->wakeup();
              break;
            }
          }
        }
        return hierro::Ok();
      })
      .before_system("flush_wayland_clients_system");
    return hierro::Ok();
  }
};

int test_idle_frame_does_not_block() {
  // Guard with SIGALRM so a regression back into epoll_wait(-1) fails quickly
  // instead of hanging the test runner.
  alarm(5);
  const auto start = std::chrono::steady_clock::now();

  hierro::App app;
  app.add_plugins(ura::DefaultPlugins {});
  app.add_plugin<IdleFrameProbePlugin>();
  auto finish_status = app.finish();
  if (!finish_status) {
    alarm(0);
    return 77;
  }
  auto run_status = app.run();
  alarm(0);
  if (!run_status) {
    fprintf(
      stderr,
      "idle-frame probe failed: %s: %s\n",
      hierro::to_string(run_status.error().code),
      run_status.error().message.c_str()
    );
    return 1;
  }
  const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
    std::chrono::steady_clock::now() - start
  );
  const auto& probe = app.world().resource<IdleFrameProbePlugin::State>();
  if (
    !probe.dispatched_idle_scheduled || !probe.dispatched_idle_rendered
    || !probe.empty_needs_frame_committed || !probe.idle_skip_preserved_seq
    || !probe.drain_idle_requested || !probe.drain_idle_rendered
  ) {
    fprintf(
      stderr,
      "idle-frame probe incomplete (sched=%d disp_rend=%d empty_commit=%d idle_skip=%d drain_req=%d drain_rend=%d)\n",
      static_cast<int>(probe.dispatched_idle_scheduled),
      static_cast<int>(probe.dispatched_idle_rendered),
      static_cast<int>(probe.empty_needs_frame_committed),
      static_cast<int>(probe.idle_skip_preserved_seq),
      static_cast<int>(probe.drain_idle_requested),
      static_cast<int>(probe.drain_idle_rendered)
    );
    return 1;
  }
  if (elapsed.count() > 3000) {
    fprintf(
      stderr,
      "idle-frame probe stalled unexpectedly (%lld ms)\n",
      static_cast<long long>(elapsed.count())
    );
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
  auto config_file = config_dir + "/init.js";
  if (FILE* file = fopen(config_file.c_str(), "w")) {
    fputs("export default function () {}\n", file);
    fclose(file);
  }
  setenv("XDG_CONFIG_HOME", config_home.c_str(), 1);
  setenv("WLR_BACKENDS", "headless", 1);
  setenv("WLR_HEADLESS_OUTPUTS", "1", 1);
  setenv("WLR_LIBINPUT_NO_DEVICES", "1", 1);

  if (int rc = run_app(true); rc != 0)
    return rc;
  return test_idle_frame_does_not_block();
}
