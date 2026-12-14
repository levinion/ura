#include "view/protocols.hpp"
#include "seat/cursor.hpp"
#include <wayland-server-protocol.h>
#include <chrono>
#include "util/keybinding.hpp"
#include "view/client.hpp"
#include "core/wlr.hpp"
#include "core/app.hpp"
#include "seat/seat.hpp"
#include "seat/pointer.hpp"
#include "script/events.hpp"
#include "script/plugin.hpp"
#include "core/wlr_headers.hpp"
#include "render/plugin.hpp"
#include "scene/animator.hpp"
#include "scene/scene.hpp"
#include "view/layer_shell.hpp"
#include "view/toplevel.hpp"

namespace ura {

namespace {

  void emit_drag_event(
    hierro::World& world,
    uint64_t window_id,
    bool resizing,
    std::string_view name
  ) {
    double x = 0;
    double y = 0;
    if (auto* cursor = world.try_resource<CursorState>();
        cursor && cursor->cursor) {
      x = cursor->cursor->x;
      y = cursor->cursor->y;
    }
    emit_compositor_event(world, name, [=] {
      return glz::generic {
        { "id", window_id },
        { "kind", resizing ? "resize" : "move" },
        { "x", x },
        { "y", y },
      };
    });
  }

  void handle_seat_request_cursor(
    hierro::World& world,
    wlr_seat_pointer_request_set_cursor_event* event
  );
  void handle_seat_request_set_selection(
    hierro::World& world,
    wlr_seat_request_set_selection_event* event
  );
  void handle_seat_request_set_primary_selection(
    hierro::World& world,
    wlr_seat_request_set_primary_selection_event* event
  );
  void handle_seat_request_start_drag(
    hierro::World& world,
    wlr_seat_request_start_drag_event* event
  );
  void handle_cursor_request_set_shape(
    hierro::World& world,
    wlr_cursor_shape_manager_v1_request_set_shape_event* event
  );

} // namespace

void CursorState::init() {
  auto cursor = wlr_cursor_create();
  wlr_cursor_attach_output_layout(
    cursor,
    this->world->resource<WaylandState>().output_layout
  );
  auto cursor_mgr = wlr_xcursor_manager_create(nullptr, 24);
  this->cursor = cursor;
  this->cursor_mgr = cursor_mgr;
  // register callbacks
  auto& signals = this->signals;
  signals.connect<wlr_pointer_motion_event>(
    &this->cursor->events.motion,
    [this](wlr_pointer_motion_event* event) { this->relative_move(event); }
  );
  signals.connect<wlr_pointer_motion_absolute_event>(
    &this->cursor->events.motion_absolute,
    [this](wlr_pointer_motion_absolute_event* event) {
      this->absolute_move(event);
    }
  );
  signals.connect<wlr_pointer_button_event>(
    &this->cursor->events.button,
    [this](wlr_pointer_button_event* event) { this->process_button(event); }
  );
  signals.connect<wlr_pointer_axis_event>(
    &this->cursor->events.axis,
    [this](wlr_pointer_axis_event* event) { this->process_axis(event); }
  );
  signals.connect<wlr_pointer_swipe_begin_event>(
    &this->cursor->events.swipe_begin,
    [this](wlr_pointer_swipe_begin_event* event) {
      this->handle_swipe_begin(event);
    }
  );
  signals.connect<wlr_pointer_swipe_update_event>(
    &this->cursor->events.swipe_update,
    [this](wlr_pointer_swipe_update_event* event) {
      this->handle_swipe_update(event);
    }
  );
  signals.connect<wlr_pointer_swipe_end_event>(
    &this->cursor->events.swipe_end,
    [this](wlr_pointer_swipe_end_event* event) {
      this->handle_swipe_end(event);
    }
  );
  signals.connect(&this->cursor->events.frame, [this] {
    wlr_seat_pointer_notify_frame(this->world->resource<SeatState>().seat);
  });
  auto* seat = &this->world->resource<SeatState>();
  signals.connect<wlr_seat_pointer_request_set_cursor_event>(
    &seat->seat->events.request_set_cursor,
    [&world = *this->world](wlr_seat_pointer_request_set_cursor_event* event) {
      handle_seat_request_cursor(world, event);
    }
  );
  signals.connect<wlr_seat_request_set_selection_event>(
    &seat->seat->events.request_set_selection,
    [&world = *this->world](wlr_seat_request_set_selection_event* event) {
      handle_seat_request_set_selection(world, event);
    }
  );
  signals.connect<wlr_seat_request_set_primary_selection_event>(
    &seat->seat->events.request_set_primary_selection,
    [&world =
       *this->world](wlr_seat_request_set_primary_selection_event* event) {
      handle_seat_request_set_primary_selection(world, event);
    }
  );
  signals.connect<wlr_seat_request_start_drag_event>(
    &seat->seat->events.request_start_drag,
    [&world = *this->world](wlr_seat_request_start_drag_event* event) {
      handle_seat_request_start_drag(world, event);
    }
  );
  this->world->resource<InputProtocolsState>().cursor_shape_manager =
    wlr_cursor_shape_manager_v1_create(
      this->world->resource<WaylandState>().display,
      1
    );
  this->world->resource<InputProtocolsState>().pointer_gestures =
    wlr_pointer_gestures_v1_create(this->world->resource<WaylandState>().display);
  signals.connect<wlr_cursor_shape_manager_v1_request_set_shape_event>(
    &this->world->resource<InputProtocolsState>()
       .cursor_shape_manager->events.request_set_shape,
    [world = this->world](
      wlr_cursor_shape_manager_v1_request_set_shape_event* event
    ) { handle_cursor_request_set_shape(*world, event); }
  );
}

void CursorState::relative_move(wlr_pointer_motion_event* event) {
  // Pointer constraints are enforced here: a locked pointer never moves
  // the cursor (clients still receive relative motion), a confined one
  // is clamped to its region (clients still receive the raw deltas).
  if (
    auto* protocols = this->world->try_resource<InputProtocolsState>();
    protocols && protocols->active_constraint
    && this->grab.entity == entt::null
    && !this->world->resource<SeatState>().locked
  ) {
    auto* constraint = protocols->active_constraint;
    auto& seat = this->world->resource<SeatState>();
    if (constraint->type == WLR_POINTER_CONSTRAINT_V1_LOCKED) {
      wlr_relative_pointer_manager_v1_send_relative_motion(
        protocols->relative_pointer_manager,
        seat.seat,
        static_cast<uint64_t>(event->time_msec) * 1000,
        event->delta_x,
        event->delta_y,
        event->unaccel_dx,
        event->unaccel_dy
      );
      seat.notify_idle_activity();
      return;
    }
    if (constraint->type == WLR_POINTER_CONSTRAINT_V1_CONFINED) {
      auto client = Client::foreground(*this->world);
      if (client && client->surface == constraint->surface && client->sx && client->sy) {
        const double sx = *client->sx;
        const double sy = *client->sy;
        double confined_x = 0;
        double confined_y = 0;
        if (wlr_region_confine(
              &constraint->region,
              sx,
              sy,
              sx + event->delta_x,
              sy + event->delta_y,
              &confined_x,
              &confined_y
            )) {
          wlr_cursor_move(
            this->cursor,
            &event->pointer->base,
            confined_x - sx,
            confined_y - sy
          );
          client->sx = confined_x;
          client->sy = confined_y;
          this->process_motion(
            event->time_msec,
            event->delta_x,
            event->delta_y,
            event->unaccel_dx,
            event->unaccel_dy,
            &*client
          );
          seat.notify_idle_activity();
          return;
        }
      }
      wlr_relative_pointer_manager_v1_send_relative_motion(
        protocols->relative_pointer_manager,
        seat.seat,
        static_cast<uint64_t>(event->time_msec) * 1000,
        event->delta_x,
        event->delta_y,
        event->unaccel_dx,
        event->unaccel_dy
      );
      seat.notify_idle_activity();
      return;
    }
  }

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
  double lx, ly;
  wlr_cursor_absolute_to_layout_coords(
    this->cursor,
    &event->pointer->base,
    event->x,
    event->y,
    &lx,
    &ly
  );
  // Compute the delta before warping: wlr_cursor_warp_absolute() moves
  // cursor->x/y first, which would make the delta always zero.
  auto dx = lx - this->cursor->x;
  auto dy = ly - this->cursor->y;
  wlr_cursor_warp_absolute(
    this->cursor,
    &event->pointer->base,
    event->x,
    event->y
  );
  this->process_motion(event->time_msec, dx, dy, dx, dy);
}

void CursorState::set_xcursor(std::string name, bool force) {
  if (name.contains("resize")) {
    name = "left_ptr";
  }
  if (!force && this->visible && this->xcursor_name == name)
    return;
  bool was_visible = this->visible;
  wlr_cursor_set_xcursor(this->cursor, this->cursor_mgr, name.data());
  this->xcursor_name = std::move(name);
  this->visible = true;
  if (!was_visible)
    request_all_output_frames(*this->world);
}

void CursorState::set_visible(bool flag) {
  if (this->visible == flag)
    return;
  if (flag) {
    this->set_xcursor(this->xcursor_name, true);
  } else {
    wlr_cursor_unset_image(this->cursor);
    this->visible = false;
    request_all_output_frames(*this->world);
  }
}

// internal method

void CursorState::process_motion(
  uint32_t time_msec,
  double dx,
  double dy,
  double dx_unaccel,
  double dy_unaccel,
  const Client* precomputed_client
) {
  // Interactive move/resize: the layout position is already up to date
  // because wlr_cursor_move ran before this call.
  if (this->grab.entity != entt::null) {
    auto* toplevel = this->world->try_get_mut<Toplevel>(this->grab.entity);
    if (!toplevel || !toplevel->mapped()) {
      auto grab = this->grab;
      this->grab = {};
      emit_drag_event(
        *this->world, grab.window_id, grab.resizing, "window.drag_end"
      );
    } else {
      const double delta_x = this->cursor->x - this->grab.origin_x;
      const double delta_y = this->cursor->y - this->grab.origin_y;
      if (this->grab.resizing) {
        double min_w = 64.0;
        double min_h = 64.0;
        if (toplevel->handle) {
          if (toplevel->handle->current.min_width > min_w)
            min_w = static_cast<double>(toplevel->handle->current.min_width);
          if (toplevel->handle->current.min_height > min_h)
            min_h = static_cast<double>(toplevel->handle->current.min_height);
        }
        // Anchor top-left completely and only move the bottom-right corner.
        const double width = std::max(min_w, this->grab.start_width + delta_x);
        const double height = std::max(min_h, this->grab.start_height + delta_y);
        this->grab.preview_width = static_cast<int>(std::lround(width));
        this->grab.preview_height = static_cast<int>(std::lround(height));
        // Scale/crop the existing surface visually during the drag and defer
        // the client buffer resize until button release so the client only
        // re-renders once at the end.
        this->world->resource<Scene>().set_node_bounds(
          this->grab.entity,
          Rect<double> {
            .x = this->grab.start_x,
            .y = this->grab.start_y,
            .width = width,
            .height = height,
          }
        );
      } else {
        // Translate visual bounds directly at full subpixel precision and
        // commit the final integer layout position once on button release.
        this->world->resource<Scene>().set_node_bounds(
          this->grab.entity,
          Rect<double> {
            .x = this->grab.start_x + delta_x,
            .y = this->grab.start_y + delta_y,
            .width = this->grab.start_width,
            .height = this->grab.start_height,
          }
        );
      }
      // The pointer is captured by the drag: motion and focus-follow must not
      // leak to the surfaces underneath.
      return;
    }
  }

  auto& seat_state = this->world->resource<SeatState>();
  auto* seat = seat_state.seat;

  // get foreground surface
  auto client = precomputed_client ? std::optional<Client>(*precomputed_client)
                                   : Client::foreground(*this->world);
  auto surface = client ? client.value().surface : nullptr;

  // send enter if move to another surface
  if (surface != seat->pointer_state.focused_surface) {
    if (!surface) {
      wlr_seat_pointer_notify_clear_focus(seat);
      this->set_xcursor("left_ptr");
    } else {
      wlr_seat_pointer_notify_enter(
        seat,
        surface,
        client->sx.value(),
        client->sy.value()
      );
    }
    pointer::sync_constraint(*this->world);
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
      seat,
      static_cast<uint64_t>(time_msec) * 1000,
      dx,
      dy,
      dx_unaccel,
      dy_unaccel
    );
  }

