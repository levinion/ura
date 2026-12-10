#pragma once

#include <cstdint>
#include <deque>
#include <string>
#include <string_view>

#include <glaze/json/generic_fwd.hpp>
#include <hierro/core/status.hpp>

#include "core/ipc.hpp"

namespace ura {

class IpcClient {
public:
  IpcClient() = default;
  ~IpcClient();

  IpcClient(IpcClient&& other) noexcept;
  IpcClient& operator=(IpcClient&& other) noexcept;
  IpcClient(const IpcClient&) = delete;
  IpcClient& operator=(const IpcClient&) = delete;

  static hierro::StatusOr<IpcClient> connect(std::string_view socket_path);
  static hierro::StatusOr<IpcClient> connect();

  bool connected() const {
    return this->fd_ != -1;
  }

  int fd() const {
    return this->fd_;
  }

  void close();
  void set_timeout(int timeout_ms);

  hierro::StatusOr<IpcJson> call(
    std::string_view method,
    const IpcJson& params = {}
  );
  hierro::StatusOr<IpcJson> read_event();

private:
  hierro::StatusOr<std::string> read_line();
  hierro::Status send_all(std::string_view data);

  int fd_ = -1;
  int timeout_ms_ = 5000;
  uint64_t next_id_ = 1;
  std::string buffer_;
  std::deque<IpcJson> pending_events_;
};

} // namespace ura
