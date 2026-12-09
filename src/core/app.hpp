#pragma once

#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <hierro/core/app.hpp>
#include <hierro/core/plugin.hpp>
#include <hierro/core/plugin_group.hpp>
#include <hierro/core/status.hpp>

#include "core/dispatcher.hpp"
#include "core/world_context.hpp"
#include "view/ext_workspace.hpp"
#include "view/protocols.hpp"

namespace ura {

using hierro::Error;
using hierro::Ok;
using hierro::Status;
using hierro::StatusOr;
using ErrorCode = hierro::Code;
using hierro::DeviceError;
using hierro::FailedPrecondition;
using hierro::Internal;
using hierro::InvalidArgument;
using hierro::IoError;
using hierro::NotFound;
using hierro::NotInitialized;
using hierro::ResourceExhausted;
using hierro::to_string;
using hierro::Unsupported;

inline std::unexpected<Error> ScriptError(std::string message) {
  return hierro::InvalidArgument(std::move(message));
}

struct RuntimeState {
  std::unique_ptr<Dispatcher<128>> dispatcher;
  bool quit = false;

  void terminate() {
    this->quit = true;
    if (this->dispatcher)
      this->dispatcher->wakeup();
  }
};

struct WaylandState {
  wl_display* display = nullptr;
  wlr_backend* backend = nullptr;
  wlr_session* session = nullptr;
  wlr_output_layout* output_layout = nullptr;
  std::unique_ptr<ExtWorkspace> ext_workspace;
};

struct WaylandDispatch {};

struct FrameExtract {};

struct FrameRender {};

struct WaylandFlush {};

inline RuntimeState& runtime_state() {
  return resource<RuntimeState>();
}

inline WaylandState& wayland_state() {
  return resource<WaylandState>();
}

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