  emit_compositor_event(*this->world, "cursor.move", [&] {
    return glz::generic {
      { "x", this->cursor->x },
      { "y", this->cursor->y },
      { "dx", dx },
      { "dy", dy },
    };
  });

  if (surface == seat->keyboard_state.focused_surface)
    return;

  auto* script = this->world->try_resource<ScriptState>();
  auto focus_follow_mouse = script ? script->focus_follow_mouse : true;

  // focus if move to another surface
  if (focus_follow_mouse) {
    const bool focusable_hover = surface
      && (client->type == SurfaceType::Toplevel
          || client->type == SurfaceType::LayerShell);
    const bool can_unfocus = !surface && script && script->unfocus_on_leave;
    if (!focusable_hover && !can_unfocus)
      return;

    auto callback = [this]() {
      auto* script = this->world->try_resource<ScriptState>();
      auto client = Client::foreground(*this->world);
      auto surface = client ? client.value().surface : nullptr;
      auto& seat = this->world->resource<SeatState>();
      if (surface == seat.seat->keyboard_state.focused_surface)
        return;
      if (!surface) {
        if (script && script->unfocus_on_leave)
          seat.unfocus();
      } else {
        seat.focus(client.value());
      }
    };

    auto delay = script ? script->focus_delay : 5;
    if (delay <= 0) {
      callback();
    } else if (auto* display = this->world->resource<WaylandState>().display) {
      // Create the timer once and re-arm it in place on later motions;
      // recreating the wl_event_source on every motion event (which can
      // arrive at pointer report rate) is needless churn. The callback
      // re-reads ScriptState, so only a [this] capture is safe to keep.
      auto* loop = wl_display_get_event_loop(display);
      if (!this->focus_timer && !this->focus_timer.create(loop, callback))
        return;
      this->focus_timer.arm(std::chrono::milliseconds(delay));
    }
  }
}

