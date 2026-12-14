#include "core/app.hpp"
#include <cstdlib>
#include <string>
#include <string_view>
#include <vector>
#include <glaze/json/generic.hpp>
#include "core/ipc.hpp"
#include "core/log.hpp"
#include "core/process.hpp"
#include "core/wlr_headers.hpp"
#include "script/plugin.hpp"
#include "util/json.hpp"

namespace ura {

namespace {

  using util::object_member;

  std::vector<std::string> event_names(const IpcJson& params) {
    std::vector<std::string> result;
    const auto* events = object_member(params, "events");
    if (!events || events->is_null()) {
      result.emplace_back("*");
      return result;
    }
    if (!events->is_array())
      return result;
    for (const auto& event : events->get<IpcJson::array_t>()) {
      if (event.is_string())
        result.push_back(event.get<std::string>());
    }
    return result;
  }

  void register_native_methods(IpcServer& server, hierro::World& world) {
    server.register_method("ping", [](const IpcJson&) {
      return IpcJson {
        { "pong", true },
        { "version", URA_PROJECT_VERSION },
      };
    });

    server.register_method("methods", [&server](const IpcJson&) {
      IpcJson::array_t names;
      for (auto& name : server.methods()) names.emplace_back(std::move(name));
      return IpcJson(std::move(names));
    });

    server.register_method(
      "subscribe",
      [&server](const IpcJson& params) -> hierro::StatusOr<IpcJson> {
        auto events = event_names(params);
        if (events.empty())
          return hierro::StatusOr<IpcJson>(
            hierro::InvalidArgument("params.events must be an array of strings")
          );
        server.subscribe(server.current_client_id(), events);
        IpcJson::array_t subscribed;
        for (auto& event : events) subscribed.emplace_back(std::move(event));
        return IpcJson { { "subscribed", IpcJson(std::move(subscribed)) } };
      }
    );

    server.register_method(
      "compositor.quit",
      [&world](const IpcJson&) -> hierro::StatusOr<IpcJson> {
        auto* runtime = world.try_resource<RuntimeState>();
        if (!runtime)
          return hierro::StatusOr<IpcJson>(
            hierro::NotInitialized("runtime is not initialized")
          );
        runtime->terminate();
        return IpcJson { { "quit", true } };
      }
    );

    server.register_method(
      "script.eval",
      [&world](const IpcJson& params) -> hierro::StatusOr<IpcJson> {
        const auto* code = object_member(params, "code");
        auto* state = world.try_resource<ScriptState>();
        if (!code || !code->is_string())
          return hierro::StatusOr<IpcJson>(
            hierro::InvalidArgument("params.code must be a string")
          );
        if (!state || !state->engine)
          return hierro::StatusOr<IpcJson>(
            hierro::NotInitialized("script engine is not initialized")
          );
        auto result = state->engine->eval(code->get<std::string>());
        if (!result)
          return hierro::StatusOr<IpcJson>(std::unexpected(result.error()));
        return IpcJson { { "output", std::move(*result) } };
      }
    );

    server.register_method("script.status", [&world](const IpcJson&) {
      auto* state = world.try_resource<ScriptState>();
      if (!state || !state->engine)
        return IpcJson { { "running", false } };
      auto status = state->engine->status();
      IpcJson::array_t commands;
      for (auto& name : status.commands) commands.emplace_back(std::move(name));
      return IpcJson {
        { "running", status.running },
        { "active_extensions", status.active_extensions },
        { "commands", IpcJson(std::move(commands)) },
        { "last_error", status.last_error },
        { "memory_usage", status.memory_usage },
      };
    });

    server.register_method("script.cancel", [](const IpcJson&) {
      // Scripts execute synchronously on the main thread with a deadline
      // watchdog, so an IPC request never arrives mid-evaluation.
      return IpcJson { { "cancelled", false } };
    });

    server.register_method(
      "script.reload",
      [&world](const IpcJson&) -> hierro::StatusOr<IpcJson> {
        auto* state = world.try_resource<ScriptState>();
        if (!state || !state->engine)
          return hierro::StatusOr<IpcJson>(
            hierro::NotInitialized("script engine is not initialized")
          );
        auto status = state->engine->reload();
        if (!status)
          return hierro::StatusOr<IpcJson>(std::unexpected(status.error()));
        return IpcJson { { "ok", true } };
      }
    );

    server.register_method(
      "command.run",
      [&world](const IpcJson& params) -> hierro::StatusOr<IpcJson> {
        const auto* name = object_member(params, "name");
        if (!name || !name->is_string())
          return hierro::StatusOr<IpcJson>(
            hierro::InvalidArgument("params.name must be a string")
          );
        auto* state = world.try_resource<ScriptState>();
        if (!state || !state->engine)
          return hierro::StatusOr<IpcJson>(
            hierro::NotInitialized("script engine is not initialized")
          );
        const auto* args = object_member(params, "args");
        auto result = state->engine->run_command(
          name->get<std::string>(), args ? *args : IpcJson {}
        );
        if (!result)
          return hierro::StatusOr<IpcJson>(std::unexpected(result.error()));
        return IpcJson { { "result", std::move(*result) } };
      }
    );
  }

  void remove_event_sources(IpcState& state) {
    state.client_sources.clear();
    state.listen_source.reset();
  }

  void shutdown_ipc(hierro::World& world, bool remove_display_listener = true) {
    auto* state = world.try_resource<IpcState>();
    if (!state)
      return;
    remove_event_sources(*state);
    if (remove_display_listener && state->display_listener_installed) {
      wl_list_remove(&state->display_destroy.link);
      state->display_listener_installed = false;
    }
    if (state->server) {
      state->server->close();
      state->server.reset();
    }
  }

