#include "core/app.hpp"
#include <cstdlib>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>
#include <glaze/json/generic.hpp>
#include "core/ipc.hpp"
#include "core/log.hpp"
#include "core/process.hpp"
#include "core/wlr_headers.hpp"
#include "script/plugin.hpp"
#include "scene/components.hpp"
#include "seat/seat.hpp"
#include "util/tag.hpp"
#include "view/output.hpp"
#include "view/toplevel.hpp"

namespace ura {

namespace {

  const IpcJson* object_member(const IpcJson& value, std::string_view key) {
    const auto* object = value.get_if<IpcJson::object_t>();
    if (!object)
      return nullptr;
    auto it = object->find(key);
    return it == object->end() ? nullptr : &it->second;
  }

  std::optional<uint64_t> json_id(const IpcJson& value) {
    if (value.is_number()) {
      auto id = value.get<double>();
      if (id >= 0)
        return static_cast<uint64_t>(id);
    }
    return {};
  }

  std::optional<uint64_t> param_id(const IpcJson& params) {
    if (const auto* id = object_member(params, "id"))
      return json_id(*id);
    return {};
  }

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

  template<typename T>
  IpcJson rect_json(const Rect<T>& rect) {
    return IpcJson {
      { "x", rect.x },
      { "y", rect.y },
      { "width", rect.width },
      { "height", rect.height },
    };
  }

  IpcJson tags_json(const std::vector<Tag>& tags) {
    IpcJson::array_t result;
    result.reserve(tags.size());
    for (const auto& tag : tags) result.emplace_back(tag.name());
    return IpcJson(std::move(result));
  }

  IpcJson window_json(Toplevel& toplevel) {
    auto output = toplevel.output_entity();
    return IpcJson {
      { "id", toplevel.id() },
      { "app_id", toplevel.app_id() },
      { "title", toplevel.title() },
      { "output", output == entt::null ? 0 : to_id(output) },
      { "geometry", rect_json(toplevel.node().bounds) },
      { "focused", toplevel.is_focused() },
      { "fullscreen", toplevel.is_fullscreen() },
      { "maximized", toplevel.is_maximized() },
      { "floating", false },
      { "tags", tags_json(toplevel.tags().values) },
      { "opacity", toplevel.opacity().value },
      { "z_index", toplevel.z_order().layer },
    };
  }

  IpcJson window_list(hierro::World& world) {
    IpcJson::array_t windows;
    auto toplevels = ToplevelView::all(world);
    windows.reserve(toplevels.size());
    for (auto* toplevel : toplevels) {
      if (toplevel)
        windows.push_back(window_json(*toplevel));
    }
    return IpcJson(std::move(windows));
  }

  Toplevel* focused_toplevel(hierro::World& world) {
    for (auto* toplevel : ToplevelView::all(world)) {
      if (toplevel && toplevel->is_focused())
        return toplevel;
    }
    return nullptr;
  }

