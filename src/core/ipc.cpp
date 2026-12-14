#include "core/ipc.hpp"
#include <algorithm>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <mutex>
#include <poll.h>
#include <string>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>
#include <glaze/json/generic.hpp>
#include "util/json.hpp"

namespace ura {

namespace {

  constexpr std::size_t max_line_size = 1024 * 1024;

  std::string runtime_dir() {
    if (const auto* value = std::getenv("XDG_RUNTIME_DIR"); value && *value)
      return value;
    return {};
  }

  std::string display_name(std::string_view value) {
    if (!value.empty())
      return std::string(value);
    if (const auto* env = std::getenv("WAYLAND_DISPLAY"); env && *env)
      return env;
    return "wayland-0";
  }

  std::optional<uint64_t> json_id(const IpcJson& value) {
    if (value.is_number()) {
      auto id = value.get<double>();
      if (id >= 0 && id <= static_cast<double>(UINT64_MAX))
        return static_cast<uint64_t>(id);
    }
    return {};
  }

  const IpcJson* object_member(const IpcJson& value, std::string_view key) {
    const auto* object = value.get_if<IpcJson::object_t>();
    if (!object)
      return nullptr;
    auto it = object->find(key);
    return it == object->end() ? nullptr : &it->second;
  }

  uint64_t request_id_value(const IpcJson& request) {
    if (const auto* id = object_member(request, "id"))
      if (auto value = json_id(*id))
        return *value;
    return 0;
  }

  IpcJson ok_response(const IpcJson& id, const IpcJson& result) {
    return IpcJson {
      { "id", id },
      { "ok", true },
      { "result", result },
    };
  }

  IpcJson error_response(const IpcJson& id, std::string_view message) {
    return IpcJson {
      { "id", id },
      { "ok", false },
      { "error", std::string(message) },
    };
  }

  // Reports whether some process is currently accepting connections on
  // `address`. A socket file whose owner died (crash, SIGKILL) refuses the
  // connection with ECONNREFUSED and may be replaced; anything we cannot
  // prove dead -- EACCES, a full backlog -- counts as live so a second
  // compositor can never take over a running session's socket.
  bool ipc_socket_is_live(const sockaddr_un& address) {
    int fd = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    // Fail closed: without a probe socket we cannot prove the path is dead,
    // so refuse to replace it rather than risk stealing a live session.
    if (fd == -1)
      return true;
    const int connected = ::connect(
      fd,
      reinterpret_cast<const sockaddr*>(&address),
      sizeof(address)
    );
    const int error = errno;
    ::close(fd);
    if (connected == 0)
      return true;
    return error != ECONNREFUSED && error != ENOENT;
  }

