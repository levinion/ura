#pragma once

#include <vector>

#include <entt/entt.hpp>

#include "core/world_context.hpp"
#include "util/rect.hpp"
#include "wlr_fwd.hpp"

namespace ura {

struct UraInputMethodPopup {
  wlr_input_popup_surface_v2* popup_surface = nullptr;
  entt::entity parent = entt::null;
  Rect<int> geometry = { 0, 0, 0, 0 };
  void constrain(wlr_text_input_v3* text_input);
};

struct TextInputState {
  std::vector<wlr_text_input_v3*> text_inputs;
  wlr_input_method_v2* input_method = nullptr;
  std::vector<UraInputMethodPopup*> popups;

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
} // namespace text_input

inline TextInputState& text_input_state() {
  return resource<TextInputState>();
}

} // namespace ura
