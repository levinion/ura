#include "core/callback.hpp"
#include "core/runtime_state.hpp"
#include "seat/seat_state.hpp"
#include "core/runtime.hpp"
#include "seat/pointer.hpp"
#include "seat/seat.hpp"
#include "internal/wlr_headers.hpp"

namespace ura {

// TODO: impl pointer constraints protocol
void on_pointer_constraints_new_constraint(wl_listener* listener, void* data) {
  auto constraint = static_cast<wlr_pointer_constraint_v1*>(data);
  runtime_state().runtime->register_callback(
    &constraint->events.set_region,
    on_pointer_constraints_constraint_set_region,
    constraint
  );
  runtime_state().runtime->register_callback(
    &constraint->events.destroy,
    on_pointer_constraints_constraint_destroy,
    constraint
  );
}

// TODO: impl pointer_constraint
void on_pointer_constraints_constraint_set_region(
  wl_listener* listener,
  void* data
) {}

void on_pointer_constraints_constraint_destroy(
  wl_listener* listener,
  void* data
) {
  auto constraint =
    runtime_state().runtime->fetch<wlr_pointer_constraint_v1*>(listener);
  runtime_state().runtime->remove(constraint);
}

void on_new_virtual_pointer(wl_listener* listener, void* data) {
  auto event = static_cast<wlr_virtual_pointer_v1_new_pointer_event*>(data);
  auto virtual_pointer = event->new_pointer;
  auto device = &virtual_pointer->pointer.base;
  auto pointer = new UraPointer {};
  pointer->virt = true;
  pointer->init(device);
  seat_state().seat->pointers.push_back(pointer);
  seat_state().seat->cursor->attach_device(device);
}
} // namespace ura