  std::string derive_ipc_socket_path(std::string_view wayland_display) {
    auto display = display_name(wayland_display);
    auto runtime = runtime_dir();
    if (!runtime.empty())
      return runtime + "/ura-" + display + ".sock";
    return "/tmp/ura-" + std::to_string(static_cast<unsigned long>(getuid()))
      + "-" + display + ".sock";
  }

} // namespace

struct IpcServer::Mutex {
  std::recursive_mutex value;
};

std::string resolve_ipc_socket_path(std::string_view wayland_display) {
  if (
    const auto* configured = std::getenv("URA_SOCKET");
    configured && *configured
  )
    return configured;

  return derive_ipc_socket_path(wayland_display);
}

std::string resolve_ipc_server_path(std::string_view wayland_display) {
  auto own = derive_ipc_socket_path(wayland_display);
  const auto* configured = std::getenv("URA_SOCKET");
  if (!configured || !*configured)
    return own;

  std::string override_path { configured };
  if (override_path == own)
    return own;

  sockaddr_un address {};
  address.sun_family = AF_UNIX;
  if (override_path.size() >= sizeof(address.sun_path))
    return own;
  std::memcpy(
    address.sun_path,
    override_path.data(),
    override_path.size()
  );

  // An inherited URA_SOCKET usually points at the session that launched this
  // process (nested compositors, dev runs, test harnesses). Binding it would
  // be wrong, and stealing it is worse, so fall back to the path derived from
  // our own display name. An override that is free (or stale) is still
  // honoured, which keeps explicit headless/test paths working.
  if (ipc_socket_is_live(address))
    return own;
  return override_path;
}

IpcServer::IpcServer() : mutex_(std::make_unique<Mutex>()) {}

IpcServer::~IpcServer() {
  this->close();
}

hierro::Status IpcServer::listen(std::string path) {
  this->close();
  if (path.empty())
    return hierro::InvalidArgument("IPC socket path is empty");

  sockaddr_un address {};
  address.sun_family = AF_UNIX;
  if (path.size() >= sizeof(address.sun_path))
    return hierro::InvalidArgument("IPC socket path is too long");
  std::memcpy(address.sun_path, path.data(), path.size());
  address.sun_path[path.size()] = '\0';

  // Refuse to replace a socket that a live process still serves. The
  // unconditional unlink() this replaces let a headless/second instance steal
  // a running session's path, leaving the first compositor listening on an
  // unlinked inode that no client could reach.
  struct stat existing {};
  if (::lstat(path.c_str(), &existing) == 0) {
    if (!S_ISSOCK(existing.st_mode))
      return hierro::IoError(
        "refusing to replace non-socket IPC path " + path
      );
    if (ipc_socket_is_live(address))
      return hierro::IoError(
        "IPC socket is already served by a live process: " + path
        + " (set URA_SOCKET to use a different path)"
      );
  }

  int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
  if (fd == -1)
    return hierro::IoError(
      std::string("failed to create IPC socket: ") + std::strerror(errno)
    );

  ::unlink(path.c_str());
  if (
    ::bind(fd, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == -1
  ) {
    auto error =
      std::string("failed to bind IPC socket: ") + std::strerror(errno);
    ::close(fd);
    return hierro::IoError(std::move(error));
  }
  if (::listen(fd, 16) == -1) {
    auto error =
      std::string("failed to listen on IPC socket: ") + std::strerror(errno);
    ::close(fd);
    ::unlink(path.c_str());
    return hierro::IoError(std::move(error));
  }

  this->listen_fd_ = fd;
  this->path_ = std::move(path);
  return hierro::Ok();
}

void IpcServer::close() {
  std::scoped_lock lock(this->mutex_->value);
  for (auto& [fd, client] : this->clients_) {
    ::close(fd);
    if (this->client_close_)
      this->client_close_(fd);
  }
  this->clients_.clear();
  if (this->listen_fd_ != -1) {
    ::close(this->listen_fd_);
    this->listen_fd_ = -1;
  }
  if (!this->path_.empty()) {
    ::unlink(this->path_.c_str());
    this->path_.clear();
  }
}

void IpcServer::set_client_open_handler(ClientHandler handler) {
  std::scoped_lock lock(this->mutex_->value);
  this->client_open_ = std::move(handler);
}

void IpcServer::set_client_close_handler(ClientHandler handler) {
  std::scoped_lock lock(this->mutex_->value);
  this->client_close_ = std::move(handler);
}

void IpcServer::set_write_state_handler(WriteStateHandler handler) {
  std::scoped_lock lock(this->mutex_->value);
  this->write_state_ = std::move(handler);
}

void IpcServer::register_method(std::string name, SyncHandler handler) {
  std::scoped_lock lock(this->mutex_->value);
  this->methods_.insert_or_assign(
    std::move(name),
    Method { .sync = std::move(handler), .async = nullptr }
  );
}

void IpcServer::register_async_method(std::string name, AsyncHandler handler) {
  std::scoped_lock lock(this->mutex_->value);
  this->methods_.insert_or_assign(
    std::move(name),
    Method { .sync = nullptr, .async = std::move(handler) }
  );
}

std::vector<std::string> IpcServer::methods() const {
  std::scoped_lock lock(this->mutex_->value);
  std::vector<std::string> result;
  result.reserve(this->methods_.size());
  for (const auto& [name, _] : this->methods_) result.push_back(name);
  return result;
}

bool IpcServer::has_event_subscribers(std::string_view event_name) const {
  std::scoped_lock lock(this->mutex_->value);
  for (const auto& [_, client] : this->clients_) {
    if (
      client.subscriptions.contains(event_name)
      || client.subscriptions.contains("*")
    )
      return true;
  }
  return false;
}

void IpcServer::subscribe(uint64_t client_id, std::vector<std::string> events) {
  std::scoped_lock lock(this->mutex_->value);
  for (auto& [_, client] : this->clients_) {
    if (client.id != client_id)
      continue;
    for (auto& event : events) client.subscriptions.insert(std::move(event));
    return;
  }
}

void IpcServer::accept_clients() {
  std::scoped_lock lock(this->mutex_->value);
  if (this->listen_fd_ == -1)
    return;

  while (true) {
    int fd =
      accept4(this->listen_fd_, nullptr, nullptr, SOCK_NONBLOCK | SOCK_CLOEXEC);
    if (fd == -1) {
      if (errno == EINTR)
        continue;
      break;
    }

    Client client;
    client.fd = fd;
    client.id = this->next_client_id_++;
    auto id = client.id;
    this->clients_.emplace(fd, std::move(client));
    if (this->client_open_)
      this->client_open_(fd);
    (void)id;
  }
}

void IpcServer::close_client(int fd) {
  auto it = this->clients_.find(fd);
  if (it == this->clients_.end())
    return;
  ::close(fd);
  this->clients_.erase(it);
  if (this->client_close_)
    this->client_close_(fd);
}

bool IpcServer::send_line(int fd, std::string_view line) {
  std::string data(line);
  data.push_back('\n');
  std::size_t sent = 0;
  while (sent < data.size()) {
    auto n = ::send(fd, data.data() + sent, data.size() - sent, MSG_NOSIGNAL);
    if (n > 0) {
      sent += static_cast<std::size_t>(n);
      continue;
    }
    if (n == -1 && errno == EINTR)
      continue;
    return false;
  }
  return true;
}

void IpcServer::notify_write_state(int fd, bool writable) {
  if (this->write_state_)
    this->write_state_(fd, writable);
}

bool IpcServer::queue_line(Client& client, std::string line) {
  line.push_back('\n');
  bool was_empty = client.output.empty();
  client.output += std::move(line);
  if (was_empty)
    this->notify_write_state(client.fd, true);
  return this->flush_client(client);
}

bool IpcServer::flush_client(Client& client) {
  while (!client.output.empty()) {
    auto n = ::send(
      client.fd,
      client.output.data(),
      client.output.size(),
      MSG_NOSIGNAL
    );
    if (n > 0) {
      client.output.erase(0, static_cast<std::size_t>(n));
      continue;
    }
    if (n == -1 && errno == EINTR)
      continue;
    if (n == -1 && (errno == EAGAIN || errno == EWOULDBLOCK))
      return true;
    auto fd = client.fd;
    this->close_client(fd);
    return false;
  }
  this->notify_write_state(client.fd, false);
  return true;
}

void IpcServer::queue_response(
  uint64_t client_id,
  uint64_t request_id,
  const IpcJson& result
) {
  std::scoped_lock lock(this->mutex_->value);
  for (auto& [_, client] : this->clients_) {
    if (client.id != client_id)
      continue;
    auto line = util::stringify_generic_json(ok_response(IpcJson(request_id), result));
    if (!line.empty())
      this->queue_line(client, std::move(line));
    return;
  }
}

void IpcServer::queue_error(
  uint64_t client_id,
  uint64_t request_id,
  std::string message
) {
  std::scoped_lock lock(this->mutex_->value);
  for (auto& [_, client] : this->clients_) {
    if (client.id != client_id)
      continue;
    auto line = util::stringify_generic_json(error_response(IpcJson(request_id), message));
    if (!line.empty())
      this->queue_line(client, std::move(line));
    return;
  }
}

void IpcServer::dispatch_line(Client& client, std::string_view line) {
  IpcJson request;
  if (!util::parse_generic_json(line, request) || !request.is_object()) {
    IpcJson id(uint64_t { 0 });
    auto response = util::stringify_generic_json(error_response(id, "invalid JSON request"));
    if (!response.empty())
      this->queue_line(client, std::move(response));
    return;
  }

  auto id = request_id_value(request);
  const auto* method = object_member(request, "method");
  if (!method || !method->is_string()) {
    auto response =
      util::stringify_generic_json(error_response(IpcJson(id), "missing method"));
    if (!response.empty())
      this->queue_line(client, std::move(response));
    return;
  }

  const IpcJson* params = object_member(request, "params");
  static const IpcJson empty_params;

  auto method_name = method->get<std::string>();
  auto it = this->methods_.find(method_name);
  if (it == this->methods_.end()) {
    auto response = util::stringify_generic_json(
      error_response(IpcJson(id), "unknown method: " + method_name)
    );
    if (!response.empty())
      this->queue_line(client, std::move(response));
    return;
  }

  this->active_client_id_ = client.id;
  auto& entry = it->second;
  if (entry.sync) {
    auto result = entry.sync(params ? *params : empty_params);
    this->active_client_id_ = 0;
    if (result)
      this->queue_response(client.id, id, *result);
    else
      this->queue_error(client.id, id, result.error().message);
    return;
  }

  if (entry.async) {
    entry.async(
      params ? *params : empty_params,
      IpcReplyFn(this, client.id, id)
    );
    this->active_client_id_ = 0;
    return;
  }

  this->active_client_id_ = 0;
  auto response =
    util::stringify_generic_json(error_response(IpcJson(id), "method has no handler"));
  if (!response.empty())
    this->queue_line(client, std::move(response));
}

void IpcServer::read_client(Client& client) {
  char buffer[8192];
  while (true) {
    auto n = ::recv(client.fd, buffer, sizeof(buffer), 0);
    if (n > 0) {
      client.input.append(buffer, static_cast<std::size_t>(n));
      continue;
    }
    if (n == 0) {
      auto fd = client.fd;
      this->close_client(fd);
      return;
    }
    if (errno == EINTR)
      continue;
    if (errno == EAGAIN || errno == EWOULDBLOCK)
      break;
    auto fd = client.fd;
    this->close_client(fd);
    return;
  }

  while (true) {
    if (client.discarding) {
      auto newline = client.input.find('\n');
      if (newline == std::string::npos) {
        if (client.input.size() > max_line_size)
          client.input.clear();
        break;
      }
      client.input.erase(0, newline + 1);
      client.discarding = false;
      continue;
    }

    auto newline = client.input.find('\n');
    if (newline == std::string::npos) {
      if (client.input.size() > max_line_size) {
        auto response = util::stringify_generic_json(
          error_response(IpcJson(uint64_t { 0 }), "request line too large")
        );
        if (!response.empty() && !this->queue_line(client, std::move(response)))
          return;
        client.input.clear();
        client.discarding = true;
      }
      break;
    }

    auto line = client.input.substr(0, newline);
    client.input.erase(0, newline + 1);
    if (line.size() > max_line_size) {
      auto response = util::stringify_generic_json(
        error_response(IpcJson(uint64_t { 0 }), "request line too large")
      );
      if (!response.empty() && !this->queue_line(client, std::move(response)))
        return;
      continue;
    }
    if (line.empty() || line == "\r")
      continue;
    if (line.back() == '\r')
      line.pop_back();
    this->dispatch_line(client, line);
    if (this->clients_.find(client.fd) == this->clients_.end())
      return;
  }
}

void IpcServer::handle_listen_readable() {
  this->accept_clients();
}

void IpcServer::handle_client_readable(int fd) {
  std::scoped_lock lock(this->mutex_->value);
  auto it = this->clients_.find(fd);
  if (it == this->clients_.end())
    return;
  this->read_client(it->second);
}

void IpcServer::handle_client_writable(int fd) {
  std::scoped_lock lock(this->mutex_->value);
  auto it = this->clients_.find(fd);
  if (it == this->clients_.end())
    return;
  this->flush_client(it->second);
}

void IpcServer::handle_client_event(int fd, uint32_t events) {
  if (events & (POLLIN | POLLHUP | POLLERR))
    this->handle_client_readable(fd);
  if (events & POLLOUT)
    this->handle_client_writable(fd);
}

void IpcServer::poll_once(int timeout_ms) {
  std::vector<pollfd> fds;
  {
    std::scoped_lock lock(this->mutex_->value);
    if (this->listen_fd_ != -1)
      fds.push_back({ this->listen_fd_, POLLIN, 0 });
    for (auto& [fd, client] : this->clients_) {
      short events = POLLIN;
      if (!client.output.empty())
        events |= POLLOUT;
      fds.push_back({ fd, events, 0 });
    }
  }

  if (fds.empty()) {
    if (timeout_ms > 0)
      ::poll(nullptr, 0, timeout_ms);
    return;
  }

  if (::poll(fds.data(), fds.size(), timeout_ms) == -1)
    return;

  for (auto& entry : fds) {
    if (entry.revents == 0)
      continue;
    if (entry.fd == this->listen_fd_) {
      this->handle_listen_readable();
      continue;
    }
    this->handle_client_event(entry.fd, entry.revents);
  }
}

void IpcServer::handle_readable() {
  this->poll_once(0);
}

void IpcServer::publish_event(
  std::string_view event_name,
  const IpcJson& data
) {
  auto line = util::stringify_generic_json(
    IpcJson {
      { "event", std::string(event_name) },
      { "data", data },
    }
  );
  if (line.empty())
    return;

  std::scoped_lock lock(this->mutex_->value);
  std::vector<int> targets;
  for (auto& [fd, client] : this->clients_) {
    if (
      client.subscriptions.contains(event_name)
      || client.subscriptions.contains("*")
    )
      targets.push_back(fd);
  }
  for (auto fd : targets) {
    auto it = this->clients_.find(fd);
    if (it != this->clients_.end())
      this->queue_line(it->second, line);
  }
}

void IpcReplyFn::operator()(hierro::StatusOr<IpcJson> result) const {
  if (!this->server_)
    return;
  if (result)
    this->operator()(*result);
  else
    this->error(result.error().message);
}

void IpcReplyFn::operator()(const IpcJson& result) const {
  if (this->server_)
    this->server_->queue_response(this->client_id_, this->request_id_, result);
}

void IpcReplyFn::error(std::string message) const {
  if (this->server_)
    this->server_
      ->queue_error(this->client_id_, this->request_id_, std::move(message));
}

} // namespace ura
