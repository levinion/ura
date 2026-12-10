#include "view/protocols.hpp"
#include "core/app.hpp"
#include "lua/lua.hpp"
#include "seat/seat.hpp"
#include "core/app.hpp"
#include "core/wlr.hpp"
#include "lua/lua.hpp"
#include "seat/seat.hpp"
#include "seat/text_input.hpp"
#include "util/flexible.hpp"
#include "util/keybinding.hpp"
#include "seat/keyboard.hpp"
#include <wayland-server-protocol.h>
#include "core/wlr_headers.hpp"
#include "view/protocols.hpp"

namespace ura {

void on_keyboard_modifiers(hierro::World& world, entt::entity entity);
void on_keyboard_key(
  hierro::World& world,
  entt::entity entity,
  wlr_keyboard_key_event* event
);
void on_keyboard_destroy(hierro::World& world, entt::entity entity);

void Keyboard::set_repeat(int rate, int delay) {
  wlr_keyboard_set_repeat_info(this->handle, rate, delay);
}

void Keyboard::init(wlr_input_device* device) {
  auto keyboard = wlr_keyboard_from_input_device(device);
  this->handle = keyboard;
  keyboard->data = entity_to_userdata(this->entity);
  auto data = entity_to_userdata(this->entity);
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
  auto entity = this->entity;
  this->listeners.connect(
    &keyboard->events.modifiers,
    [entity, world = this->world] { on_keyboard_modifiers(*world, entity); }
  );
  this->listeners.connect<wlr_keyboard_key_event>(
    &keyboard->events.key,
    [entity, world = this->world](wlr_keyboard_key_event* event) {
      on_keyboard_key(*world, entity, event);
    }
  );
  this->listeners.connect(
    &device->events.destroy,
    [entity, world = this->world] { on_keyboard_destroy(*world, entity); }
  );
  // attach this keyboard to seat
  wlr_seat_set_keyboard(this->world->resource<SeatState>().seat, keyboard);
}

void Keyboard::process_modifiers() {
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

  auto args = flexible::create_table();
  args.set("id", id);
  args.set(
    "state",
    event->state == WL_KEYBOARD_KEY_STATE_PRESSED ? "pressed" : "released"
  );
  auto results = this->world->resource<LuaState>()
                   .lua->emit_hook<std::vector<bool>>("keyboard-key", args);
  if (
    results
    && std::find(results->begin(), results->end(), false) != results->end()
  )
    return;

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

  if (!this->world->resource<SeatState>().locked) {
    if (!this->world->resource<SeatState>().keyboard_shortcuts_inhibited) {
      // exec keybinding
      if (event->state == WL_KEYBOARD_KEY_STATE_PRESSED) {
        if (this->world->resource<LuaState>().lua->emit_keybinding(id))
          return;
        if (
          unshifted_id != id
          && this->world->resource<LuaState>().lua->emit_keybinding(
            unshifted_id
          )
        )
          return;
      } else if (event->state == WL_KEYBOARD_KEY_STATE_RELEASED) {
        // ignore release event in codition
        if (
          this->world->resource<LuaState>().lua->contains_keybinding(id)
          || (unshifted_id != id && this->world->resource<LuaState>().lua->contains_keybinding(unshifted_id))
        )
          return;
      }
    }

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
    world.registry().get<Keyboard>(entity).init(device);
  }

  void
  set_repeat(hierro::World& world, entt::entity entity, int rate, int delay) {
    world.registry().get<Keyboard>(entity).set_repeat(rate, delay);
  }

  void process_modifiers(hierro::World& world, entt::entity entity) {
    world.registry().get<Keyboard>(entity).process_modifiers();
  }

  void process_key(
    hierro::World& world,
    entt::entity entity,
    wlr_keyboard_key_event* event
  ) {
    world.registry().get<Keyboard>(entity).process_key(event);
  }
} // namespace keyboard

} // namespace ura

#include "core/entity.hpp"
#include "core/app.hpp"
#include "seat/seat.hpp"
#include "view/protocols.hpp"
#include "core/wlr.hpp"
#include "seat/seat.hpp"
#include "seat/keyboard.hpp"
#include "core/wlr_headers.hpp"

namespace ura {

void on_keyboard_modifiers(hierro::World& world, entt::entity entity) {
  if (auto* keyboard = (world).registry().try_get<Keyboard>(entity))
    keyboard->process_modifiers();
}

void on_keyboard_key(
  hierro::World& world,
  entt::entity entity,
  wlr_keyboard_key_event* event
) {
  auto* keyboard = (world).registry().try_get<Keyboard>(entity);
  if (keyboard)
    keyboard->process_key(event);
}

void on_keyboard_destroy(hierro::World& world, entt::entity entity) {
  if (auto* keyboard = (world).registry().try_get<Keyboard>(entity))
    keyboard->listeners = wlr::SignalGroup {};
  destroy_entity(world, entity);
  world.resource<SeatState>().update_capability();
}

void on_new_virtual_keyboard(
  hierro::World& world,
  wlr_virtual_keyboard_v1* virtual_keyboard
) {
  auto device = &virtual_keyboard->keyboard.base;
  auto entity = spawn_lua_entity(world);
  auto& keyboard = (world).registry().emplace<Keyboard>(entity);
  keyboard.entity = entity;
  keyboard.virt = true;
  keyboard.world = &world;
  keyboard.init(device);
}

void on_new_keyboard_shortcuts_inhibitor(
  hierro::World& world,
  wlr_keyboard_shortcuts_inhibitor_v1* inhibitor
) {
  auto& signals =
    world.resource<InputProtocolsState>().shortcuts_inhibitors[inhibitor];
  signals.connect(&inhibitor->events.destroy, [&world, inhibitor] {
    wlr_keyboard_shortcuts_inhibitor_v1_deactivate(inhibitor);
    world.resource<SeatState>().keyboard_shortcuts_inhibited = false;
    world.resource<InputProtocolsState>().shortcuts_inhibitors.erase(inhibitor);
  });
  wlr_keyboard_shortcuts_inhibitor_v1_activate(inhibitor);
  world.resource<SeatState>().keyboard_shortcuts_inhibited = true;
}

} // namespace ura
