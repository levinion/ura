#include "view/protocols.hpp"
#include "core/app.hpp"
#include "seat/seat.hpp"
#include "core/wlr.hpp"
#include "seat/text_input.hpp"
#include "view/toplevel.hpp"
#include "script/events.hpp"
#include "script/plugin.hpp"
#include "util/keybinding.hpp"
#include "seat/keyboard.hpp"
#include <wayland-server-protocol.h>
#include "core/wlr_headers.hpp"
#include "core/entity.hpp"

namespace ura {

void Keyboard::set_repeat(int rate, int delay) {
  wlr_keyboard_set_repeat_info(this->handle, rate, delay);
  this->keybind_repeat_rate = rate;
  this->keybind_repeat_delay = delay;
}

void Keyboard::apply_config() {
  auto& seat = this->world->resource<SeatState>();
  wlr_keyboard_set_repeat_info(
    this->handle,
    seat.keyboard_repeat_rate,
    seat.keyboard_repeat_delay
  );
  this->keybind_repeat_rate = seat.keyboard_repeat_rate;
  this->keybind_repeat_delay = seat.keyboard_repeat_delay;

  if (!seat.keyboard_layout_configured)
    return;

  xkb_rule_names names {
    .rules = nullptr,
    .model = nullptr,
    .layout = seat.keyboard_layout.c_str(),
    .variant = seat.keyboard_variant.c_str(),
    .options = seat.keyboard_options.c_str(),
  };
  auto xkb_context = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
  if (!xkb_context)
    return;
  auto xkb_keymap = xkb_keymap_new_from_names(
    xkb_context,
    &names,
    XKB_KEYMAP_COMPILE_NO_FLAGS
  );
  if (xkb_keymap) {
    // wlr_keyboard_set_keymap owns the keymap and rebuilds handle->xkb_state.
    wlr_keyboard_set_keymap(this->handle, xkb_keymap);
    xkb_keymap_unref(xkb_keymap);
  }
  xkb_context_unref(xkb_context);
}

void Keyboard::start_keybind_repeat(uint64_t id, int rate, int delay) {
  this->stop_keybind_repeat();
  this->repeated_keybind_id = id;
  auto* display = this->world->resource<WaylandState>().display;
  if (!display)
    return;
  auto* loop = wl_display_get_event_loop(display);
  auto* world = this->world;
  auto interval = rate > 0 ? 1000 / rate : 0;
  // Keyboard is an EnTT component in dense storage: it can relocate when
  // other keyboards connect/disconnect, so never capture raw `this` in
  // the timer -- re-fetch by entity on every fire (and again after
  // dispatch, whose script command may spawn/destroy keyboards).
  this->keybind_timer.create(loop, [world, entity = this->entity, interval] {
    auto* self = world->try_get_mut<Keyboard>(entity);
    if (!self || self->repeated_keybind_id == 0)
      return;
    (void)dispatch_script_keybinding(*world, self->repeated_keybind_id);
    self = world->try_get_mut<Keyboard>(entity);
    if (self && self->repeated_keybind_id != 0 && interval > 0)
      self->keybind_timer.arm(std::chrono::milliseconds(interval));
  });
  if (interval > 0)
    this->keybind_timer.arm(std::chrono::milliseconds(
      static_cast<int64_t>(std::max(0, delay))
    ));
}

void Keyboard::stop_keybind_repeat() {
  this->keybind_timer.disarm();
  this->repeated_keybind_id = 0;
}

void Keyboard::init(wlr_input_device* device) {
  auto keyboard = wlr_keyboard_from_input_device(device);
  this->handle = keyboard;
  keyboard->data = entity_to_userdata(this->entity);
  // setup xkb_keymap
  auto xkb_context = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
  auto xkb_keymap = xkb_keymap_new_from_names(
    xkb_context,
    nullptr,
    XKB_KEYMAP_COMPILE_NO_FLAGS
  );
  wlr_keyboard_set_keymap(keyboard, xkb_keymap);
  xkb_keymap_unref(xkb_keymap);
  xkb_context_unref(xkb_context);
  // set repeat rate (stored configuration wins once one is set)
  wlr_keyboard_set_repeat_info(keyboard, 40, 300);
  this->apply_config();
  // register callbacks
  auto entity = this->entity;
  auto* world = this->world;
  this->listeners.connect(&keyboard->events.modifiers, [world, entity] {
    if (auto* self = world->try_get_mut<Keyboard>(entity))
      self->process_modifiers();
  });
  this->listeners.connect<wlr_keyboard_key_event>(
    &keyboard->events.key,
    [world, entity](wlr_keyboard_key_event* event) {
      if (auto* self = world->try_get_mut<Keyboard>(entity))
        self->process_key(event);
    }
  );
  this->listeners.connect(
    &device->events.destroy,
    [world, entity] {
      if (auto* self = world->try_get_mut<Keyboard>(entity)) {
        self->stop_keybind_repeat();
        self->listeners = wlr::SignalGroup {};
      }
      destroy_entity(*world, entity);
      world->resource<SeatState>().update_capability();
    }
  );
  // attach this keyboard to seat
  wlr_seat_set_keyboard(this->world->resource<SeatState>().seat, keyboard);

  // A window may have been logically focused before any keyboard existed
  // (e.g. it mapped while only a virtual keyboard would later connect).
  // Deliver the missing keyboard enter now so input reaches it at once.
  auto& seat = this->world->resource<SeatState>();
  if (
    !seat.locked && seat.logical_focused != entt::null
    && !seat.seat->keyboard_state.focused_surface
  ) {
    if (
      auto* toplevel = this->world->try_get_mut<Toplevel>(seat.logical_focused);
      toplevel && toplevel->mapped() && toplevel->handle
      && toplevel->handle->base && toplevel->handle->base->surface
    ) {
      wlr_seat_keyboard_notify_enter(
        seat.seat,
        toplevel->handle->base->surface,
        keyboard->keycodes,
        keyboard->num_keycodes,
        &keyboard->modifiers
      );
    }
  }
}

void Keyboard::process_modifiers() {
  // Losing focus while a repeat binding is held ends the repeat.
  auto& seat = this->world->resource<SeatState>();
  if (seat.logical_focused == entt::null)
    this->stop_keybind_repeat();

  // disable virtual keyboard if seat is locked
  if (this->world->resource<SeatState>().locked && this->virt)
    return;

  this->world->resource<SeatState>().notify_idle_activity();

  if (!this->world->resource<SeatState>().locked) {
    // send modifier to im grab
    auto kb_grab = this->get_im_grab();
    if (kb_grab) {
      wlr_input_method_keyboard_grab_v2_set_keyboard(kb_grab, this->handle);
      wlr_input_method_keyboard_grab_v2_send_modifiers(
        kb_grab,
        &this->handle->modifiers
      );
      return;
    }
  }
  // send modifier to client
  wlr_seat_set_keyboard(this->world->resource<SeatState>().seat, this->handle);
  wlr_seat_keyboard_notify_modifiers(
    this->world->resource<SeatState>().seat,
    &this->handle->modifiers
  );
}

void Keyboard::maybe_start_keybind_repeat(uint64_t id) {
  if (keybind_has_repeat(*this->world, id))
    this->start_keybind_repeat(
      id,
      this->keybind_repeat_rate,
      this->keybind_repeat_delay
    );
}

void Keyboard::process_key(wlr_keyboard_key_event* event) {
  // ignore virtual keyboard events if seat is locked
  if (this->world->resource<SeatState>().locked && this->virt)
    return;

  this->world->resource<SeatState>().notify_idle_activity();

  // order: tty > keybinding > input_method > client
  // if seat is locked: tty > client

  // switch tty
  uint32_t keycode = event->keycode + 8; // xkeycode = libinput keycode + 8
  auto sym = xkb_state_key_get_one_sym(this->handle->xkb_state, keycode);
  auto modifiers = this->world->resource<SeatState>().get_modifiers();
  auto id = util::construct_keybinding_id(modifiers, sym);

  // With Shift held, xkb reports the shifted keysym (e.g. "#" for Shift+3 on
  // a US layout). Keybindings are normally written with the unshifted key
  // ("super+shift+3"), so keep a fallback ID built from the level-0 keysym.
  auto unshifted_id = id;
  if (modifiers & WLR_MODIFIER_SHIFT) {
    auto layout = xkb_state_key_get_layout(this->handle->xkb_state, keycode);
    const xkb_keysym_t* syms = nullptr;
    if (
      layout != XKB_LAYOUT_INVALID
      && xkb_keymap_key_get_syms_by_level(
           this->handle->keymap,
           keycode,
           layout,
           0,
           &syms
         )
        == 1
    ) {
      unshifted_id = util::construct_keybinding_id(modifiers, syms[0]);
    }
  }

  emit_compositor_event(*this->world, "seat.key", [=] {
    return glz::generic {
      { "id", id },
      { "state",
        event->state == WL_KEYBOARD_KEY_STATE_PRESSED ? "pressed"
                                                      : "released" },
    };
  });

  if (
    event->state == WL_KEYBOARD_KEY_STATE_PRESSED
    && !this->world->resource<SeatState>().keyboard_shortcuts_inhibited
  ) {
    if (sym >= XKB_KEY_XF86Switch_VT_1 && sym <= XKB_KEY_XF86Switch_VT_12) {
      auto vt = sym - XKB_KEY_XF86Switch_VT_1 + 1;
      wlr_session_change_vt(this->world->resource<WaylandState>().session, vt);
      return;
    }
  }

  {
    auto& seat = this->world->resource<SeatState>();
    auto locked = seat.locked;
    auto pressed = event->state == WL_KEYBOARD_KEY_STATE_PRESSED;
    auto released = event->state == WL_KEYBOARD_KEY_STATE_RELEASED;

    // A held repeat binding re-fires until the key is released or the seat
    // locks. Focus loss is handled in process_modifiers().
    if (released || locked)
      this->stop_keybind_repeat();

    if (!seat.keyboard_shortcuts_inhibited) {
      if (pressed) this->stop_keybind_repeat();

      if (locked) {
        if (pressed && dispatch_script_keybinding(*this->world, id, true, false))
          return;
        if (
          pressed && unshifted_id != id
          && dispatch_script_keybinding(*this->world, unshifted_id, true, false)
        )
          return;
        if (
          released
          && dispatch_script_keybinding(*this->world, id, true, true)
        )
          return;
        if (
          released && unshifted_id != id
          && dispatch_script_keybinding(*this->world, unshifted_id, true, true)
        )
          return;
      } else if (!seat.keyboard_shortcuts_inhibited) {
        // exec keybinding
        if (pressed) {
          if (dispatch_script_keybinding(*this->world, id)) {
            maybe_start_keybind_repeat(id);
            return;
          }
          if (
            unshifted_id != id
            && dispatch_script_keybinding(*this->world, unshifted_id)
          ) {
            maybe_start_keybind_repeat(unshifted_id);
            return;
          }
        } else if (released) {
          if (dispatch_script_keybinding(*this->world, id, false, true))
            return;
          if (
            unshifted_id != id
            && dispatch_script_keybinding(*this->world, unshifted_id, false, true)
          )
            return;
        }
      }
    }
  }

  if (!this->world->resource<SeatState>().locked) {

    // handle input method grab
    auto kb_grab = this->get_im_grab();
    if (kb_grab) {
      wlr_input_method_keyboard_grab_v2_set_keyboard(kb_grab, this->handle);
      wlr_input_method_keyboard_grab_v2_send_key(
        kb_grab,
        event->time_msec,
        event->keycode,
        event->state
      );
      return;
    }
  }

  // notify client
  wlr_seat_set_keyboard(this->world->resource<SeatState>().seat, this->handle);
  wlr_seat_keyboard_notify_key(
    this->world->resource<SeatState>().seat,
    event->time_msec,
    event->keycode,
    event->state
  );
}

wlr_input_method_keyboard_grab_v2* Keyboard::get_im_grab() {
  auto input_method = this->world->resource<TextInputState>().input_method;
  auto virtual_keyboard =
    wlr_input_device_get_virtual_keyboard(&this->handle->base);
  if (!input_method || !input_method->keyboard_grab || (virtual_keyboard &&
                wl_resource_get_client(virtual_keyboard->resource) ==
                wl_resource_get_client(input_method->keyboard_grab->resource))) {
    return nullptr;
  }
  return input_method->keyboard_grab;
}

namespace keyboard {
  void
  init(hierro::World& world, entt::entity entity, wlr_input_device* device) {
    world.get_mut<Keyboard>(entity).init(device);
  }

