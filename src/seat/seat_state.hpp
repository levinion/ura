#pragma once

#include "core/world_context.hpp"
#include "seat/seat.hpp"

namespace ura {

inline SeatState& seat_state() {
  return resource<SeatState>();
}

} // namespace ura
