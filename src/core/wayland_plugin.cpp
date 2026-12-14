#include "core/app.hpp"
#include <cerrno>
#include <unistd.h>
#include <cstdlib>
#include "core/log.hpp"
#include "core/process.hpp"
#include "core/wlr_headers.hpp"
#include "render/plan.hpp"
#include "render/renderer.hpp"

namespace ura {

namespace {

  // Unlocks wlr_buffers whose GPU work finished so wl_buffer.release reaches
  // the client on the flush that follows. Without this a completed retirement
  // would wait for the next rendered frame, which may never come.
  void drain_retired_gpu_resources(hierro::World& world) {
    auto* render = world.try_resource<RenderState>();
    if (!render || !render->renderer || !has_retired(*render))
      return;
    (void)collect_retired(*render);
  }

  // Returns true when any output already has a frame waiting for
  // FrameExtract/FrameRender in this tick. Blocking in epoll_wait(-1) when
  // true would stall that frame until an unrelated fd wakes the loop.
  bool has_pending_output_render(hierro::World& world) {
    auto view = world.view<OutputCompositorState>();
    for (auto entity : view) {
      if (view.get<OutputCompositorState>(entity).needs_render)
        return true;
    }
    return false;
  }

  int handle_runtime_wakeup(int fd, uint32_t, void*) {
    uint64_t value = 0;
    while (read(fd, &value, sizeof(value)) > 0) {}
    return 0;
  }

} // namespace

std::string_view WaylandPlugin::name() const {
  return "ura_wayland";
}

std::vector<hierro::PluginId> WaylandPlugin::requires_plugins() const {
  return { hierro::plugin_id<CorePlugin>() };
}

hierro::Status WaylandPlugin::build(hierro::App& app) {
  if (!app.world().try_resource<RuntimeState>())
    return hierro::FailedPrecondition("core plugin must be built first");

  app.main_schedule_order().insert_before(
    hierro::Stage::PreUpdate,
    hierro::schedule_id<WaylandDispatch>()
  );
  app.main_schedule_order().insert_before(
    hierro::Stage::Last,
    hierro::schedule_id<WaylandFlush>()
  );

  auto& state = app.world().ensure_resource<WaylandState>();
  state.display = wl_display_create();
  if (!state.display)
    return hierro::ResourceExhausted("failed to create Wayland display");

  auto* loop = wl_display_get_event_loop(state.display);
  state.backend = wlr_backend_autocreate(loop, &state.session);
  if (!state.backend)
    return hierro::DeviceError("failed to create wlroots backend");

  state.output_layout = wlr_output_layout_create(state.display);

  app.configure_set<StartupSet::StartBackend>(hierro::Stage::Startup)
    .before<StartupSet::ReadyScript>();

  app
    .add_system(
      hierro::Stage::Startup,
      [](hierro::World& world) -> hierro::Status {
        auto* wayland = world.try_resource<WaylandState>();
        auto* runtime = world.try_resource<RuntimeState>();
        if (
          !wayland || !wayland->display || !wayland->backend || !runtime
          || runtime->wakeup_fd == -1
        )
          return hierro::NotInitialized("Wayland plugin is not initialized");

        auto* socket = wl_display_add_socket_auto(wayland->display);
        if (!socket)
          return hierro::IoError("failed to create Wayland socket");
        if (!wlr_backend_start(wayland->backend))
          return hierro::DeviceError("failed to start wlroots backend");

        wayland->socket_name = socket;
        setenv("WAYLAND_DISPLAY", socket, true);
        if (
          const auto* ura_socket = std::getenv("URA_SOCKET");
          ura_socket && *ura_socket
        )
          sync_systemd_environment(socket, ura_socket);
        log::info("Running Wayland compositor on WAYLAND_DISPLAY={}", socket);

        auto* loop = wl_display_get_event_loop(wayland->display);
        runtime->wakeup_source.reset(wl_event_loop_add_fd(
          loop,
          runtime->wakeup_fd,
          WL_EVENT_READABLE,
          handle_runtime_wakeup,
          nullptr
        ));
        if (!runtime->wakeup_source)
          return hierro::IoError("failed to attach runtime wakeup eventfd");
        return hierro::Ok();
      }
    )
    .in_set<StartupSet::StartBackend>();

  app
    .add_system<WaylandDispatch>([](hierro::World& world) -> hierro::Status {
      auto* wayland = world.try_resource<WaylandState>();
      auto* runtime = world.try_resource<RuntimeState>();
      if (!wayland || !wayland->display || !runtime)
        return hierro::NotInitialized("Wayland plugin is not initialized");

      if (runtime->quit) {
        world.send_event(hierro::AppExit {});
        return hierro::Ok();
      }

      auto* loop = wl_display_get_event_loop(wayland->display);
      drain_retired_gpu_resources(world);
      wl_display_flush_clients(wayland->display);
      // Dispatch idle sources (such as wlroots' output idle_frame) before
      // entering epoll_wait: wl_event_loop_dispatch(loop, -1) runs idle
      // callbacks and then sleeps in epoll_wait(-1) even if handle_output_frame
      // just set needs_render=true. Poll non-blockingly whenever a frame is
      // already pending so it reaches FrameExtract/FrameRender immediately.
      wl_event_loop_dispatch_idle(loop);
      const int timeout =
        (runtime->quit || has_pending_output_render(world)) ? 0 : -1;
      if (wl_event_loop_dispatch(loop, timeout) == -1 && errno != EINTR)
        return hierro::IoError("failed to dispatch Wayland event loop");
      // Events dispatched above (keyboard, pointer, IME) must reach clients
      // before FrameExtract/FrameRender run in this same tick, otherwise a
      // keystroke waits for the post-render WaylandFlush.
      wl_display_flush_clients(wayland->display);

      if (runtime->quit)
        world.send_event(hierro::AppExit {});
      return hierro::Ok();
    })
    .named("poll_wayland_event_loop_system");

  app
    .add_system<WaylandFlush>([](hierro::World& world) -> hierro::Status {
      auto* wayland = world.try_resource<WaylandState>();
      auto* runtime = world.try_resource<RuntimeState>();
      if (!wayland || !wayland->display || !runtime)
        return hierro::NotInitialized("Wayland plugin is not initialized");

      drain_retired_gpu_resources(world);
      wl_display_flush_clients(wayland->display);
      if (runtime->quit)
        world.send_event(hierro::AppExit {});
      return hierro::Ok();
    })
    .named("flush_wayland_clients_system");

  app.set_runner([](hierro::App& app) -> hierro::Status {
    while (true) {
      if (auto status = app.update(); !status)
        return status;
      if (app.should_exit())
        break;
    }
    return hierro::Ok();
  });

  app
    .add_system(
      hierro::Stage::Shutdown,
      [](hierro::World& world) -> hierro::Status {
        auto* wayland = world.try_resource<WaylandState>();
        if (wayland && wayland->display)
          wl_display_destroy_clients(wayland->display);
        return hierro::Ok();
      }
    )
    .named("wayland_destroy_clients");

  app
    .add_system(
      hierro::Stage::Shutdown,
      [](hierro::World& world) -> hierro::Status {
        auto* wayland = world.try_resource<WaylandState>();
        if (wayland && wayland->backend) {
          wlr_backend_destroy(wayland->backend);
          wayland->backend = nullptr;
        }
        return hierro::Ok();
      }
    )
    .named("wayland_destroy_backend")
    .after_system("render_destroy_resources");

  app
    .add_system(
      hierro::Stage::Shutdown,
      [](hierro::World& world) -> hierro::Status {
        auto* wayland = world.try_resource<WaylandState>();
        if (wayland && wayland->display) {
          const auto* ura_socket = std::getenv("URA_SOCKET");
          sync_systemd_environment(
            wayland->socket_name,
            ura_socket ? ura_socket : "",
            true
          );
          wl_display_destroy(wayland->display);
          wayland->display = nullptr;
        }
        return hierro::Ok();
      }
    )
    .named("wayland_destroy_display")
    .after_system("wayland_destroy_backend")
    .after_system("surface_extensions_shutdown")
    .after_system("script_shutdown")
    .after_system("ipc_shutdown")
    .after_system("core_clear_state");

  return hierro::Ok();
}

} // namespace ura