  void
  set_repeat(hierro::World& world, entt::entity entity, int rate, int delay) {
    world.get_mut<Keyboard>(entity).set_repeat(rate, delay);
  }

  void apply_config(hierro::World& world, entt::entity entity) {
    world.get_mut<Keyboard>(entity).apply_config();
  }

  void process_modifiers(hierro::World& world, entt::entity entity) {
    world.get_mut<Keyboard>(entity).process_modifiers();
  }

  void process_key(
    hierro::World& world,
    entt::entity entity,
    wlr_keyboard_key_event* event
  ) {
    world.get_mut<Keyboard>(entity).process_key(event);
  }
} // namespace keyboard

namespace keyboard {

  void sync_shortcuts_inhibitor(hierro::World& world) {
    auto* seat = world.try_resource<SeatState>();
    auto* state = world.try_resource<InputProtocolsState>();
    if (!seat || !state)
      return;

    wlr_surface* focused = nullptr;
    if (!seat->locked && seat->seat)
      focused = seat->seat->keyboard_state.focused_surface;

    wlr_keyboard_shortcuts_inhibitor_v1* match = nullptr;
    if (focused) {
      for (auto& [inhibitor, signals] : state->shortcuts_inhibitors) {
        (void)signals;
        if (inhibitor->surface == focused && inhibitor->seat == seat->seat) {
          match = inhibitor;
          break;
        }
      }
    }

    if (state->active_shortcuts_inhibitor != match) {
      // As with pointer constraints, never post to an inhibitor whose
      // surface is gone/unmapped (client teardown in progress).
      if (
        auto* prev = state->active_shortcuts_inhibitor;
        prev && prev->resource && prev->surface && prev->surface->mapped
      )
        wlr_keyboard_shortcuts_inhibitor_v1_deactivate(prev);
      state->active_shortcuts_inhibitor = match;
      if (match)
        wlr_keyboard_shortcuts_inhibitor_v1_activate(match);
    }
    seat->keyboard_shortcuts_inhibited =
      state->active_shortcuts_inhibitor != nullptr;
  }

} // namespace keyboard

} // namespace ura

