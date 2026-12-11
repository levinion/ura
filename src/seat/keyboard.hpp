#pragma once

#include "core/entity.hpp"
#include "core/wlr_fwd.hpp"
#include "core/wlr.hpp"

namespace ura {

struct InputProtocolsState;

struct Keyboard {
  hierro::World* world = nullptr;
  wlr::SignalGroup listeners;
  entt::entity entity = entt::null;
  wlr_keyboard* handle = nullptr;
  bool virt = false;
  // Keybinding repeat timer for a { repeat: true } keyboard binding.
  wlr::Timer keybind_timer;
  uint64_t repeated_keybind_id = 0;
  int keybind_repeat_rate = 0;
  int keybind_repeat_delay = 0;

  void init(wlr_input_device* device);
  void set_repeat(int rate, int delay);
  void apply_config();
  void start_keybind_repeat(uint64_t id, int rate, int delay);
  void maybe_start_keybind_repeat(uint64_t id);
  void stop_keybind_repeat();
  void process_modifiers();
  void process_key(wlr_keyboard_key_event* event);
  wlr_input_method_keyboard_grab_v2* get_im_grab();
};

namespace keyboard {
  void
  init(hierro::World& world, entt::entity entity, wlr_input_device* device);
  void
  set_repeat(hierro::World& world, entt::entity entity, int rate, int delay);
  void apply_config(hierro::World& world, entt::entity entity);
  void process_modifiers(hierro::World& world, entt::entity entity);
  void process_key(
    hierro::World& world,
    entt::entity entity,
    wlr_keyboard_key_event* event
  );
  void sync_shortcuts_inhibitor(hierro::World& world);
  void handle_new_virtual_keyboard(
    hierro::World& world,
    wlr_virtual_keyboard_v1* virtual_keyboard
  );
  void install_protocols(hierro::World& world, InputProtocolsState& state);
} // namespace keyboard

} // namespace ura
