#include "ura/core/callback.hpp"
#include "ura/core/runtime.hpp"
#include "ura/core/lua.hpp"
#include "ura/seat/seat.hpp"
#include "ura/util/flexible.hpp"
#include "ura/util/keybinding.hpp"
#include "ura/seat/keyboard.hpp"
#include <wayland-server-protocol.h>
#include "src/internal/wlr_headers.hpp"

namespace ura {

UraKeyboard* UraKeyboard::from(wlr_keyboard* keyboard) {
  auto& keyboards = UraServer::get_instance()->seat->keyboards;
  return *std::find_if(keyboards.begin(), keyboards.end(), [&](auto i) {
    return i->keyboard == keyboard;
  });
}

void UraKeyboard::set_repeat(int rate, int delay) {
  wlr_keyboard_set_repeat_info(this->keyboard, rate, delay);
}

void UraKeyboard::init(wlr_input_device* device) {
  auto keyboard = wlr_keyboard_from_input_device(device);
  this->keyboard = keyboard;
  // setup xkb_keymap
  auto xkb_context = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
  auto xkb_keymap =
    xkb_keymap_new_from_names(xkb_context, NULL, XKB_KEYMAP_COMPILE_NO_FLAGS);
  wlr_keyboard_set_keymap(keyboard, xkb_keymap);
  xkb_keymap_unref(xkb_keymap);
  xkb_context_unref(xkb_context);
  // set repeat rate
  wlr_keyboard_set_repeat_info(keyboard, 40, 300);
  // register callbacks
  auto server = UraServer::get_instance();
  server->runtime->register_callback(
    &keyboard->events.modifiers,
    on_keyboard_modifiers,
    this
  );
  server->runtime
    ->register_callback(&keyboard->events.key, on_keyboard_key, this);
  server->runtime
    ->register_callback(&device->events.destroy, on_keyboard_destroy, this);
  // attach this keyboard to seat
  wlr_seat_set_keyboard(server->seat->seat, keyboard);
}

void UraKeyboard::process_modifiers() {
  auto server = UraServer::get_instance();

  // disable virtual keyboard if seat is locked
  if (server->seat->locked && this->virt)
    return;

  server->seat->notify_idle_activity();

  if (!server->seat->locked) {
    // send modifier to im grab
    auto kb_grab = this->get_im_grab();
    if (kb_grab) {
      wlr_input_method_keyboard_grab_v2_set_keyboard(kb_grab, this->keyboard);
      wlr_input_method_keyboard_grab_v2_send_modifiers(
        kb_grab,
        &this->keyboard->modifiers
      );
      return;
    }
  }
  // send modifier to client
  wlr_seat_set_keyboard(server->seat->seat, this->keyboard);
  wlr_seat_keyboard_notify_modifiers(
    server->seat->seat,
    &this->keyboard->modifiers
  );
}

void UraKeyboard::process_key(wlr_keyboard_key_event* event) {
  auto server = UraServer::get_instance();

  // ignore virtual keyboard events if seat is locked
  if (server->seat->locked && this->virt)
    return;

  server->seat->notify_idle_activity();

  // order: tty > keybinding > input_method > client
  // if seat is locked: tty > client

  // switch tty
  uint32_t keycode = event->keycode + 8; // xkeycode = libinput keycode + 8
  auto sym = xkb_state_key_get_one_sym(this->keyboard->xkb_state, keycode);
  auto modifiers = server->seat->get_modifiers();
  auto id = util::construct_keybinding_id(modifiers, sym);

  // With Shift held, xkb reports the shifted keysym (e.g. "#" for Shift+3 on
  // a US layout). Keybindings are normally written with the unshifted key
  // ("super+shift+3"), so keep a fallback ID built from the level-0 keysym.
  auto unshifted_id = id;
  if (modifiers & WLR_MODIFIER_SHIFT) {
    auto layout = xkb_state_key_get_layout(this->keyboard->xkb_state, keycode);
    const xkb_keysym_t* syms = nullptr;
    if (
      layout != XKB_LAYOUT_INVALID
      && xkb_keymap_key_get_syms_by_level(
           this->keyboard->keymap,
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

  auto args = flexible::create_table();
  args.set("id", id);
  args.set(
    "state",
    event->state == WL_KEYBOARD_KEY_STATE_PRESSED ? "pressed" : "released"
  );
  auto results =
    server->lua->emit_hook<std::vector<bool>>("keyboard-key", args);
  if (results
      && std::find(results->begin(), results->end(), false) != results->end())
    return;

  if (event->state == WL_KEYBOARD_KEY_STATE_PRESSED
      && !server->seat->keyboard_shortcuts_inhibited) {
    if (sym >= XKB_KEY_XF86Switch_VT_1 && sym <= XKB_KEY_XF86Switch_VT_12) {
      auto vt = sym - XKB_KEY_XF86Switch_VT_1 + 1;
      wlr_session_change_vt(server->session, vt);
      return;
    }
  }

  if (!server->seat->locked) {
    if (!server->seat->keyboard_shortcuts_inhibited) {
      // exec keybinding
      if (event->state == WL_KEYBOARD_KEY_STATE_PRESSED) {
        if (server->lua->emit_keybinding(id))
          return;
        if (unshifted_id != id && server->lua->emit_keybinding(unshifted_id))
          return;
      } else if (event->state == WL_KEYBOARD_KEY_STATE_RELEASED) {
        // ignore release event in codition
        if (
          server->lua->contains_keybinding(id)
          || (unshifted_id != id && server->lua->contains_keybinding(unshifted_id))
        )
          return;
      }
    }

    // handle input method grab
    auto kb_grab = this->get_im_grab();
    if (kb_grab) {
      wlr_input_method_keyboard_grab_v2_set_keyboard(kb_grab, this->keyboard);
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
  wlr_seat_set_keyboard(server->seat->seat, this->keyboard);
  wlr_seat_keyboard_notify_key(
    server->seat->seat,
    event->time_msec,
    event->keycode,
    event->state
  );
}

wlr_input_method_keyboard_grab_v2* UraKeyboard::get_im_grab() {
  auto server = UraServer::get_instance();
  auto input_method = server->seat->text_input->input_method;
  auto virtual_keyboard =
    wlr_input_device_get_virtual_keyboard(&this->keyboard->base);
  if (!input_method || !input_method->keyboard_grab || (virtual_keyboard &&
                wl_resource_get_client(virtual_keyboard->resource) ==
                wl_resource_get_client(input_method->keyboard_grab->resource))) {
    return nullptr;
  }
  return input_method->keyboard_grab;
}

} // namespace ura
