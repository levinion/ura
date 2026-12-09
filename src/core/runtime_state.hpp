#pragma once

#include <memory>

#include "core/dispatcher.hpp"
#include "core/log.hpp"
#include "core/runtime.hpp"
#include "core/world_context.hpp"

namespace ura {

struct RuntimeState {
  std::unique_ptr<UraLogger> logger;
  std::unique_ptr<UraRuntime> runtime;
  std::unique_ptr<UraDispatcher<128>> dispatcher;
  bool quit = false;

  void terminate() {
    this->quit = true;
    if (this->dispatcher)
      this->dispatcher->wakeup();
  }
};

inline RuntimeState& runtime_state() {
  return resource<RuntimeState>();
}

} // namespace ura
