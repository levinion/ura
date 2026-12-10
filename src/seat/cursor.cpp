#include "view/protocols.hpp"
#include "seat/cursor.hpp"
#include <wayland-server-protocol.h>
#include <chrono>
#include "util/keybinding.hpp"
#include "view/client.hpp"
#include "core/wlr.hpp"
#include "core/app.hpp"
#include "seat/seat.hpp"
#include "lua/lua.hpp"
#include "core/app.hpp"
#include "core/wlr_headers.hpp"
#include "render/plugin.hpp"
#include "view/client.hpp"
#include "view/layer_shell.hpp"
#include "view/toplevel.hpp"
#include "view/protocols.hpp"
#include "seat/seat.hpp"
#include "lua/lua.hpp"
#include "view/protocols.hpp"

namespace ura {

void on_cursor_motion(hierro::World& world, wlr_pointer_motion_event* event);
void on_cursor_motion_absolute(
  hierro::World& world,
  wlr_pointer_motion_absolute_event* event
);
void on_cursor_button(hierro::World& world, wlr_pointer_button_event* event);
void on_cursor_axis(hierro::World& world, wlr_pointer_axis_event* event);
void on_cursor_frame(hierro::World& world);
void on_seat_request_cursor(
  hierro::World& world,
  wlr_seat_pointer_request_set_cursor_event* event
);
void on_seat_request_set_selection(
  hierro::World& world,
  wlr_seat_request_set_selection_event* event
);
void on_cursor_request_set_shape(
  hierro::World& world,
  wlr_cursor_shape_manager_v1_request_set_shape_event* event
);
void on_seat_request_set_primary_selection(
  hierro::World& world,
  wlr_seat_request_set_primary_selection_event* event
);
void on_seat_request_start_drag(
  hierro::World& world,
  wlr_seat_request_start_drag_event* event
);
void on_seat_start_drag(hierro::World& world);

void CursorState::init() {
  auto cursor = wlr_cursor_create();
  wlr_cursor_attach_output_layout(
    cursor,
    this->world->resource<WaylandState>().output_layout
  );
  auto cursor_mgr = wlr_xcursor_manager_create(NULL, 24);
  this->cursor = cursor;
  this->cursor_mgr = cursor_mgr;
  // register callbacks
  auto& signals = this->signals;
  signals.connect<wlr_pointer_motion_event>(
    &this->cursor->events.motion,
    [world = this->world](wlr_pointer_motion_event* event) {
      on_cursor_motion(*world, event);
    }
  );
  signals.connect<wlr_pointer_motion_absolute_event>(
    &this->cursor->events.motion_absolute,
    [world = this->world](wlr_pointer_motion_absolute_event* event) {
      on_cursor_motion_absolute(*world, event);
    }
  );
  signals.connect<wlr_pointer_button_event>(
    &this->cursor->events.button,
    [world = this->world](wlr_pointer_button_event* event) {
      on_cursor_button(*world, event);
    }
  );
  signals.connect<wlr_pointer_axis_event>(
    &this->cursor->events.axis,
    [world = this->world](wlr_pointer_axis_event* event) {
      on_cursor_axis(*world, event);
    }
  );
  signals.connect(&this->cursor->events.frame, [world = this->world] {
    on_cursor_frame(*world);
  });
  this->world->resource<InputProtocolsState>().cursor_shape_manager =
    wlr_cursor_shape_manager_v1_create(
      this->world->resource<WaylandState>().display,
      1
    );
  signals.connect<wlr_cursor_shape_manager_v1_request_set_shape_event>(
    &this->world->resource<InputProtocolsState>()
       .cursor_shape_manager->events.request_set_shape,
    [world = this->world](
      wlr_cursor_shape_manager_v1_request_set_shape_event* event
    ) { on_cursor_request_set_shape(*world, event); }
  );
}

void CursorState::relative_move(wlr_pointer_motion_event* event) {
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

  this->world->resource<SeatState>().notify_idle_activity();
}

void CursorState::absolute_move(wlr_pointer_motion_absolute_event* event) {
  this->world->resource<SeatState>().notify_idle_activity();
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

void CursorState::set_xcursor(std::string name) {
  if (name.contains("resize")) {
    name = "left_ptr";
  }
  bool was_visible = this->visible;
  wlr_cursor_set_xcursor(this->cursor, this->cursor_mgr, name.data());
  this->xcursor_name = name;
  this->visible = true;
  this->idle_hidden = false;
  if (!was_visible)
    request_all_output_frames(*this->world, true);
}

void CursorState::set_visible(bool flag, bool from_idle) {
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
  request_all_output_frames(*this->world, true);
}

void CursorState::notify_activity() {
  this->last_activity = std::chrono::steady_clock::now();
  if (this->idle_hidden)
    this->set_visible(true);
}

// internal method

void CursorState::process_motion(
  uint32_t time_msec,
  double dx,
  double dy,
  double dx_unaccel,
  double dy_unaccel
) {
  auto seat = this->world->resource<SeatState>().seat;

  // get foreground surface
  auto client = Client::foreground(*this->world);
  auto surface = client ? client.value().surface : nullptr;

  // send enter if move to another surface
  if (
    surface
    != this->world->resource<SeatState>().seat->pointer_state.focused_surface
  ) {
    if (!surface) {
      wlr_seat_pointer_notify_clear_focus(seat);
      this->world->resource<CursorState>().set_xcursor("left_ptr");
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
      this->world->resource<InputProtocolsState>().relative_pointer_manager,
      this->world->resource<SeatState>().seat,
      static_cast<uint64_t>(time_msec) * 1000,
      dx,
      dy,
      dx_unaccel,
      dy_unaccel
    );
  }

  if (
    surface
    == this->world->resource<SeatState>().seat->keyboard_state.focused_surface
  )
    return;

  auto focus_follow_mouse = this->world->resource<LuaState>()
                              .lua->get_option<bool>("focus_follow_mouse")
                              .value_or(true);

  // focus if move to another surface
  if (focus_follow_mouse) {
    auto callback = [=]() {
      auto client = Client::foreground(*this->world);
      auto surface = client ? client.value().surface : nullptr;
      if (
        surface
        == this->world->resource<SeatState>()
             .seat->keyboard_state.focused_surface
      )
        return;
      if (!surface) {
        if (
          this->world->resource<LuaState>()
            .lua->get_option<bool>("unfocus_on_leave")
            .value_or(false)
        )
          this->world->resource<SeatState>().unfocus();
      } else {
        this->world->resource<SeatState>().focus(client.value());
      }
    };

    auto delay = this->world->resource<LuaState>()
                   .lua->get_option<int64_t>("focus_delay")
                   .value_or(5);
    if (delay <= 0) {
      callback();
    } else {
      static auto timer = -1;
      this->world->resource<RuntimeState>().dispatcher->clear_timer(timer);
      timer = this->world->resource<RuntimeState>().dispatcher->set_timeout(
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

void CursorState::process_button(wlr_pointer_button_event* event) {
  if (this->world->resource<SeatState>().locked)
    return;

  auto modifiers = this->world->resource<SeatState>().get_modifiers();
  auto id = util::construct_keybinding_id(
    modifiers,
    util::KeybindingDeviceType::Mouse | event->button
  );

  auto args = flexible::create_table();
  args.set("id", id);
  args.set(
    "state",
    event->state == WL_POINTER_BUTTON_STATE_PRESSED ? "pressed" : "released"
  );

  auto results = this->world->resource<LuaState>()
                   .lua->emit_hook<std::vector<bool>>("mouse-key", args);
  if (
    results
    && std::find(results->begin(), results->end(), false) != results->end()
  )
    return;

  if (event->state == WL_POINTER_BUTTON_STATE_PRESSED) {
    if (this->world->resource<LuaState>().lua->emit_keybinding(id))
      return;
  } else if (event->state == WL_POINTER_BUTTON_STATE_RELEASED) {
    // ignore release event
    if (this->world->resource<LuaState>().lua->contains_keybinding(id))
      return;
  }

  // notify focused client with button pressed event
  wlr_seat_pointer_notify_button(
    this->world->resource<SeatState>().seat,
    event->time_msec,
    event->button,
    event->state
  );

  // focus pressed toplevel if focus_follow_mouse is not enabled
  auto focus_follow_mouse = this->world->resource<LuaState>()
                              .lua->get_option<bool>("focus_follow_mouse")
                              .value_or(true);
  // only works when focus_follow_mouse is disabled
  if (!focus_follow_mouse && event->state == WL_POINTER_BUTTON_STATE_PRESSED) {
    auto client = Client::foreground(*this->world);
    // unfocus if there's no surface under cursor
    if ((!client || !client.value().surface)) {
      this->world->resource<SeatState>().unfocus();
    } else {
      // focus the client under cursor
      this->world->resource<SeatState>().focus(client.value());
    }
  }

  this->world->resource<SeatState>().notify_idle_activity();
}

void CursorState::destroy() {
  this->signals.clear();
  wlr_xcursor_manager_destroy(this->cursor_mgr);
  wlr_cursor_destroy(this->cursor);
}

std::pair<double, double> CursorState::position() {
  return { this->cursor->x, this->cursor->y };
}

void CursorState::set_theme(std::string theme, int size) {
  wlr_xcursor_manager_destroy(this->cursor_mgr);
  this->cursor_mgr =
    wlr_xcursor_manager_create(theme.empty() ? "default" : theme.data(), size);
  if (this->visible)
    this->set_visible(false);
}

void CursorState::attach_device(wlr_input_device* device) {
  wlr_cursor_attach_input_device(this->cursor, device);
}

void CursorState::process_axis(wlr_pointer_axis_event* event) {
  if (this->world->resource<SeatState>().locked)
    return;

  uint32_t keycode = 0;
  if (event->orientation == WL_POINTER_AXIS_VERTICAL_SCROLL) {
    if (event->delta < 0) {
      keycode = util::KeyCodeExtra::WheelUp;
    } else if (event->delta > 0) {
      keycode = util::KeyCodeExtra::WheelDown;
    }
  } else if (event->orientation == WL_POINTER_AXIS_HORIZONTAL_SCROLL) {
    if (event->delta < 0) {
      keycode = util::KeyCodeExtra::WheelLeft;
    } else if (event->delta > 0) {
      keycode = util::KeyCodeExtra::WheelRight;
    }
  }

  if (keycode != 0) {
    auto modifiers = this->world->resource<SeatState>().get_modifiers();
    auto id = util::construct_keybinding_id(
      modifiers,
      util::KeybindingDeviceType::Mouse | keycode
    );

    auto args = flexible::create_table();
    args.set("id", id);
    auto results = this->world->resource<LuaState>()
                     .lua->emit_hook<std::vector<bool>>("mouse-axis", args);
    if (
      results
      && std::find(results->begin(), results->end(), false) != results->end()
    )
      return;

    if (this->world->resource<LuaState>().lua->emit_keybinding(id)) {
      return;
    }
  }

  wlr_seat_pointer_notify_axis(
    this->world->resource<SeatState>().seat,
    event->time_msec,
    event->orientation,
    event->delta,
    event->delta_discrete,
    event->source,
    event->relative_direction
  );
  this->world->resource<SeatState>().notify_idle_activity();
} // namespace ura

std::string CursorState::get_theme() {
  return this->cursor_mgr->name ? this->cursor_mgr->name : "";
}

int CursorState::get_size() {
  return this->cursor_mgr->size;
}

namespace cursor {
  void attach_device(hierro::World& world, wlr_input_device* device) {
    world.resource<CursorState>().attach_device(device);
  }

  void set_xcursor(hierro::World& world, std::string name) {
    world.resource<CursorState>().set_xcursor(std::move(name));
  }

  void set_visible(hierro::World& world, bool flag, bool from_idle) {
    world.resource<CursorState>().set_visible(flag, from_idle);
  }

  void notify_activity(hierro::World& world) {
    world.resource<CursorState>().notify_activity();
  }

  void set_theme(hierro::World& world, std::string theme, int size) {
    world.resource<CursorState>().set_theme(std::move(theme), size);
  }

  std::string get_theme(hierro::World& world) {
    return world.resource<CursorState>().get_theme();
  }

  int get_size(hierro::World& world) {
    return world.resource<CursorState>().get_size();
  }

  std::pair<double, double> position(hierro::World& world) {
    return world.resource<CursorState>().position();
  }
} // namespace cursor

} // namespace ura

#include "seat/seat.hpp"
#include "view/protocols.hpp"
#include "seat/cursor.hpp"
#include "seat/seat.hpp"
#include "core/wlr_headers.hpp"
#include "view/protocols.hpp"

namespace ura {

// callback when cursor moves
void on_cursor_motion(hierro::World& world, wlr_pointer_motion_event* event) {
  world.resource<CursorState>().relative_move(event);
}

// callback on cursor moves absolutely
void on_cursor_motion_absolute(
  hierro::World& world,
  wlr_pointer_motion_absolute_event* event
) {
  world.resource<CursorState>().absolute_move(event);
}

// this sends the click/press event
void on_cursor_button(hierro::World& world, wlr_pointer_button_event* event) {
  world.resource<CursorState>().process_button(event);
}

// cursor scroll event
void on_cursor_axis(hierro::World& world, wlr_pointer_axis_event* event) {
  world.resource<CursorState>().process_axis(event);
}

void on_cursor_frame(hierro::World& world) {
  wlr_seat_pointer_notify_frame(world.resource<SeatState>().seat);
}

// prefer using cursor_shape_v1 to set cursor, this only used to hide or show the cursor
void on_seat_request_cursor(
  hierro::World& world,
  wlr_seat_pointer_request_set_cursor_event* event
) {
  auto focused_client =
    world.resource<SeatState>().seat->pointer_state.focused_client;
  if (focused_client == event->seat_client) {
    if (event->surface)
      world.resource<CursorState>().set_xcursor("left_ptr");
    else
      world.resource<CursorState>().set_visible(false);
  }
}

void on_seat_request_set_selection(
  hierro::World& world,
  wlr_seat_request_set_selection_event* event
) {
  wlr_seat_set_selection(
    world.resource<SeatState>().seat,
    event->source,
    event->serial
  );
}

void on_seat_request_set_primary_selection(
  hierro::World& world,
  wlr_seat_request_set_primary_selection_event* event
) {
  wlr_seat_set_primary_selection(
    world.resource<SeatState>().seat,
    event->source,
    event->serial
  );
}

void on_seat_request_start_drag(
  hierro::World& world,
  wlr_seat_request_start_drag_event* event
) {
  if (
    wlr_seat_validate_pointer_grab_serial(
      world.resource<SeatState>().seat,
      event->origin,
      event->serial
    )
  )
    wlr_seat_start_pointer_drag(
      world.resource<SeatState>().seat,
      event->drag,
      event->serial
    );
  else
    wlr_data_source_destroy(event->drag->source);
}

void on_seat_start_drag(hierro::World& world) {}

void on_cursor_request_set_shape(
  hierro::World& world,
  wlr_cursor_shape_manager_v1_request_set_shape_event* event
) {
  auto focused_client =
    world.resource<SeatState>().seat->pointer_state.focused_client;
  if (focused_client == event->seat_client) {
    auto cursor_shape_name = wlr_cursor_shape_v1_name(event->shape);
    world.resource<CursorState>().set_xcursor(cursor_shape_name);
  }
}

} // namespace ura
