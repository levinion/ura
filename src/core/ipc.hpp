#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <set>
#include <vector>
#include <wayland-server-core.h>

#include "core/wlr.hpp"
#include <glaze/json/generic_fwd.hpp>
#include <hierro/core/status.hpp>

namespace hierro {
class World;
}

namespace ura {

using IpcJson = glz::generic;

// Resolves the IPC socket path. $URA_SOCKET wins when set (the server binds
// to it, clients connect to it), otherwise the path is derived from
// XDG_RUNTIME_DIR and the Wayland display name. IpcServer::listen additionally
// refuses to replace a path that a live process is still serving.
std::string resolve_ipc_socket_path(std::string_view wayland_display);

// Server-side variant: prefers $URA_SOCKET, but falls back to the path derived
// from this compositor's own display name when another live process already
// serves the override (typically an inherited value pointing at the session
// that spawned a nested instance). IpcServer::listen still refuses to replace
// a socket that a live process serves.
std::string resolve_ipc_server_path(std::string_view wayland_display);

class IpcServer;

class IpcReplyFn {
public:
  IpcReplyFn() = default;

  void operator()(hierro::StatusOr<IpcJson> result) const;
  void operator()(const IpcJson& result) const;
  void error(std::string message) const;

private:
  friend class IpcServer;

  IpcReplyFn(IpcServer* server, uint64_t client_id, uint64_t request_id) :
    server_(server),
    client_id_(client_id),
    request_id_(request_id) {}

  IpcServer* server_ = nullptr;
  uint64_t client_id_ = 0;
  uint64_t request_id_ = 0;
};

class IpcServer {
public:
  using SyncHandler =
    std::function<hierro::StatusOr<IpcJson>(const IpcJson& params)>;
  using AsyncHandler =
    std::function<void(const IpcJson& params, IpcReplyFn reply)>;
  using ClientHandler = std::function<void(int fd)>;
  using WriteStateHandler = std::function<void(int fd, bool writable)>;

  IpcServer();
  ~IpcServer();

  IpcServer(const IpcServer&) = delete;
  IpcServer& operator=(const IpcServer&) = delete;

  hierro::Status listen(std::string path);
  void close();

  int fd() const {
    return this->listen_fd_;
  }

  const std::string& path() const {
    return this->path_;
  }

  void poll_once(int timeout_ms);
  void handle_readable();
  void handle_listen_readable();
  void handle_client_readable(int fd);
  void handle_client_writable(int fd);
  void handle_client_event(int fd, uint32_t events);

  void register_method(std::string name, SyncHandler handler);
  void register_async_method(std::string name, AsyncHandler handler);
  std::vector<std::string> methods() const;

  void subscribe(uint64_t client_id, std::vector<std::string> events);
  bool has_event_subscribers(std::string_view event_name) const;

  uint64_t current_client_id() const {
    return this->active_client_id_;
  }

  void publish_event(std::string_view event_name, const IpcJson& data);

  void set_client_open_handler(ClientHandler handler);
  void set_client_close_handler(ClientHandler handler);
  void set_write_state_handler(WriteStateHandler handler);

private:
  friend class IpcReplyFn;

  struct Client {
    int fd = -1;
    uint64_t id = 0;
    std::string input;
    std::string output;
    std::set<std::string, std::less<>> subscriptions;
    bool discarding = false;
  };

  struct Method {
    SyncHandler sync;
    AsyncHandler async;
  };

  void accept_clients();
  void close_client(int fd);
  void read_client(Client& client);
  void dispatch_line(Client& client, std::string_view line);
  void dispatch_request(Client& client, const IpcJson& request);
  void queue_response(
    uint64_t client_id,
    uint64_t request_id,
    const IpcJson& result
  );
  void
  queue_error(uint64_t client_id, uint64_t request_id, std::string message);
  void queue_event(uint64_t client_id, const std::string& line);
  bool queue_line(Client& client, std::string line);
  bool flush_client(Client& client);
  void notify_write_state(int fd, bool writable);
  bool send_line(int fd, std::string_view line);

  int listen_fd_ = -1;
  std::string path_;
  uint64_t next_client_id_ = 1;
  uint64_t active_client_id_ = 0;

  struct Mutex;
  std::unique_ptr<Mutex> mutex_;

  std::unordered_map<int, Client> clients_;
  std::unordered_map<std::string, Method> methods_;
  ClientHandler client_open_;
  ClientHandler client_close_;
  WriteStateHandler write_state_;
};

struct IpcState {
  std::unique_ptr<IpcServer> server;
  wlr::EventSource listen_source;
  std::unordered_map<int, wlr::EventSource> client_sources;
  wl_listener display_destroy {};
  bool display_listener_installed = false;
  hierro::World* world = nullptr;
};

} // namespace ura
