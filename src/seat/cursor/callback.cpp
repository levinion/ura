#include "seat/seat_state.hpp"
#include "core/callback.hpp"
#include "seat/cursor.hpp"
#include "seat/seat.hpp"
#include "internal/wlr_headers.hpp"

namespace ura {

// callback when cursor moves
void on_cursor_motion(wl_listener* listener, void* data) {
  auto event = static_cast<wlr_pointer_motion_event*>(data);
  seat_state().seat->cursor->relative_move(event);
}

// callback on cursor moves absolutely
void on_cursor_motion_absolute(wl_listener* listener, void* data) {
  auto event = static_cast<wlr_pointer_motion_absolute_event*>(data);
  seat_state().seat->cursor->absolute_move(event);
}

// this sends the click/press event
void on_cursor_button(wl_listener* listener, void* data) {
  auto event = static_cast<wlr_pointer_button_event*>(data);
  seat_state().seat->cursor->process_button(event);
}

// cursor scroll event
void on_cursor_axis(wl_listener* listener, void* data) {
  auto event = static_cast<wlr_pointer_axis_event*>(data);
  seat_state().seat->cursor->process_axis(event);
}

void on_cursor_frame(wl_listener* listener, void* data) {
  wlr_seat_pointer_notify_frame(seat_state().seat->seat);
}

// prefer using cursor_shape_v1 to set cursor, this only used to hide or show the cursor
void on_seat_request_cursor(wl_listener* listener, void* data) {
  auto event = static_cast<wlr_seat_pointer_request_set_cursor_event*>(data);
  auto focused_client = seat_state().seat->seat->pointer_state.focused_client;
  if (focused_client == event->seat_client) {
    if (event->surface)
      seat_state().seat->cursor->set_xcursor("left_ptr");
    else
      seat_state().seat->cursor->set_visible(false);
  }
}

void on_seat_request_set_selection(wl_listener* listener, void* data) {
  auto event = static_cast<wlr_seat_request_set_selection_event*>(data);
  wlr_seat_set_selection(seat_state().seat->seat, event->source, event->serial);
}

void on_seat_request_set_primary_selection(wl_listener* listener, void* data) {
  auto event = static_cast<wlr_seat_request_set_primary_selection_event*>(data);
  wlr_seat_set_primary_selection(
    seat_state().seat->seat,
    event->source,
    event->serial
  );
}

void on_seat_request_start_drag(wl_listener* listener, void* data) {
  auto event = static_cast<wlr_seat_request_start_drag_event*>(data);
  if (
    wlr_seat_validate_pointer_grab_serial(
      seat_state().seat->seat,
      event->origin,
      event->serial
    )
  )
    wlr_seat_start_pointer_drag(
      seat_state().seat->seat,
      event->drag,
      event->serial
    );
  else
    wlr_data_source_destroy(event->drag->source);
}

void on_seat_start_drag(wl_listener* listener, void* data) {}

void on_cursor_request_set_shape(wl_listener* listener, void* data) {
  auto event =
    static_cast<wlr_cursor_shape_manager_v1_request_set_shape_event*>(data);
  auto focused_client = seat_state().seat->seat->pointer_state.focused_client;
  if (focused_client == event->seat_client) {
    auto cursor_shape_name = wlr_cursor_shape_v1_name(event->shape);
    seat_state().seat->cursor->set_xcursor(cursor_shape_name);
  }
}
} // namespace ura
