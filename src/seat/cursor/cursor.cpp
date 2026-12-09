#include "seat/cursor.hpp"
#include <wayland-server-protocol.h>
#include <chrono>
#include "util/keybinding.hpp"
#include "view/client.hpp"
#include "view/view.hpp"
#include "core/runtime.hpp"
#include "core/runtime_state.hpp"
#include "seat/seat_state.hpp"
#include "view/scene_state.hpp"
#include "core/lua_state.hpp"
#include "wayland_state.hpp"
#include "internal/wlr_headers.hpp"
#include "core/callback.hpp"
#include "seat/seat.hpp"
#include "core/lua.hpp"

namespace ura {

void UraCursor::init() {
  auto cursor = wlr_cursor_create();
  wlr_cursor_attach_output_layout(cursor, wayland_state().output_layout);
  auto cursor_mgr = wlr_xcursor_manager_create(NULL, 24);
  this->cursor = cursor;
  this->cursor_mgr = cursor_mgr;
  // register callbacks
  runtime_state().runtime->register_callback(
    &this->cursor->events.motion,
    on_cursor_motion,
    this
  );
  runtime_state().runtime->register_callback(
    &this->cursor->events.motion_absolute,
    on_cursor_motion_absolute,
    this
  );
  runtime_state().runtime->register_callback(
    &this->cursor->events.button,
    on_cursor_button,
    this
  );
  runtime_state().runtime->register_callback(
    &this->cursor->events.axis,
    on_cursor_axis,
    this
  );
  runtime_state().runtime->register_callback(
    &this->cursor->events.frame,
    on_cursor_frame,
    this
  );
  seat_state().cursor_shape_manager =
    wlr_cursor_shape_manager_v1_create(wayland_state().display, 1);
  runtime_state().runtime->register_callback(
    &seat_state().cursor_shape_manager->events.request_set_shape,
    on_cursor_request_set_shape,
    this
  );
}

void UraCursor::relative_move(wlr_pointer_motion_event* event) {
  wlr_cursor_move(
    this->cursor,
    &event->pointer->base,
    event->delta_x,
    event->delta_y
  );
  this->process_motion(
    event->time_msec,
    event->delta_x,
    event->delta_y,
    event->unaccel_dx,
    event->unaccel_dy
  );

  seat_state().seat->notify_idle_activity();
}

void UraCursor::absolute_move(wlr_pointer_motion_absolute_event* event) {
  seat_state().seat->notify_idle_activity();
  wlr_cursor_warp_absolute(
    this->cursor,
    &event->pointer->base,
    event->x,
    event->y
  );
  double lx, ly;
  wlr_cursor_absolute_to_layout_coords(
    this->cursor,
    &event->pointer->base,
    event->x,
    event->y,
    &lx,
    &ly
  );
  auto dx = lx - this->cursor->x;
  auto dy = ly - this->cursor->y;
  this->process_motion(event->time_msec, dx, dy, dx, dy);
}

void UraCursor::set_xcursor(std::string name) {
  if (name.contains("resize")) {
    name = "left_ptr";
  }
  bool was_visible = this->visible;
  wlr_cursor_set_xcursor(this->cursor, this->cursor_mgr, name.data());
  this->xcursor_name = name;
  this->visible = true;
  this->idle_hidden = false;
  if (!was_visible)
    scene_state().view->schedule_frames();
}

void UraCursor::set_visible(bool flag, bool from_idle) {
  if (!flag && from_idle) {
    // swayidle's timeout command is asynchronous. If the user moved the
    // pointer while the hide command was starting, a stale hide must not
    // override the activity that already made the cursor visible again.
    auto now = std::chrono::steady_clock::now();
    if (now - this->last_activity < std::chrono::seconds(1))
      return;
    this->idle_hidden = true;
  } else if (flag) {
    this->idle_hidden = false;
    this->set_xcursor(this->xcursor_name);
  } else {
    this->idle_hidden = false;
  }

  if (!flag)
    wlr_cursor_unset_image(this->cursor);
  this->visible = flag;
  scene_state().view->schedule_frames();
}

void UraCursor::notify_activity() {
  this->last_activity = std::chrono::steady_clock::now();
  if (this->idle_hidden)
    this->set_visible(true);
}

// internal method

void UraCursor::process_motion(
  uint32_t time_msec,
  double dx,
  double dy,
  double dx_unaccel,
  double dy_unaccel
) {
  auto seat = seat_state().seat->seat;

  // get foreground surface
  auto client = scene_state().view->foreground_client();
  auto surface = client ? client.value().surface : nullptr;

  // send enter if move to another surface
  if (surface != seat_state().seat->seat->pointer_state.focused_surface) {
    if (!surface) {
      wlr_seat_pointer_notify_clear_focus(seat);
      seat_state().seat->cursor->set_xcursor("left_ptr");
    } else
      wlr_seat_pointer_notify_enter(
        seat,
        surface,
        client->sx.value(),
        client->sy.value()
      );
  }

  if (surface) {
    wlr_seat_pointer_notify_motion(
      seat,
      time_msec,
      client->sx.value(),
      client->sy.value()
    );

    wlr_relative_pointer_manager_v1_send_relative_motion(
      seat_state().relative_pointer_manager,
      seat_state().seat->seat,
      static_cast<uint64_t>(time_msec) * 1000,
      dx,
      dy,
      dx_unaccel,
      dy_unaccel
    );
  }

  if (surface == seat_state().seat->seat->keyboard_state.focused_surface)
    return;

  auto focus_follow_mouse =
    lua_state().lua->get_option<bool>("focus_follow_mouse").value_or(true);

  // focus if move to another surface
  if (focus_follow_mouse) {
    auto callback = [=]() {
      auto client = scene_state().view->foreground_client();
      auto surface = client ? client.value().surface : nullptr;
      if (surface == seat_state().seat->seat->keyboard_state.focused_surface)
        return;
      if (!surface) {
        if (
          lua_state().lua->get_option<bool>("unfocus_on_leave").value_or(false)
        )
          seat_state().seat->unfocus();
      } else {
        seat_state().seat->focus(client.value());
      }
    };

    auto delay =
      lua_state().lua->get_option<int64_t>("focus_delay").value_or(5);
    if (delay <= 0) {
      callback();
    } else {
      static auto timer = -1;
      runtime_state().dispatcher->clear_timer(timer);
      timer = runtime_state().dispatcher->set_timeout(
        [=]() {
          // the timeout removes itself from the dispatcher when it fires,
          // leaving `timer` with a stale fd; reset it so the next
          // clear_timer() can't accidentally kill an unrelated timer
          // that recycled the same fd number (e.g. a window animation)
          timer = -1;
          callback();
        },
        std::chrono::milliseconds(delay)
      );
    }
  }
}

void UraCursor::process_button(wlr_pointer_button_event* event) {
  if (seat_state().seat->locked)
    return;

  auto modifiers = seat_state().seat->get_modifiers();
  auto id = util::construct_keybinding_id(
    modifiers,
    util::UraKeybindingDeviceType::Mouse | event->button
  );

  auto args = flexible::create_table();
  args.set("id", id);
  args.set(
    "state",
    event->state == WL_POINTER_BUTTON_STATE_PRESSED ? "pressed" : "released"
  );

  auto results =
    lua_state().lua->emit_hook<std::vector<bool>>("mouse-key", args);
  if (
    results
    && std::find(results->begin(), results->end(), false) != results->end()
  )
    return;

  if (event->state == WL_POINTER_BUTTON_STATE_PRESSED) {
    if (lua_state().lua->emit_keybinding(id))
      return;
  } else if (event->state == WL_POINTER_BUTTON_STATE_RELEASED) {
    // ignore release event
    if (lua_state().lua->contains_keybinding(id))
      return;
  }

  // notify focused client with button pressed event
  wlr_seat_pointer_notify_button(
    seat_state().seat->seat,
    event->time_msec,
    event->button,
    event->state
  );

  // focus pressed toplevel if focus_follow_mouse is not enabled
  auto focus_follow_mouse =
    lua_state().lua->get_option<bool>("focus_follow_mouse").value_or(true);
  // only works when focus_follow_mouse is disabled
  if (!focus_follow_mouse && event->state == WL_POINTER_BUTTON_STATE_PRESSED) {
    auto client = scene_state().view->foreground_client();
    // unfocus if there's no surface under cursor
    if ((!client || !client.value().surface)) {
      seat_state().seat->unfocus();
    } else {
      // focus the client under cursor
      seat_state().seat->focus(client.value());
    }
  }

  seat_state().seat->notify_idle_activity();
}

void UraCursor::destroy() {
  if (runtime_state().runtime)
    runtime_state().runtime->remove(this);
  wlr_xcursor_manager_destroy(this->cursor_mgr);
  wlr_cursor_destroy(this->cursor);
}

std::pair<double, double> UraCursor::position() {
  return { this->cursor->x, this->cursor->y };
}

void UraCursor::set_theme(std::string theme, int size) {
  wlr_xcursor_manager_destroy(this->cursor_mgr);
  this->cursor_mgr =
    wlr_xcursor_manager_create(theme.empty() ? "default" : theme.data(), size);
  if (this->visible)
    this->set_visible(false);
}

void UraCursor::attach_device(wlr_input_device* device) {
  wlr_cursor_attach_input_device(this->cursor, device);
}

void UraCursor::process_axis(wlr_pointer_axis_event* event) {
  if (seat_state().seat->locked)
    return;

  uint32_t keycode = 0;
  if (event->orientation == WL_POINTER_AXIS_VERTICAL_SCROLL) {
    if (event->delta < 0) {
      keycode = util::UraKeyCodeExtra::WheelUp;
    } else if (event->delta > 0) {
      keycode = util::UraKeyCodeExtra::WheelDown;
    }
  } else if (event->orientation == WL_POINTER_AXIS_HORIZONTAL_SCROLL) {
    if (event->delta < 0) {
      keycode = util::UraKeyCodeExtra::WheelLeft;
    } else if (event->delta > 0) {
      keycode = util::UraKeyCodeExtra::WheelRight;
    }
  }

  if (keycode != 0) {
    auto modifiers = seat_state().seat->get_modifiers();
    auto id = util::construct_keybinding_id(
      modifiers,
      util::UraKeybindingDeviceType::Mouse | keycode
    );

    auto args = flexible::create_table();
    args.set("id", id);
    auto results =
      lua_state().lua->emit_hook<std::vector<bool>>("mouse-axis", args);
    if (
      results
      && std::find(results->begin(), results->end(), false) != results->end()
    )
      return;

    if (lua_state().lua->emit_keybinding(id)) {
      return;
    }
  }

  wlr_seat_pointer_notify_axis(
    seat_state().seat->seat,
    event->time_msec,
    event->orientation,
    event->delta,
    event->delta_discrete,
    event->source,
    event->relative_direction
  );
  seat_state().seat->notify_idle_activity();
} // namespace ura

std::string UraCursor::get_theme() {
  return this->cursor_mgr->name ? this->cursor_mgr->name : "";
}

int UraCursor::get_size() {
  return this->cursor_mgr->size;
}
} // namespace ura
