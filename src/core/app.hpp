#pragma once

#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>
#include <hierro/core/app.hpp>
#include <hierro/core/plugin.hpp>
#include <hierro/core/plugin_group.hpp>
#include <hierro/core/status.hpp>
#include "core/wlr.hpp"
#include "core/entity.hpp"
#include "script/plugin.hpp"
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

struct RuntimeState {
  int wakeup_fd = -1;
  wlr::EventSource wakeup_source;
  bool quit = false;

  ~RuntimeState();

  void wakeup();

  void terminate() {
    this->quit = true;
    this->wakeup();
  }
};

class IpcServer;

struct WaylandState {
  wl_display* display = nullptr;
  std::string socket_name;
  wlr_backend* backend = nullptr;
  wlr_session* session = nullptr;
  wlr_compositor* compositor = nullptr;
  wlr_output_layout* output_layout = nullptr;
  std::unique_ptr<ExtWorkspace> ext_workspace;
};

struct IpcState {
  std::unique_ptr<IpcServer> server;
  wlr::EventSource listen_source;
  std::unordered_map<int, wlr::EventSource> client_sources;
  wl_listener display_destroy {};
  bool display_listener_installed = false;
  hierro::World* world = nullptr;
};

struct WaylandDispatch {};

struct FrameExtract {};

struct FrameRender {};

struct WaylandFlush {};

// Startup systems run in this order: backend start, script preparation, IPC,
// then the ready hook.
struct StartupSet {
  struct StartBackend {};

  struct StartScript {};

  struct StartIpc {};

  struct ReadyScript {};
};

// Shutdown systems are ordered with sets because cross-plugin dependencies
// cannot capture SystemIds at build time.
struct ShutdownSet {
  struct CoreReset {};

  struct WaylandClients {};

  struct Protocols {};

  struct SurfaceExtensions {};

  struct Seat {};

  struct Ipc {};

  struct Outputs {};

  struct Script {};

  struct Scene {};

  struct Core {};

  struct Render {};

  struct WaylandBackend {};

  struct WaylandDisplay {};
};

struct RenderOutputsSet {};

struct WaylandFlushSet {};

class CorePlugin final: public hierro::Plugin {
public:
  std::string_view name() const override;
  hierro::Status build(hierro::App& app) override;

private:
};

class WaylandPlugin final: public hierro::Plugin {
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

class DefaultPlugins final: public hierro::PluginGroup {
public:
  std::string_view name() const override;
  hierro::PluginGroupBuilder build() const override;
};

} // namespace ura
