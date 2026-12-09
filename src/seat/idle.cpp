#include "core/callback.hpp"
#include "core/runtime_state.hpp"
#include "seat/seat_state.hpp"
#include "core/runtime.hpp"
#include "seat/seat.hpp"
#include "internal/wlr_headers.hpp"

namespace ura {

void on_new_idle_inhibitor(wl_listener* listener, void* data) {
  auto inhibitor = static_cast<wlr_idle_inhibitor_v1*>(data);
  runtime_state().runtime->register_callback(
    &inhibitor->events.destroy,
    on_idle_inhibitor_destroy,
    inhibitor
  );
  seat_state().seat->set_idle_inhibitor(true);
}

void on_idle_inhibitor_destroy(wl_listener* listener, void* data) {
  seat_state().seat->set_idle_inhibitor(false);
  auto inhibitor =
    runtime_state().runtime->fetch<wlr_idle_inhibitor_v1*>(listener);
  runtime_state().runtime->remove(inhibitor);
}
} // namespace ura