namespace ura {

namespace {

  void handle_new_keyboard_shortcuts_inhibitor(
    hierro::World& world,
    wlr_keyboard_shortcuts_inhibitor_v1* inhibitor
  ) {
    auto& signals =
      world.resource<InputProtocolsState>().shortcuts_inhibitors[inhibitor];
    signals.connect(&inhibitor->events.destroy, [&world, inhibitor] {
      auto* state = world.try_resource<InputProtocolsState>();
      if (state && state->active_shortcuts_inhibitor == inhibitor)
        state->active_shortcuts_inhibitor = nullptr;
      if (state)
        state->shortcuts_inhibitors.erase(inhibitor);
      keyboard::sync_shortcuts_inhibitor(world);
    });
    keyboard::sync_shortcuts_inhibitor(world);
  }

} // namespace

namespace keyboard {

  void handle_new_virtual_keyboard(
    hierro::World& world,
    wlr_virtual_keyboard_v1* virtual_keyboard
  ) {
    auto device = &virtual_keyboard->keyboard.base;
    auto entity = spawn_entity(world);
    auto& keyboard = (world).emplace<Keyboard>(entity);
    keyboard.entity = entity;
    keyboard.virt = true;
    keyboard.world = &world;
    keyboard.init(device);
    world.resource<SeatState>().update_capability();
  }

  void install_protocols(hierro::World& world, InputProtocolsState& state) {
    state.signals.connect<wlr_keyboard_shortcuts_inhibitor_v1>(
      &state.keyboard_shortcuts_inhibit_manager->events.new_inhibitor,
      [&world](wlr_keyboard_shortcuts_inhibitor_v1* inhibitor) {
        handle_new_keyboard_shortcuts_inhibitor(world, inhibitor);
      }
    );
    state.signals.connect<wlr_virtual_keyboard_v1>(
      &state.virtual_keyboard_manager->events.new_virtual_keyboard,
      [&world](wlr_virtual_keyboard_v1* keyboard) {
        handle_new_virtual_keyboard(world, keyboard);
      }
    );
  }

} // namespace keyboard

} // namespace ura
