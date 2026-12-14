#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>
#include <quickjs.h>
#include "script/host.hpp"

namespace ura::script {

// JS timer record shared by the raw bindings and the engine.
struct Timer {
  JSValue callback = JS_UNDEFINED;
  int64_t deadline_ns = 0;
  int64_t interval_ns = 0;
  bool repeat = false;
};

// The subset of engine state exposed to the native JS bindings. Contexts
// created by the engine carry a pointer to this struct as their opaque value.
struct RawBridge {
  ScriptHost* host = nullptr;
  std::vector<std::string>* command_names = nullptr;
  std::map<std::string, int, std::less<>>* subscriptions = nullptr;
  std::map<int64_t, Timer>* timers = nullptr;
  int64_t* next_timer_id = nullptr;
  // nullopt marks an explicitly unset variable; absent keys defer to getenv.
  std::unordered_map<std::string, std::optional<std::string>>* env_overlay =
    nullptr;
  std::function<void()> on_timers_changed;
};

void install_raw_api(JSContext* ctx);
void install_timers(JSContext* ctx);

void clear_timers(JSContext* ctx, std::map<int64_t, Timer>& timers);
int64_t next_timer_deadline(const std::map<int64_t, Timer>& timers);

} // namespace ura::script
