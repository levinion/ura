#include "core/ipc.hpp"
#include "core/ipc_client.hpp"

#include <atomic>
#include <glaze/json/generic.hpp>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <iostream>
#include <poll.h>
#include <string>
#include <string_view>
#include <sys/socket.h>
#include <sys/un.h>
#include <thread>
#include <unistd.h>

namespace {

using ura::IpcClient;
using ura::IpcJson;
using ura::IpcReplyFn;
using ura::IpcServer;

std::string socket_path(std::string_view name) {
  return "/tmp/ura-ipc-test-" + std::to_string(getpid()) + "-"
    + std::string(name) + ".sock";
}

class Driver {
public:
  explicit Driver(IpcServer& server) :
    thread_([this, &server] {
      while (!this->stop_.load()) {
        server.poll_once(5);
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
      }
    }) {}

  ~Driver() {
    this->stop_.store(true);
    this->thread_.join();
  }

private:
  std::atomic<bool> stop_ { false };
  std::thread thread_;
};

int raw_connect(std::string_view path) {
  int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
  if (fd == -1)
    return -1;

  sockaddr_un address {};
  address.sun_family = AF_UNIX;
  std::memcpy(address.sun_path, path.data(), path.size());
  address.sun_path[path.size()] = '\0';
  if (
    connect(fd, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == -1
  ) {
    close(fd);
    return -1;
  }
  return fd;
}

std::string raw_read_line(int fd, int timeout_ms) {
  std::string result;
  while (true) {
    pollfd pfd { fd, POLLIN, 0 };
    if (poll(&pfd, 1, timeout_ms) <= 0)
      return {};
    char buffer[1024];
    auto n = read(fd, buffer, sizeof(buffer));
    if (n <= 0)
      return {};
    result.append(buffer, static_cast<std::size_t>(n));
    if (auto newline = result.find('\n'); newline != std::string::npos) {
      result.resize(newline);
      return result;
    }
  }
}

void register_base_methods(IpcServer& server) {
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
}

bool test_ping_methods() {
  auto path = socket_path("basic");
  IpcServer server;
  if (!server.listen(path))
    return false;
  register_base_methods(server);
  Driver driver(server);

  auto client = IpcClient::connect(path);
  if (!client)
    return false;

  auto ping = client->call("ping");
  if (!ping || !ping->is_object())
    return false;
  if (
    !(*ping)["pong"].is_boolean() || !(*ping)["pong"].get<bool>()
    || !(*ping)["version"].is_string()
    || (*ping)["version"].get<std::string>() != URA_PROJECT_VERSION
  )
    return false;

  auto methods = client->call("methods");
  if (!methods || !methods->is_array())
    return false;
  auto names = methods->get<IpcJson::array_t>();
  bool has_ping = false;
  bool has_methods = false;
  for (auto& name : names) {
    if (!name.is_string())
      return false;
    has_ping = has_ping || name.get<std::string>() == "ping";
    has_methods = has_methods || name.get<std::string>() == "methods";
  }
  return has_ping && has_methods;
}

bool test_unknown_method() {
  auto path = socket_path("unknown");
  IpcServer server;
  if (!server.listen(path))
    return false;
  register_base_methods(server);
  Driver driver(server);

  auto client = IpcClient::connect(path);
  if (!client)
    return false;
  auto result = client->call("does.not.exist");
  return !result
    && result.error().message.find("unknown method") != std::string::npos;
}

bool test_malformed_json() {
  auto path = socket_path("malformed");
  IpcServer server;
  if (!server.listen(path))
    return false;
  register_base_methods(server);
  Driver driver(server);

  int raw = raw_connect(path);
  if (raw == -1)
    return false;
  constexpr std::string_view malformed = "{not valid json}\n";
  if (send(raw, malformed.data(), malformed.size(), MSG_NOSIGNAL) == -1) {
    close(raw);
    return false;
  }
  auto line = raw_read_line(raw, 2000);
  close(raw);
  if (line.empty())
    return false;
  IpcJson response;
  if (glz::read_json(response, line) || !response.is_object())
    return false;
  if (
    !response["ok"].is_boolean() || response["ok"].get<bool>()
    || !response["error"].is_string()
  )
    return false;

  auto client = IpcClient::connect(path);
  if (!client)
    return false;
  auto ping = client->call("ping");
  return ping && (*ping)["pong"].get<bool>();
}

bool test_async_reply() {
  auto path = socket_path("async");
  IpcServer server;
  if (!server.listen(path))
    return false;
  register_base_methods(server);
  server.register_async_method(
    "async.echo",
    [](const IpcJson& params, IpcReplyFn reply) {
      std::thread([params, reply = std::move(reply)]() mutable {
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        reply(IpcJson { { "echo", params } });
      }).detach();
    }
  );
  Driver driver(server);

  auto client = IpcClient::connect(path);
  if (!client)
    return false;
  auto result = client->call("async.echo", IpcJson { { "value", 42 } });
  return result && (*result)["echo"]["value"].get<double>() == 42.0;
}

bool test_events() {
  auto path = socket_path("events");
  IpcServer server;
  if (!server.listen(path))
    return false;
  register_base_methods(server);
  server.register_method("subscribe", [&server](const IpcJson& params) {
    std::vector<std::string> events;
    if (const auto* object = params.get_if<IpcJson::object_t>()) {
      if (auto it = object->find("events"); it != object->end()) {
        for (auto& event : it->second.get<IpcJson::array_t>())
          events.push_back(event.get<std::string>());
      }
    }
    if (events.empty())
      return hierro::StatusOr<IpcJson>(
        hierro::InvalidArgument("missing events")
      );
    server.subscribe(server.current_client_id(), events);
    IpcJson::array_t subscribed;
    for (auto& event : events) subscribed.emplace_back(std::move(event));
    return hierro::StatusOr<IpcJson>(IpcJson {
      { "subscribed", IpcJson(std::move(subscribed)) } });
  });
  Driver driver(server);

  auto subscribed = IpcClient::connect(path);
  auto wildcard = IpcClient::connect(path);
  auto plain = IpcClient::connect(path);
  if (!subscribed || !wildcard || !plain)
    return false;

  auto result = subscribed->call(
    "subscribe",
    IpcJson { { "events", IpcJson { "alpha" } } }
  );
  if (!result)
    return false;
  result =
    wildcard->call("subscribe", IpcJson { { "events", IpcJson { "*" } } });
  if (!result)
    return false;

  if (!plain->call("ping"))
    return false;

  server.publish_event("alpha", IpcJson { { "value", 1 } });

  auto alpha = subscribed->read_event();
  if (!alpha || (*alpha)["event"].get<std::string>() != "alpha")
    return false;
  auto star = wildcard->read_event();
  if (!star || (*star)["event"].get<std::string>() != "alpha")
    return false;

  plain->set_timeout(100);
  return !plain->read_event();
}

bool test_socket_path() {
  const char* old_socket = std::getenv("URA_SOCKET");
  const char* old_runtime = std::getenv("XDG_RUNTIME_DIR");
  std::string saved_socket = old_socket ? old_socket : "";
  std::string saved_runtime = old_runtime ? old_runtime : "";

  setenv("URA_SOCKET", "/tmp/explicit-ura.sock", 1);
  bool explicit_ok =
    ura::resolve_ipc_socket_path("wayland-9") == "/tmp/explicit-ura.sock";
  unsetenv("URA_SOCKET");
  setenv("XDG_RUNTIME_DIR", "/tmp/ura-runtime", 1);
  bool runtime_ok = ura::resolve_ipc_socket_path("wayland-9")
    == "/tmp/ura-runtime/ura-wayland-9.sock";
  unsetenv("XDG_RUNTIME_DIR");
  auto fallback = ura::resolve_ipc_socket_path("wayland-9");
  bool fallback_ok =
    fallback.starts_with("/tmp/ura-") && fallback.ends_with("-wayland-9.sock");

  if (saved_socket.empty())
    unsetenv("URA_SOCKET");
  else
    setenv("URA_SOCKET", saved_socket.c_str(), 1);
  if (saved_runtime.empty())
    unsetenv("XDG_RUNTIME_DIR");
  else
    setenv("XDG_RUNTIME_DIR", saved_runtime.c_str(), 1);
  return explicit_ok && runtime_ok && fallback_ok;
}

bool test_socket_cleanup() {
  auto path = socket_path("cleanup");
  {
    IpcServer server;
    if (!server.listen(path))
      return false;
    if (access(path.c_str(), F_OK) != 0)
      return false;
  }
  return access(path.c_str(), F_OK) != 0;
}

// A second server must not steal a path that a live process still serves, and
// the file it refuses to replace must stay intact. A socket file left behind
// by a dead process (ECONNREFUSED) is stale and may be replaced.
bool test_socket_already_live() {
  auto live_path = socket_path("live");
  ::unlink(live_path.c_str());
  {
    IpcServer first;
    if (!first.listen(live_path))
      return false;

    IpcServer second;
    if (second.listen(live_path)) {
      std::cerr << "second listen() unexpectedly succeeded\n";
      return false;
    }
    // The refusal must not have unlinked or rebound the live server's path.
    if (access(live_path.c_str(), F_OK) != 0) {
      std::cerr << "live socket path was removed by the refused listen\n";
      return false;
    }
    if (second.path() == live_path) {
      std::cerr << "refused server still claimed the path\n";
      return false;
    }

    // Clients must still reach the surviving server.
    auto client = IpcClient::connect(live_path.c_str());
    if (!client) {
      std::cerr << "client cannot reach the surviving server\n";
      return false;
    }
  }
  ::unlink(live_path.c_str());

  // Stale socket: bind one by hand, close the fd, leave the file behind.
  auto stale_path = socket_path("stale");
  ::unlink(stale_path.c_str());
  {
    sockaddr_un address {};
    address.sun_family = AF_UNIX;
    std::memcpy(address.sun_path, stale_path.data(), stale_path.size());
    int fd = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd == -1)
      return false;
    const bool bound =
      ::bind(fd, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == 0;
    ::close(fd);
    if (!bound)
      return false;
  }

  IpcServer replacement;
  const bool replaced = replacement.listen(stale_path).has_value();
  if (!replaced)
    std::cerr << "stale socket was not replaced\n";
  return replaced;
}

} // namespace

int main(int argc, char** argv) {
  if (argc != 2) {
    std::cerr << "Expected one test case name\n";
    return 2;
  }

  std::string_view name { argv[1] };
  bool passed = false;
  if (name == "ping-methods")
    passed = test_ping_methods();
  else if (name == "unknown-method")
    passed = test_unknown_method();
  else if (name == "malformed-json")
    passed = test_malformed_json();
  else if (name == "async-reply")
    passed = test_async_reply();
  else if (name == "events")
    passed = test_events();
  else if (name == "socket-path")
    passed = test_socket_path();
  else if (name == "socket-cleanup")
    passed = test_socket_cleanup();
  else if (name == "socket-already-live")
    passed = test_socket_already_live();
  else {
    std::cerr << "Unknown test case: " << name << '\n';
    return 2;
  }

  if (!passed) {
    std::cerr << "Test failed: " << name << '\n';
    return 1;
  }
  return 0;
}
