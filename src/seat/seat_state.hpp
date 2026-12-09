#pragma once

#include <memory>

#include "core/world_context.hpp"
#include "seat/seat.hpp"
#include "wlr_fwd.hpp"

namespace ura {

struct SeatState {
  std::unique_ptr<UraSeat> seat;
  wlr_cursor_shape_manager_v1* cursor_shape_manager = nullptr;
  wlr_text_input_manager_v3* text_input_manager = nullptr;
  wlr_input_method_manager_v2* input_method_manager = nullptr;
  wlr_virtual_keyboard_manager_v1* virtual_keyboard_manager = nullptr;
  wlr_keyboard_shortcuts_inhibit_manager_v1*
    keyboard_shortcuts_inhibit_manager = nullptr;
  wlr_relative_pointer_manager_v1* relative_pointer_manager = nullptr;
  wlr_pointer_constraints_v1* pointer_constraints = nullptr;
  wlr_tablet_manager_v2* tablet_manager = nullptr;
  wlr_virtual_pointer_manager_v1* virtual_pointer_manager = nullptr;
};

inline SeatState& seat_state() {
  return resource<SeatState>();
}

} // namespace ura
