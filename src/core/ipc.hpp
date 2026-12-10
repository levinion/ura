#pragma once

#include "core/wlr.hpp"
#include "core/entity.hpp"
#include "ura-ipc-protocol.h"

namespace ura {

struct ura_ipc_request_event {
  struct wl_resource* resource;
  const char* script;
};

struct ura_ipc {
  struct wl_global* global;

  struct {
    struct wl_signal request;
    struct wl_signal destroy;
  } events;

  void* data;
};

ura_ipc* ura_ipc_create(wl_display* display);
void ura_ipc_destroy(ura_ipc* ipc);
void on_ura_ipc_request(
  hierro::World& world,
  struct ura_ipc_request_event* event
);
} // namespace ura

namespace ura {

struct IpcState {
  wlr::SignalGroup signals;
  ura_ipc* ipc = nullptr;
};

inline IpcState& ipc_state() {
  return application_world().resource<IpcState>();
}

} // namespace ura
