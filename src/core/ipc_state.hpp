#pragma once

#include "core/ipc.hpp"
#include "core/world_context.hpp"

namespace ura {

struct IpcState {
  ura_ipc* ipc = nullptr;
};

inline IpcState& ipc_state() {
  return resource<IpcState>();
}

} // namespace ura
