#include "core/ipc_client.hpp"
#include <cerrno>
#include <cstring>
#include <poll.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#include <glaze/json/generic.hpp>

namespace ura {

namespace {

  struct ipc_json_opts: glz::opts {
    bool validate_trailing_whitespace = true;
  };

  bool parse_json(std::string_view input, IpcJson& value) {
    return !glz::read<ipc_json_opts {}>(value, input);
  }

  std::string stringify_json(const IpcJson& value) {
    std::string result;
    if (glz::write_json(value, result))
      return {};
    return result;
  }

  constexpr std::size_t max_line_size = 1024 * 1024;

  std::optional<uint64_t> json_id(const IpcJson& value) {
    if (value.is_number()) {
      auto id = value.get<double>();
      if (id >= 0)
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

} // namespace

IpcClient::~IpcClient() {
  this->close();
}

IpcClient::IpcClient(IpcClient&& other) noexcept :
  fd_(other.fd_),
  timeout_ms_(other.timeout_ms_),
  next_id_(other.next_id_),
  buffer_(std::move(other.buffer_)),
  pending_events_(std::move(other.pending_events_)) {
  other.fd_ = -1;
}

IpcClient& IpcClient::operator=(IpcClient&& other) noexcept {
  if (this != &other) {
    this->close();
    this->fd_ = other.fd_;
    this->timeout_ms_ = other.timeout_ms_;
    this->next_id_ = other.next_id_;
    this->buffer_ = std::move(other.buffer_);
    this->pending_events_ = std::move(other.pending_events_);
    other.fd_ = -1;
  }
  return *this;
}

hierro::StatusOr<IpcClient> IpcClient::connect(std::string_view socket_path) {
  if (socket_path.empty())
    return hierro::InvalidArgument("IPC socket path is empty");

  sockaddr_un address {};
  address.sun_family = AF_UNIX;
  if (socket_path.size() >= sizeof(address.sun_path))
    return hierro::InvalidArgument("IPC socket path is too long");
  std::memcpy(address.sun_path, socket_path.data(), socket_path.size());
  address.sun_path[socket_path.size()] = '\0';

  int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
  if (fd == -1)
    return hierro::IoError(
      std::string("failed to create IPC client socket: ") + std::strerror(errno)
    );

  if (
    ::connect(fd, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == -1
  ) {
    if (errno != EINPROGRESS) {
      auto error =
        std::string("failed to connect IPC socket: ") + std::strerror(errno);
      ::close(fd);
      return hierro::IoError(std::move(error));
    }

    pollfd pfd { fd, POLLOUT, 0 };
    if (::poll(&pfd, 1, 5000) <= 0) {
      ::close(fd);
      return hierro::IoError("timed out connecting to IPC socket");
    }
    int error = 0;
    socklen_t length = sizeof(error);
    if (
      ::getsockopt(fd, SOL_SOCKET, SO_ERROR, &error, &length) == -1 || error
    ) {
      ::close(fd);
      return hierro::IoError(
        std::string("failed to connect IPC socket: ") + std::strerror(error)
      );
    }
  }

  IpcClient client;
  client.fd_ = fd;
  return client;
}

hierro::StatusOr<IpcClient> IpcClient::connect() {
  return IpcClient::connect(resolve_ipc_socket_path(""));
}

void IpcClient::close() {
  if (this->fd_ != -1) {
    ::close(this->fd_);
    this->fd_ = -1;
  }
  this->buffer_.clear();
  this->pending_events_.clear();
}

void IpcClient::set_timeout(int timeout_ms) {
  this->timeout_ms_ = timeout_ms;
}

hierro::Status IpcClient::send_all(std::string_view data) {
  std::size_t sent = 0;
  while (sent < data.size()) {
    auto n =
      ::send(this->fd_, data.data() + sent, data.size() - sent, MSG_NOSIGNAL);
    if (n > 0) {
      sent += static_cast<std::size_t>(n);
      continue;
    }
    if (n == -1 && errno == EINTR)
      continue;
    if (n == -1 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
      pollfd pfd { this->fd_, POLLOUT, 0 };
      if (::poll(&pfd, 1, this->timeout_ms_) <= 0)
        return hierro::IoError("timed out writing IPC request");
      continue;
    }
    return hierro::IoError(
      std::string("failed to write IPC request: ") + std::strerror(errno)
    );
  }
  return hierro::Ok();
}

hierro::StatusOr<std::string> IpcClient::read_line() {
  while (true) {
    if (auto newline = this->buffer_.find('\n'); newline != std::string::npos) {
      auto line = this->buffer_.substr(0, newline);
      this->buffer_.erase(0, newline + 1);
      if (!line.empty() && line.back() == '\r')
        line.pop_back();
      return line;
    }

    if (this->buffer_.size() > max_line_size)
      return hierro::IoError("IPC response line too large");

    pollfd pfd { this->fd_, POLLIN, 0 };
    if (::poll(&pfd, 1, this->timeout_ms_) <= 0)
      return hierro::IoError("timed out waiting for IPC response");

    char chunk[8192];
    auto n = ::recv(this->fd_, chunk, sizeof(chunk), 0);
    if (n > 0) {
      this->buffer_.append(chunk, static_cast<std::size_t>(n));
      continue;
    }
    if (n == 0)
      return hierro::IoError("IPC connection closed");
    if (errno == EINTR)
      continue;
    if (errno == EAGAIN || errno == EWOULDBLOCK)
      continue;
    return hierro::IoError(
      std::string("failed to read IPC response: ") + std::strerror(errno)
    );
  }
}

hierro::StatusOr<IpcJson>
IpcClient::call(std::string_view method, const IpcJson& params) {
  if (this->fd_ == -1)
    return hierro::NotInitialized("IPC client is not connected");

  auto id = this->next_id_++;
  IpcJson request;
  request["id"] = id;
  request["method"] = std::string(method);
  request["params"] = params;

  auto line = stringify_json(request);
  if (line.empty())
    return hierro::Internal("failed to serialize IPC request");
  line.push_back('\n');
  if (auto status = this->send_all(line); !status)
    return std::unexpected(status.error());

  while (true) {
    auto response_line = this->read_line();
    if (!response_line)
      return std::unexpected(response_line.error());

    IpcJson response;
    if (!parse_json(*response_line, response))
      return hierro::IoError("invalid JSON from IPC server");

    if (const auto* event = object_member(response, "event")) {
      (void)event;
      this->pending_events_.push_back(std::move(response));
      continue;
    }

    const auto* response_id = object_member(response, "id");
    if (!response_id)
      return hierro::IoError("IPC response is missing id");
    auto value = json_id(*response_id);
    if (!value || *value != id) {
      this->pending_events_.push_back(std::move(response));
      continue;
    }

    const auto* ok = object_member(response, "ok");
    if (!ok || !ok->is_boolean())
      return hierro::IoError("IPC response is missing ok");
    if (!ok->get<bool>()) {
      const auto* error = object_member(response, "error");
      return hierro::Internal(
        error && error->is_string() ? error->get<std::string>()
                                    : std::string("IPC request failed")
      );
    }

    if (const auto* result = object_member(response, "result"))
      return *result;
    return IpcJson {};
  }
}

hierro::StatusOr<IpcJson> IpcClient::read_event() {
  if (!this->pending_events_.empty()) {
    auto event = std::move(this->pending_events_.front());
    this->pending_events_.pop_front();
    return event;
  }
  if (this->fd_ == -1)
    return hierro::NotInitialized("IPC client is not connected");

  auto line = this->read_line();
  if (!line)
    return std::unexpected(line.error());

  IpcJson event;
  if (!parse_json(*line, event))
    return hierro::IoError("invalid JSON from IPC server");
  if (!object_member(event, "event"))
    return hierro::IoError("IPC message is not an event");
  return event;
}

} // namespace ura
