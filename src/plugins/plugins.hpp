#pragma once

#include <memory>
#include <string_view>
#include <vector>

#include <hierro/core/app.hpp>
#include <hierro/core/plugin.hpp>
#include <hierro/core/plugin_group.hpp>

#include "core/dispatcher.hpp"
#include "core/hierro_status.hpp"
#include "core/schedules.hpp"
#include "core/world_context.hpp"

namespace ura {

// Startup systems run in this order: Lua prepare hook, Wayland/backend start,
// then the Lua ready hook.
struct StartupSet {
  struct PrepareLua {};

  struct StartBackend {};

  struct ReadyLua {};
};

class CorePlugin final: public hierro::Plugin {
public:
  ~CorePlugin() override;
  std::string_view name() const override;
  hierro::Status build(hierro::App& app) override;

private:
  std::unique_ptr<WorldScope> scope;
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

class DefaultPlugins final: public hierro::PluginGroup {
public:
  std::string_view name() const override;
  hierro::PluginGroupBuilder build() const override;
};

} // namespace ura
