#include "core/entity.hpp"
#include "core/runtime_state.hpp"
#include "seat/seat_state.hpp"
#include "core/callback.hpp"
#include "core/runtime.hpp"
#include "seat/seat.hpp"
#include "seat/keyboard.hpp"
#include "internal/wlr_headers.hpp"

namespace ura {

namespace {
  entt::entity keyboard_entity(wl_listener* listener) {
    return entity_from_userdata(
      runtime_state().runtime->fetch<void*>(listener)
    );
  }
} // namespace

void on_keyboard_modifiers(wl_listener* listener, void* data) {
  (void)data;
  auto entity = keyboard_entity(listener);
  if (auto* keyboard = world().registry().try_get<Keyboard>(entity))
    keyboard->process_modifiers();
}

void on_keyboard_key(wl_listener* listener, void* data) {
  auto entity = keyboard_entity(listener);
  auto* keyboard = world().registry().try_get<Keyboard>(entity);
  if (keyboard)
    keyboard->process_key(static_cast<wlr_keyboard_key_event*>(data));
}

void on_keyboard_destroy(struct wl_listener* listener, void* data) {
  (void)data;
  auto entity = keyboard_entity(listener);
  runtime_state().runtime->remove(entity_to_userdata(entity));
  entity_registry().destroy(entity);
  seat_state().update_capability();
}

void on_new_virtual_keyboard(wl_listener* listener, void* data) {
  (void)listener;
  auto virtual_keyboard = static_cast<wlr_virtual_keyboard_v1*>(data);
  auto device = &virtual_keyboard->keyboard.base;
  auto entity = world().spawn();
  world().registry().emplace<LuaUserdata>(entity);
  auto& keyboard = world().registry().emplace<Keyboard>(entity);
  keyboard.entity = entity;
  keyboard.virt = true;
  keyboard.init(device);
}

void on_new_keyboard_shortcuts_inhibitor(wl_listener* listener, void* data) {
  auto inhibitor = static_cast<wlr_keyboard_shortcuts_inhibitor_v1*>(data);
  runtime_state().runtime->register_callback(
    &inhibitor->events.destroy,
    on_keyboard_shortcuts_inhibitor_destroy,
    inhibitor
  );
  wlr_keyboard_shortcuts_inhibitor_v1_activate(inhibitor);
  seat_state().keyboard_shortcuts_inhibited = true;
}

void on_keyboard_shortcuts_inhibitor_destroy(
  wl_listener* listener,
  void* data
) {
  auto inhibitor =
    runtime_state().runtime->fetch<wlr_keyboard_shortcuts_inhibitor_v1*>(
      listener
    );
  wlr_keyboard_shortcuts_inhibitor_v1_deactivate(inhibitor);
  seat_state().keyboard_shortcuts_inhibited = false;
  runtime_state().runtime->remove(inhibitor);
}

} // namespace ura
