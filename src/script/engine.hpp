#pragma once

#include <chrono>
#include <filesystem>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>
#include <hierro/core/status.hpp>
#include "script/commands.hpp"
#include "script/snapshot.hpp"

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
  ~ScriptEngine();

  ScriptEngine(const ScriptEngine&) = delete;
  ScriptEngine& operator=(const ScriptEngine&) = delete;

  void update_snapshot(std::shared_ptr<const WorldSnapshot> snapshot);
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

  void cancel_current();
  bool wait_until_idle(std::chrono::milliseconds timeout);

  int command_event_fd() const;
  std::vector<CompositorCommand> drain_commands();

  ScriptStatus status() const;

private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

} // namespace ura