  IpcJson output_list(hierro::World& world) {
    IpcJson::array_t outputs;
    auto view = world.registry().view<Output, OutputTags>();
    outputs.reserve(view.size_hint());
    for (auto entity : view) {
      auto* output = &view.get<Output>(entity);
      auto* tags = &view.get<OutputTags>(entity);
      outputs.push_back(
        IpcJson {
          { "id", output::id(world, entity) },
          { "name", output->name },
          { "logical_geometry",
            rect_json(output::logical_geometry(world, entity)) },
          { "usable_geometry", rect_json(output->usable_area) },
          { "scale", output::scale(world, entity) },
          { "tags", tags_json(tags->values) },
        }
      );
    }
    return IpcJson(std::move(outputs));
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

    server.register_method("window.list", [&world](const IpcJson&) {
      return window_list(world);
    });

    server.register_method("window.focused", [&world](const IpcJson&) {
      if (auto* toplevel = focused_toplevel(world))
        return window_json(*toplevel);
      return IpcJson(nullptr);
    });

    server.register_method(
      "window.close",
      [&world](const IpcJson& params) -> hierro::StatusOr<IpcJson> {
        Toplevel* toplevel = nullptr;
        if (auto id = param_id(params))
          toplevel = toplevel::from_id(world, *id);
        else
          toplevel = focused_toplevel(world);
        if (!toplevel)
          return hierro::StatusOr<IpcJson>(
            hierro::NotFound("window not found")
          );
        toplevel->close();
        return IpcJson { { "closed", true } };
      }
    );

    server.register_method(
      "window.focus",
      [&world](const IpcJson& params) -> hierro::StatusOr<IpcJson> {
        auto id = param_id(params);
        if (!id)
          return hierro::StatusOr<IpcJson>(
            hierro::InvalidArgument("missing window id")
          );
        auto* toplevel = toplevel::from_id(world, *id);
        if (!toplevel)
          return hierro::StatusOr<IpcJson>(
            hierro::NotFound("window not found")
          );
        toplevel->focus();
        return IpcJson { { "focused", *id } };
      }
    );

    server.register_method("output.list", [&world](const IpcJson&) {
      return output_list(world);
    });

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

    server.register_async_method(
      "script.eval",
      [&world](const IpcJson& params, IpcReplyFn reply) {
        const auto* code = object_member(params, "code");
        auto* state = world.try_resource<ScriptState>();
        if (!code || !code->is_string()) {
          reply.error("params.code must be a string");
          return;
        }
        if (!state || !state->engine) {
          reply.error("script engine is not initialized");
          return;
        }
        state->engine->eval_async(
          code->get<std::string>(),
          [reply](hierro::StatusOr<std::string> result) mutable {
            if (!result)
              reply.error(result.error().message);
            else
              reply(IpcJson { { "output", *result } });
          }
        );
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

    server.register_method("script.cancel", [&world](const IpcJson&) {
      auto* state = world.try_resource<ScriptState>();
      if (state && state->engine)
        state->engine->cancel_current();
      return IpcJson { { "cancelled", true } };
    });

    server.register_async_method(
      "script.reload",
      [&world](const IpcJson&, IpcReplyFn reply) {
        auto* state = world.try_resource<ScriptState>();
        if (!state || !state->engine) {
          reply.error("script engine is not initialized");
          return;
        }
        (void)state->engine->discover_extensions({});
        state->engine->reload_async([reply](hierro::Status status) mutable {
          if (!status)
            reply.error(status.error().message);
          else
            reply(IpcJson { { "ok", true } });
        });
      }
    );

    server.register_async_method(
      "command.run",
      [&world](const IpcJson& params, IpcReplyFn reply) {
        const auto* name = object_member(params, "name");
        if (!name || !name->is_string()) {
          reply.error("params.name must be a string");
          return;
        }
        auto* state = world.try_resource<ScriptState>();
        if (!state || !state->engine) {
          reply.error("script engine is not initialized");
          return;
        }
        const auto* args = object_member(params, "args");
        state->engine->run_command_async(
          name->get<std::string>(),
          args ? *args : IpcJson {},
          [reply](hierro::StatusOr<std::string> result) mutable {
            if (!result)
              reply.error(result.error().message);
            else
              reply(IpcJson { { "result", *result } });
          }
        );
      }
    );
  }

  void remove_event_sources(IpcState& state) {
    for (auto& [_, source] : state.client_sources) {
      if (source)
        wl_event_source_remove(source);
    }
    state.client_sources.clear();
    if (state.listen_source) {
      wl_event_source_remove(state.listen_source);
      state.listen_source = nullptr;
    }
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
        auto path = resolve_ipc_socket_path(display_name);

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
            state->client_sources[fd] = source;
        });
        state->server->set_client_close_handler([&world](int fd) {
          auto* state = world.try_resource<IpcState>();
          if (!state)
            return;
          auto it = state->client_sources.find(fd);
          if (it == state->client_sources.end())
            return;
          if (it->second)
            wl_event_source_remove(it->second);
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
            wl_event_source_fd_update(it->second, mask);
        });

        register_native_methods(*state->server, world);

        state->listen_source = wl_event_loop_add_fd(
          loop,
          state->server->fd(),
          WL_EVENT_READABLE,
          handle_ipc_listen_event,
          raw_server
        );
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
        if (
          auto* state = world.try_resource<IpcState>(); state && state->server
        ) {
          auto* wayland = world.try_resource<WaylandState>();
          sync_systemd_environment(
            wayland ? wayland->socket_name : "",
            state->server->path(),
            true
          );
        }
        shutdown_ipc(world);
        return hierro::Ok();
      }
    )
    .named("ipc_shutdown")
    .after_system("wayland_destroy_clients");

  return hierro::Ok();
}

} // namespace ura
