#pragma once

#include <string_view>
#include <vector>

#include <hierro/core/app.hpp>
#include <hierro/core/plugin.hpp>
#include <hierro/core/plugin_group.hpp>

// Hierro and ura use the same convenience macro names. Build plugin code with
// ura's Status macros; hierro::Status is handled explicitly at the boundary.
#undef RETURN_IF_ERROR
#undef ASSIGN_OR_RETURN
#undef EXIT_IF_ERROR

#include "ura/core/dispatcher.hpp"
#include "ura/core/status.hpp"

namespace ura {

class UraServer;

// Startup systems run in this order: Lua prepare hook, Wayland/backend start,
// then the Lua ready hook.
struct UraStartupSet {
  struct PrepareLua {};

  struct StartBackend {};

  struct ReadyLua {};
};

struct ServerState {
  UraServer* server = nullptr;
};

struct DispatcherResource {
  UraDispatcher<128>* dispatcher = nullptr;
};

// Destructor guarantees compositor teardown even when an embedding caller
// stops driving App without calling UraServer::destroy() explicitly.
struct UraShutdown {
  bool active = true;

  UraShutdown() = default;
  UraShutdown(const UraShutdown&) = delete;
  UraShutdown& operator=(const UraShutdown&) = delete;

  UraShutdown(UraShutdown&& other) noexcept : active(other.active) {
    other.active = false;
  }

  UraShutdown& operator=(UraShutdown&& other) noexcept {
    if (this != &other) {
      this->active = other.active;
      other.active = false;
    }
    return *this;
  }

  ~UraShutdown();
};

hierro::Status to_hierro_status(const ura::Status& status);
hierro::Status to_hierro_status(const ura::Error& error);

class CorePlugin final: public hierro::Plugin {
public:
  std::string_view name() const override;
  hierro::Status build(hierro::App& app) override;
};

class WaylandPlugin final: public hierro::Plugin {
public:
  std::string_view name() const override;
  hierro::Status build(hierro::App& app) override;
  std::vector<hierro::PluginId> requires_plugins() const override;
};

class HierroRenderPlugin final: public hierro::Plugin {
public:
  std::string_view name() const override;
  hierro::Status build(hierro::App& app) override;
  std::vector<hierro::PluginId> requires_plugins() const override;
};

class ScenePlugin final: public hierro::Plugin {
public:
  std::string_view name() const override;
  hierro::Status build(hierro::App& app) override;
  std::vector<hierro::PluginId> requires_plugins() const override;
};

class ShellPlugin final: public hierro::Plugin {
public:
  std::string_view name() const override;
  hierro::Status build(hierro::App& app) override;
  std::vector<hierro::PluginId> requires_plugins() const override;
};

class SeatPlugin final: public hierro::Plugin {
public:
  std::string_view name() const override;
  hierro::Status build(hierro::App& app) override;
  std::vector<hierro::PluginId> requires_plugins() const override;
};

class IpcPlugin final: public hierro::Plugin {
public:
  std::string_view name() const override;
  hierro::Status build(hierro::App& app) override;
  std::vector<hierro::PluginId> requires_plugins() const override;
};

class LuaPlugin final: public hierro::Plugin {
public:
  std::string_view name() const override;
  hierro::Status build(hierro::App& app) override;
  std::vector<hierro::PluginId> requires_plugins() const override;
};

class UraDefaultPlugins final: public hierro::PluginGroup {
public:
  std::string_view name() const override;
  hierro::PluginGroupBuilder build() const override;
};

} // namespace ura