  int handle_ipc_client_event(int fd, uint32_t mask, void* data) {
    auto* server = static_cast<IpcServer*>(data);
    if (!server)
      return 0;
    if (mask & (WL_EVENT_READABLE | WL_EVENT_HANGUP | WL_EVENT_ERROR))
      server->handle_client_readable(fd);
    if (mask & WL_EVENT_WRITABLE)
      server->handle_client_writable(fd);
    return 0;
  }

  int handle_ipc_listen_event(int, uint32_t, void* data) {
    auto* server = static_cast<IpcServer*>(data);
    if (server)
      server->handle_listen_readable();
    return 0;
  }

  void handle_ipc_display_destroy(wl_listener* listener, void*) {
    IpcState* state = nullptr;
    state = wl_container_of(listener, state, display_destroy);
    state->display_listener_installed = false;
    if (state->world) {
      auto* wayland = state->world->try_resource<WaylandState>();
      sync_systemd_environment(
        wayland ? wayland->socket_name : "",
        state->server ? state->server->path() : "",
        true
      );
      shutdown_ipc(*state->world, false);
    }
  }

} // namespace

std::string_view IpcPlugin::name() const {
  return "ura_ipc";
}

std::vector<hierro::PluginId> IpcPlugin::requires_plugins() const {
  return {
    hierro::plugin_id<WaylandPlugin>(),
    hierro::plugin_id<ScriptPlugin>(),
  };
}

hierro::Status IpcPlugin::build(hierro::App& app) {
  auto& world = app.world();
  auto* wayland = world.try_resource<WaylandState>();
  auto* runtime = world.try_resource<RuntimeState>();
  if (!wayland || !wayland->display || !runtime)
    return hierro::FailedPrecondition("Wayland plugin must be built first");

  auto& state = world.ensure_resource<IpcState>();
  state.world = &world;

  app.configure_set<StartupSet::StartIpc>(hierro::Stage::Startup)
    .after<StartupSet::StartScript>()
    .before<StartupSet::ReadyScript>();

  app
    .add_system(
      hierro::Stage::Startup,
      [](hierro::World& world) -> hierro::Status {
        auto* wayland = world.try_resource<WaylandState>();
        auto* runtime = world.try_resource<RuntimeState>();
        auto* state = world.try_resource<IpcState>();
        if (!wayland || !wayland->display || !runtime || !state)
          return hierro::NotInitialized("Wayland plugin is not initialized");

        shutdown_ipc(world);

        auto display_name = wayland->socket_name;
        if (display_name.empty()) {
          if (const auto* env = std::getenv("WAYLAND_DISPLAY"); env && *env)
            display_name = env;
        }
        auto path = resolve_ipc_server_path(display_name);
        const auto requested = resolve_ipc_socket_path(display_name);
        if (path != requested)
          log::info(
            "IPC path {} is served by another process, using {}",
            requested,
            path
          );

        auto server = std::make_unique<IpcServer>();
        auto status = server->listen(path);
        if (!status)
          return status;

        state->server = std::move(server);
        state->world = &world;
        setenv("URA_SOCKET", path.c_str(), 1);
        sync_systemd_environment(wayland->socket_name, path);

        auto* display = wayland->display;
        auto* loop = wl_display_get_event_loop(display);
        auto* raw_server = state->server.get();
        state->server->set_client_open_handler([&world](int fd) {
          auto* state = world.try_resource<IpcState>();
          auto* wayland = world.try_resource<WaylandState>();
          if (!state || !state->server || !wayland || !wayland->display)
            return;
          auto* loop = wl_display_get_event_loop(wayland->display);
          auto* source = wl_event_loop_add_fd(
            loop,
            fd,
            WL_EVENT_READABLE,
            handle_ipc_client_event,
            state->server.get()
          );
          if (source)
            state->client_sources.insert_or_assign(
              fd,
              wlr::EventSource(source)
            );
        });
        state->server->set_client_close_handler([&world](int fd) {
          auto* state = world.try_resource<IpcState>();
          if (!state)
            return;
          auto it = state->client_sources.find(fd);
          if (it == state->client_sources.end())
            return;
          state->client_sources.erase(it);
        });
        state->server->set_write_state_handler([&world](int fd, bool writable) {
          auto* state = world.try_resource<IpcState>();
          if (!state)
            return;
          auto it = state->client_sources.find(fd);
          if (it == state->client_sources.end())
            return;
          auto mask = WL_EVENT_READABLE | (writable ? WL_EVENT_WRITABLE : 0);
          if (it->second)
            wl_event_source_fd_update(it->second.get(), mask);
        });

        register_native_methods(*state->server, world);

        state->listen_source.reset(wl_event_loop_add_fd(
          loop,
          state->server->fd(),
          WL_EVENT_READABLE,
          handle_ipc_listen_event,
          raw_server
        ));
        if (!state->listen_source)
          return hierro::ResourceExhausted("failed to register IPC listener");

        state->display_destroy.notify = handle_ipc_display_destroy;
        wl_display_add_destroy_listener(display, &state->display_destroy);
        state->display_listener_installed = true;

        log::info("IPC listening on {}", path);
        return hierro::Ok();
      }
    )
    .in_set<StartupSet::StartIpc>()
    .named("start_ipc_server");

  app
    .add_system(
      hierro::Stage::Shutdown,
      [](hierro::World& world) -> hierro::Status {
        shutdown_ipc(world);
        return hierro::Ok();
      }
    )
    .named("ipc_shutdown")
    .after_system("wayland_destroy_clients");

  return hierro::Ok();
}

} // namespace ura
