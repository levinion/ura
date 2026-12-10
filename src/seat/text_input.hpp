#pragma once

#include <memory>
#include <unordered_map>
#include <vector>
#include <entt/entt.hpp>
#include "core/wlr.hpp"
#include "core/entity.hpp"
#include "util/rect.hpp"
#include "core/wlr_fwd.hpp"

namespace ura {

struct InputProtocolsState;

struct InputMethodPopup {
  hierro::World* world = nullptr;
  wlr::SignalGroup signals;
  wlr_input_popup_surface_v2* popup_surface = nullptr;
  entt::entity parent = entt::null;
  Rect<int> geometry = { 0, 0, 0, 0 };
  void constrain(wlr_text_input_v3* text_input);
};

struct TextInputState {
  hierro::World* world = nullptr;
  wlr::SignalGroup signals;
  std::unordered_map<wlr_text_input_v3*, wlr::SignalGroup> text_input_signals;
  wlr::SignalGroup input_method_signals;
  std::unordered_map<wlr_input_method_keyboard_grab_v2*, wlr::SignalGroup>
    keyboard_grabs;
  std::vector<wlr_text_input_v3*> text_inputs;
  wlr_input_method_v2* input_method = nullptr;
  std::vector<std::unique_ptr<InputMethodPopup>> popups;

  void focus_text_input(wlr_surface* surface);
  wlr_text_input_v3* get_active_text_input();
  void send_state(wlr_text_input_v3* text_input);
  void unfocus_active_text_input();
};

namespace text_input {
  void focus(hierro::World& world, wlr_surface* surface);
  wlr_text_input_v3* active(hierro::World& world);
  void unfocus_active(hierro::World& world);
  void send_state(hierro::World& world, wlr_text_input_v3* text_input);
  void install_protocols(hierro::World& world, InputProtocolsState& state);
} // namespace text_input

} // namespace ura
