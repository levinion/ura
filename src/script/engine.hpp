#pragma once

#include <chrono>
#include <cstdint>
#include <filesystem>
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

  bool has_event_subscribers(std::string_view event) const;

  hierro::StatusOr<std::string> eval(
    std::string_view code,
    std::chrono::milliseconds timeout = std::chrono::milliseconds(2000)
  );
  void emit_event(std::string_view event, const glz::generic& data);
  hierro::StatusOr<glz::generic>
  run_command(std::string_view name, const glz::generic& args = {});

  hierro::Status load_extension_file(std::string path);
  hierro::Status discover_extensions(const std::vector<std::string>& dirs = {});
  bool has_extensions() const;
  hierro::Status reload();

  void tick_timers();

  ScriptStatus status() const;

private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

} // namespace ura