void CursorState::process_button(wlr_pointer_button_event* event) {
  if (event->state == WL_POINTER_BUTTON_STATE_PRESSED) {
    this->pressed_buttons += 1;
    this->last_pressed_button = event->button;
  } else if (event->state == WL_POINTER_BUTTON_STATE_RELEASED) {
    if (this->pressed_buttons > 0)
      this->pressed_buttons -= 1;
    if (this->pressed_buttons == 0)
      this->last_pressed_button = 0;
  }

  const bool release_ends_grab = this->grab.entity != entt::null
    && event->state == WL_POINTER_BUTTON_STATE_RELEASED
    && ((this->grab.button != 0 && event->button == this->grab.button)
        || (this->grab.button == 0 && this->pressed_buttons == 0));

  if (release_ends_grab) {
    auto grab = this->grab;
    this->grab = {};
    if (auto* toplevel = this->world->try_get_mut<Toplevel>(grab.entity);
        toplevel && toplevel->mapped()) {
      auto& scene = this->world->resource<Scene>();
      if (grab.resizing) {
        // Commit the client buffer resize once at the end of the drag; keep
        // top-left anchored at start_x/start_y.
        const bool resized = toplevel->resize(
          grab.preview_width,
          grab.preview_height,
          AnimationOptions {}
        );
        const int anchor_x = static_cast<int>(std::lround(grab.start_x));
        const int anchor_y = static_cast<int>(std::lround(grab.start_y));
        const bool moved = toplevel->move(
          anchor_x,
          anchor_y,
          AnimationOptions {}
        );
        if (!resized && !moved)
          scene.sync_scene_node(grab.entity);
      } else {
        const double final_x = grab.start_x + this->cursor->x - grab.origin_x;
        const double final_y = grab.start_y + this->cursor->y - grab.origin_y;
        const bool moved = toplevel->move(
          static_cast<int>(std::lround(final_x)),
          static_cast<int>(std::lround(final_y)),
          AnimationOptions {}
        );
        if (!moved)
          scene.sync_scene_node(grab.entity);
      }
    }
    emit_drag_event(
      *this->world, grab.window_id, grab.resizing, "window.drag_end"
    );
    // Re-sync pointer enter/focus immediately under the current cursor.
    this->process_motion(event->time_msec, 0, 0, 0, 0);
    return;
  }

  // While the session is locked the only bindings that may run are the
  // locked ones; mouse clicks still have to reach the focused lock surface
  // or the lock screen is unusable.
  const bool locked = this->world->resource<SeatState>().locked;
  if (!locked) {
    auto modifiers = this->world->resource<SeatState>().get_modifiers();
    auto id = util::construct_keybinding_id(
      modifiers,
      util::KeybindingDeviceType::Mouse | event->button
    );

    emit_compositor_event(*this->world, "seat.mouse_button", [=] {
      return glz::generic {
        { "id", id },
        { "state",
          event->state == WL_POINTER_BUTTON_STATE_PRESSED ? "pressed"
                                                          : "released" },
      };
    });

    if (event->state == WL_POINTER_BUTTON_STATE_PRESSED) {
      if (dispatch_script_keybinding(*this->world, id))
        return;
    } else if (event->state == WL_POINTER_BUTTON_STATE_RELEASED) {
      if (dispatch_script_keybinding(*this->world, id, false, true))
        return;
    }
  }

  // notify focused client with button pressed event
  wlr_seat_pointer_notify_button(
    this->world->resource<SeatState>().seat,
    event->time_msec,
    event->button,
    event->state
  );

  // focus pressed toplevel if focus_follow_mouse is not enabled
  auto* script = this->world->try_resource<ScriptState>();
  auto focus_follow_mouse = script ? script->focus_follow_mouse : true;
  // only works when focus_follow_mouse is disabled; never move keyboard focus
  // away from the lock surface while the session is locked.
  if (
    !locked && !focus_follow_mouse
    && event->state == WL_POINTER_BUTTON_STATE_PRESSED
  ) {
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

void CursorState::begin_move(entt::entity entity) {
  if (this->pressed_buttons == 0)
    return;
  auto* toplevel = this->world->try_get_mut<Toplevel>(entity);
  if (!toplevel)
    return;
  if (auto* animations = this->world->try_resource<Animator>())
    animations->settle(entity);
  auto& scene = this->world->resource<Scene>();
  auto bounds = scene.node_bounds(entity);
  if (bounds.empty())
    bounds = toplevel->layout().target;
  scene.raise(entity);
  if (auto* seat = this->world->try_resource<SeatState>(); seat && seat->seat)
    wlr_seat_pointer_notify_clear_focus(seat->seat);

  this->grab = {};
  this->grab.entity = entity;
  this->grab.window_id = toplevel->id();
  this->grab.button = this->last_pressed_button;
  this->grab.resizing = false;
  this->grab.origin_x = this->cursor->x;
  this->grab.origin_y = this->cursor->y;
  this->grab.start_x = bounds.x;
  this->grab.start_y = bounds.y;
  this->grab.start_width = bounds.width;
  this->grab.start_height = bounds.height;
  emit_drag_event(
    *this->world, this->grab.window_id, false, "window.drag_start"
  );
}

void CursorState::begin_resize(entt::entity entity) {
  if (this->pressed_buttons == 0)
    return;
  auto* toplevel = this->world->try_get_mut<Toplevel>(entity);
  if (!toplevel)
    return;
  if (auto* animations = this->world->try_resource<Animator>())
    animations->settle(entity);
  auto& scene = this->world->resource<Scene>();
  auto bounds = scene.node_bounds(entity);
  if (bounds.empty())
    bounds = toplevel->layout().target;
  scene.raise(entity);
  if (auto* seat = this->world->try_resource<SeatState>(); seat && seat->seat)
    wlr_seat_pointer_notify_clear_focus(seat->seat);

  this->grab = {};
  this->grab.entity = entity;
  this->grab.window_id = toplevel->id();
  this->grab.button = this->last_pressed_button;
  this->grab.resizing = true;
  this->grab.origin_x = this->cursor->x;
  this->grab.origin_y = this->cursor->y;
  this->grab.start_x = bounds.x;
  this->grab.start_y = bounds.y;
  this->grab.start_width = bounds.width;
  this->grab.start_height = bounds.height;
  this->grab.preview_width = static_cast<int>(std::lround(bounds.width));
  this->grab.preview_height = static_cast<int>(std::lround(bounds.height));
  emit_drag_event(*this->world, this->grab.window_id, true, "window.drag_start");
}

void CursorState::handle_swipe_begin(wlr_pointer_swipe_begin_event* event) {
  auto& seat = this->world->resource<SeatState>();
  if (auto* gestures =
        this->world->resource<InputProtocolsState>().pointer_gestures) {
    wlr_pointer_gestures_v1_send_swipe_begin(
      gestures, seat.seat, event->time_msec, event->fingers
    );
  }
  seat.notify_idle_activity();
  if (seat.locked)
    return;
  emit_compositor_event(*this->world, "seat.swipe_begin", [=] {
    return glz::generic { { "fingers", event->fingers } };
  });
}

void CursorState::handle_swipe_update(wlr_pointer_swipe_update_event* event) {
  auto& seat = this->world->resource<SeatState>();
  if (auto* gestures =
        this->world->resource<InputProtocolsState>().pointer_gestures) {
    wlr_pointer_gestures_v1_send_swipe_update(
      gestures, seat.seat, event->time_msec, event->dx, event->dy
    );
  }
  seat.notify_idle_activity();
  if (seat.locked)
    return;
  emit_compositor_event(*this->world, "seat.swipe_update", [=] {
    return glz::generic {
      { "fingers", event->fingers },
      { "dx", event->dx },
      { "dy", event->dy },
    };
  });
}

void CursorState::handle_swipe_end(wlr_pointer_swipe_end_event* event) {
  auto& seat = this->world->resource<SeatState>();
  if (auto* gestures =
        this->world->resource<InputProtocolsState>().pointer_gestures) {
    wlr_pointer_gestures_v1_send_swipe_end(
      gestures, seat.seat, event->time_msec, event->cancelled
    );
  }
  seat.notify_idle_activity();
  if (seat.locked)
    return;
  emit_compositor_event(*this->world, "seat.swipe_end", [=] {
    return glz::generic { { "cancelled", event->cancelled } };
  });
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
  if (size <= 0)
    size = 24;
  wlr_xcursor_manager_destroy(this->cursor_mgr);
  this->cursor_mgr =
    wlr_xcursor_manager_create(theme.empty() ? "default" : theme.data(), size);
  if (this->visible)
    this->set_xcursor(this->xcursor_name, true);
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

    emit_compositor_event(*this->world, "seat.mouse_axis", [=] {
      return glz::generic { { "id", id } };
    });

    if (dispatch_script_keybinding(*this->world, id)) {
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

int CursorState::get_size() {
  return this->cursor_mgr->size;
}

namespace cursor {
  void process_motion(
    hierro::World& world,
    uint32_t time_msec,
    double dx,
    double dy,
    double dx_unaccel,
    double dy_unaccel
  ) {
    world.resource<CursorState>().process_motion(
      time_msec, dx, dy, dx_unaccel, dy_unaccel);
  }

  void begin_move(hierro::World& world, entt::entity entity) {
    world.resource<CursorState>().begin_move(entity);
  }

  void begin_resize(hierro::World& world, entt::entity entity) {
    world.resource<CursorState>().begin_resize(entity);
  }

  void set_xcursor(hierro::World& world, std::string name) {
    world.resource<CursorState>().set_xcursor(std::move(name));
  }

  void set_visible(hierro::World& world, bool flag) {
    world.resource<CursorState>().set_visible(flag);
  }

  void set_theme(hierro::World& world, std::string theme, int size) {
    world.resource<CursorState>().set_theme(std::move(theme), size);
  }
} // namespace cursor

} // namespace ura

namespace ura {

namespace {

  // prefer using cursor_shape_v1 to set cursor, this only used to hide or show the cursor
  void handle_seat_request_cursor(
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

  void handle_seat_request_set_selection(
    hierro::World& world,
    wlr_seat_request_set_selection_event* event
  ) {
    wlr_seat_set_selection(
      world.resource<SeatState>().seat,
      event->source,
      event->serial
    );
  }

  void handle_seat_request_set_primary_selection(
    hierro::World& world,
    wlr_seat_request_set_primary_selection_event* event
  ) {
    wlr_seat_set_primary_selection(
      world.resource<SeatState>().seat,
      event->source,
      event->serial
    );
  }

  void handle_seat_request_start_drag(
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

  void handle_cursor_request_set_shape(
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

} // namespace

} // namespace ura
