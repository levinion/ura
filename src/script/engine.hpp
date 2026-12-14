#pragma once

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>
#include <glaze/json/generic.hpp>
#include <hierro/core/status.hpp>
#include "script/host.hpp"

struct wl_event_loop;

namespace ura {

struct ScriptOptions {
  std::filesystem::path config_dir;
  std::filesystem::path packages_dir;
  std::vector<std::string> package_dirs;
  std::vector<std::string> extension_dirs;
  std::vector<std::string> system_package_dirs;
  std::chrono::milliseconds eval_timeout { 2000 };
  std::chrono::milliseconds event_timeout { 200 };
};

struct ScriptStatus {
  bool running = false;
  std::size_t active_extensions = 0;
  std::vector<std::string> commands;
  std::string last_error;
  std::size_t memory_usage = 0;
};

class ScriptEngine {
public:
  using EvalCallback = std::function<void(hierro::StatusOr<std::string>)>;

  ScriptEngine();
  explicit ScriptEngine(ScriptOptions options);
  ScriptEngine(
    ScriptHost* host,
    ScriptOptions options = {},
    wl_event_loop* event_loop = nullptr
  );
  ~ScriptEngine();

  ScriptEngine(const ScriptEngine&) = delete;
  ScriptEngine& operator=(const ScriptEngine&) = delete;

  void set_host(ScriptHost* host);
  void set_event_loop(wl_event_loop* event_loop);

  bool has_event_subscribers(std::string_view event) const;

  void eval_async(
    std::string code,
    EvalCallback callback,
    std::chrono::milliseconds timeout = std::chrono::milliseconds(2000)
  );
  void emit_event(std::string event, glz::generic data);
  void
  run_command_async(std::string name, glz::generic args, EvalCallback callback);

  hierro::Status load_extension_file(std::string path);
  hierro::Status discover_extensions(const std::vector<std::string>& dirs = {});
  bool has_extensions() const;
  hierro::Status reload();
  void reload_async(std::function<void(hierro::Status)> callback);

  void tick_timers();
  void tick_timers(int64_t now_ns);

  void cancel_current();
  bool wait_until_idle(std::chrono::milliseconds timeout);

  ScriptStatus status() const;

private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

} // namespace ura
