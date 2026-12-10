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

  void init(wlr_input_device* device);
  void set_repeat(int rate, int delay);
  void process_modifiers();
  void process_key(wlr_keyboard_key_event* event);
  wlr_input_method_keyboard_grab_v2* get_im_grab();
};

namespace keyboard {
  void
  init(hierro::World& world, entt::entity entity, wlr_input_device* device);
  void
  set_repeat(hierro::World& world, entt::entity entity, int rate, int delay);
  void process_modifiers(hierro::World& world, entt::entity entity);
  void process_key(
    hierro::World& world,
    entt::entity entity,
    wlr_keyboard_key_event* event
  );
  void install_protocols(hierro::World& world, InputProtocolsState& state);
} // namespace keyboard

} // namespace ura
