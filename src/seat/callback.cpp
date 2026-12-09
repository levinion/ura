#include "seat/seat.hpp"
#include "seat/seat_state.hpp"
#include "internal/wlr_headers.hpp"

namespace ura {
void on_new_input(wl_listener* listener, void* data) {
  auto device = static_cast<wlr_input_device*>(data);
  seat_state().seat->attach_new_input(device);
}

} // namespace ura
