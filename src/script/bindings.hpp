#pragma once

#include <atomic>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>
#include <quickjs.h>
#include "script/commands.hpp"
#include "script/snapshot.hpp"

namespace ura {
namespace script {

// JS timer record shared by the raw bindings and the engine worker.
struct Timer {
  JSValue callback = JS_UNDEFINED;
  int64_t deadline_ns = 0;
  int64_t interval_ns = 0;
  bool repeat = false;
};

// The subset of engine state exposed to the native JS bindings. Contexts
// created by the engine carry a pointer to this struct as their opaque value.
struct RawBridge {
  std::mutex* command_mutex = nullptr;
  std::vector<CompositorCommand>* commands = nullptr;
  int* command_fd = nullptr;
  std::mutex* state_mutex = nullptr;
  std::vector<std::string>* command_names = nullptr;
  std::atomic<std::shared_ptr<const WorldSnapshot>>* snapshot = nullptr;
  std::mutex* subscription_mutex = nullptr;
  std::map<std::string, int, std::less<>>* subscriptions = nullptr;
  std::map<int64_t, Timer>* timers = nullptr;
  int64_t* next_timer_id = nullptr;
  // nullopt marks an explicitly unset variable; absent keys defer to getenv.
  std::unordered_map<std::string, std::optional<std::string>>* env_overlay =
    nullptr;
};

void install_raw_api(JSContext* ctx);
void install_timers(JSContext* ctx);

void clear_timers(JSContext* ctx, std::map<int64_t, Timer>& timers);
int64_t next_timer_deadline(const std::map<int64_t, Timer>& timers);

} // namespace script
} // namespace ura
