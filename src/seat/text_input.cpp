#include "seat/text_input.hpp"
#include <algorithm>
#include "internal/wlr_headers.hpp"
#include "protocols/callbacks.hpp"

namespace ura {

void TextInputState::focus_text_input(wlr_surface* surface) {
  auto it = std::find_if(
    this->text_inputs.begin(),
    this->text_inputs.end(),
    [=](auto text_input) {
      return wl_resource_get_client(text_input->resource)
        == wl_resource_get_client(surface->resource);
    }
  );
  if (it != this->text_inputs.end()) {
    auto text_input = *it;
    if (text_input == this->get_active_text_input())
      return;
    else {
      this->unfocus_active_text_input();
      wlr_text_input_v3_send_enter(text_input, surface);
    }
  }
}

void TextInputState::unfocus_active_text_input() {
  auto active_text_input = this->get_active_text_input();
  if (!active_text_input)
    return;
  wlr_text_input_v3_send_leave(active_text_input);
}

wlr_text_input_v3* TextInputState::get_active_text_input() {
  for (auto& text_input : this->text_inputs)
    if (text_input->focused_surface)
      return text_input;
  return nullptr;
}

void TextInputState::send_state(wlr_text_input_v3* text_input) {
  if (
    !this->input_method || !text_input->focused_surface
    || !this->input_method->active
  )
    return;
  wlr_input_method_v2_send_surrounding_text(
    input_method,
    text_input->current.surrounding.text,
    text_input->current.surrounding.cursor,
    text_input->current.surrounding.anchor
  );
  wlr_input_method_v2_send_text_change_cause(
    input_method,
    text_input->current.text_change_cause
  );
  wlr_input_method_v2_send_content_type(
    input_method,
    text_input->current.content_type.hint,
    text_input->current.content_type.purpose
  );
  wlr_input_method_v2_send_done(input_method);
}

namespace text_input {
  void focus(hierro::World& world, wlr_surface* surface) {
    world.resource<TextInputState>().focus_text_input(surface);
  }

  wlr_text_input_v3* active(hierro::World& world) {
    return world.resource<TextInputState>().get_active_text_input();
  }

  void unfocus_active(hierro::World& world) {
    world.resource<TextInputState>().unfocus_active_text_input();
  }

  void send_state(hierro::World& world, wlr_text_input_v3* input) {
    world.resource<TextInputState>().send_state(input);
  }
} // namespace text_input

} // namespace ura

#include "core/runtime_state.hpp"
#include "seat/seat.hpp"
#include "protocols/callbacks.hpp"
#include <wayland-util.h>
#include <algorithm>
#include "core/wl_listeners.hpp"
#include "seat/text_input.hpp"
#include "seat/seat.hpp"
#include "view/client.hpp"
#include "internal/wlr_headers.hpp"
#include "frame/plugin.hpp"
#include "view/view_queries.hpp"
#include "protocols/protocols.hpp"

// TEXT INPUT V3
namespace ura {
// data is a null pointer!
void on_new_text_input(wl_listener* listener, void* data) {
  if (wl_list_empty(&input_protocols_state().text_input_manager->text_inputs))
    return;
  wlr_text_input_v3* text_input = wl_container_of(
    input_protocols_state().text_input_manager->text_inputs.next,
    text_input,
    link
  );

  text_input_state().text_inputs.push_back(text_input);
  wl_listeners().register_callback(
    &text_input->events.enable,
    on_text_input_enable,
    text_input
  );
  wl_listeners().register_callback(
    &text_input->events.disable,
    on_text_input_disable,
    text_input
  );
  wl_listeners().register_callback(
    &text_input->events.commit,
    on_text_input_commit,
    text_input
  );
  wl_listeners().register_callback(
    &text_input->events.destroy,
    on_text_input_destroy,
    text_input
  );
}

void on_text_input_enable(wl_listener* listener, void* data) {
  auto text_input = wl_listeners().fetch<wlr_text_input_v3*>(listener);
  auto input_method = text_input_state().input_method;
  if (input_method) {
    if (!input_method->active)
      wlr_input_method_v2_send_activate(input_method);
    text_input_state().send_state(text_input);
  }
}

void on_text_input_disable(wl_listener* listener, void* data) {
  auto text_input = wl_listeners().fetch<wlr_text_input_v3*>(listener);
  auto input_method = text_input_state().input_method;
  if (input_method) {
    text_input_state().send_state(text_input);
    wlr_input_method_v2_send_deactivate(input_method);
  }
}

void on_text_input_commit(wl_listener* listener, void* data) {
  auto text_input = wl_listeners().fetch<wlr_text_input_v3*>(listener);
  text_input_state().send_state(text_input);
}

void on_text_input_destroy(wl_listener* listener, void* data) {
  auto text_input = wl_listeners().fetch<wlr_text_input_v3*>(listener);
  if (
    text_input_state().input_method
    && text_input == text_input_state().get_active_text_input()
    && text_input_state().input_method->active
  )
    wlr_input_method_v2_send_deactivate(text_input_state().input_method);
  std::erase(text_input_state().text_inputs, text_input);
  wl_listeners().remove(text_input);
}
} // namespace ura

// INPUT METHOD V2
namespace ura {
void on_new_input_method(wl_listener* listener, void* data) {
  auto input_method = static_cast<wlr_input_method_v2*>(data);
  text_input_state().input_method = input_method;
  wl_listeners().register_callback(
    &input_method->events.commit,
    on_input_method_commit,
    input_method
  );
  wl_listeners().register_callback(
    &input_method->events.destroy,
    on_input_method_destroy,
    input_method
  );
  wl_listeners().register_callback(
    &input_method->events.grab_keyboard,
    on_input_method_grab_keyboard,
    input_method
  );
  wl_listeners().register_callback(
    &input_method->events.new_popup_surface,
    on_input_method_new_popup_surface,
    input_method
  );
  if (text_input_state().get_active_text_input())
    wlr_input_method_v2_send_activate(input_method);
}

void on_input_method_destroy(wl_listener* listener, void* data) {
  auto input_method = wl_listeners().fetch<wlr_input_method_v2*>(listener);
  text_input_state().input_method = nullptr;
  wl_listeners().remove(input_method);
  text_input_state().unfocus_active_text_input();
}

void on_input_method_commit(wl_listener* listener, void* data) {
  auto input_method = wl_listeners().fetch<wlr_input_method_v2*>(listener);
  auto active_text_input = text_input_state().get_active_text_input();
  if (!active_text_input)
    return;
  auto& current = input_method->current;
  wlr_text_input_v3_send_preedit_string(
    active_text_input,
    current.preedit.text,
    current.preedit.cursor_begin,
    current.preedit.cursor_end
  );
  wlr_text_input_v3_send_commit_string(active_text_input, current.commit_text);
  wlr_text_input_v3_send_delete_surrounding_text(
    active_text_input,
    current.delete_.before_length,
    current.delete_.after_length
  );
  wlr_text_input_v3_send_done(active_text_input);
}

void on_input_method_grab_keyboard(wl_listener* listener, void* data) {
  auto keyboard_grab = static_cast<wlr_input_method_keyboard_grab_v2*>(data);
  auto keyboard = seat_state().seat->keyboard_state.keyboard;
  wlr_input_method_keyboard_grab_v2_set_keyboard(keyboard_grab, keyboard);
  wl_listeners().register_callback(
    &keyboard_grab->events.destroy,
    on_input_method_grab_keyboard_destroy,
    keyboard_grab
  );
}

// data is a null ptr
void on_input_method_grab_keyboard_destroy(wl_listener* listener, void* data) {
  auto keyboard_grab =
    wl_listeners().fetch<wlr_input_method_keyboard_grab_v2*>(listener);
  auto seat = seat_state().seat;
  if (keyboard_grab->keyboard) {
    wlr_seat_set_keyboard(seat, keyboard_grab->keyboard);
    wlr_seat_keyboard_notify_modifiers(
      seat,
      &keyboard_grab->keyboard->modifiers
    );
  }
  wl_listeners().remove(keyboard_grab);
}

void on_input_method_new_popup_surface(wl_listener* listener, void* data) {
  auto popup_surface = static_cast<wlr_input_popup_surface_v2*>(data);
  auto popup = new InputMethodPopup {};

  popup->popup_surface = popup_surface;
  popup->popup_surface->data = popup;

  auto focused = foreground_client(world());
  if (!focused || focused->type != SurfaceType::Toplevel) {
    delete popup;
    return;
  }
  popup->parent = focused->entity;

  text_input_state().popups.push_back(popup);

  wl_listeners().register_callback(
    &popup_surface->events.destroy,
    on_input_method_popup_surface_destroy,
    popup
  );
  wl_listeners().register_callback(
    &popup_surface->surface->events.map,
    on_input_method_popup_surface_map,
    popup
  );
  wl_listeners().register_callback(
    &popup_surface->surface->events.unmap,
    on_input_method_popup_surface_unmap,
    popup
  );
  wl_listeners().register_callback(
    &popup_surface->surface->events.commit,
    on_input_method_popup_surface_commit,
    popup
  );
}

void on_input_method_popup_surface_destroy(wl_listener* listener, void* data) {
  auto input_popup = wl_listeners().fetch<InputMethodPopup*>(listener);
  wl_listeners().remove(input_popup);
  std::erase(text_input_state().popups, input_popup);
  delete input_popup;
  request_all_output_frames(world(), true);
}

void on_input_method_popup_surface_map(wl_listener* listener, void* data) {
  auto input_popup = wl_listeners().fetch<InputMethodPopup*>(listener);
  auto active_text_input = text_input_state().get_active_text_input();
  if (!active_text_input)
    return;
  input_popup->constrain(active_text_input);
  request_all_output_frames(world(), true);
}

void on_input_method_popup_surface_unmap(wl_listener* listener, void* data) {
  request_all_output_frames(world(), true);
}

void on_input_method_popup_surface_commit(wl_listener* listener, void* data) {
  auto input_popup = wl_listeners().fetch<InputMethodPopup*>(listener);
  if (!input_popup->popup_surface->surface->mapped)
    return;
  auto active_text_input = text_input_state().get_active_text_input();
  if (!active_text_input)
    return;
  input_popup->constrain(active_text_input);
  request_all_output_frames(world(), true);
}

} // namespace ura

#include "protocols/protocols.hpp"

#include <cmath>
#include "seat/text_input.hpp"
#include "view/client.hpp"
#include "view/toplevel.hpp"
#include "internal/wlr_headers.hpp"
#include "frame/plugin.hpp"
#include "view/view_queries.hpp"
#include "view/output.hpp"

namespace ura {

void InputMethodPopup::constrain(wlr_text_input_v3* text_input) {
  auto client = Client::from(text_input->focused_surface);
  if (client.type != SurfaceType::Toplevel)
    return;
  auto parent_entity = client.entity;
  auto* parent = world().registry().try_get<Toplevel>(parent_entity);
  if (!parent)
    return;
  auto cursor_rect = text_input->current.cursor_rectangle;

  auto popup_rect = Rect<int>();

  // transform local coordination to global coordination
  popup_rect.x = cursor_rect.x;
  popup_rect.y = cursor_rect.y + cursor_rect.height;
  popup_rect.width = this->popup_surface->surface->current.width;
  popup_rect.height = this->popup_surface->surface->current.height;

  // constrain to current screen
  auto output_entity = parent->output_entity();
  if (output_entity == entt::null)
    return;
  auto geo = output::logical_geometry(world(), output_entity);
  auto parent_bounds = parent->node().bounds;
  auto parent_x = static_cast<int>(std::lround(parent_bounds.x));
  auto parent_y = static_cast<int>(std::lround(parent_bounds.y));
  auto avaliable_right =
    geo.x + geo.width - (parent_x + popup_rect.x + popup_rect.width);
  auto avaliable_bottom =
    geo.y + geo.height - (parent_y + popup_rect.y + popup_rect.height);
  if (avaliable_right < 0)
    popup_rect.x = geo.x + geo.width - popup_rect.width - parent_x;
  if (avaliable_bottom < 0)
    popup_rect.y -= cursor_rect.height + popup_rect.height;

  wlr_input_popup_surface_v2_send_text_input_rectangle(
    this->popup_surface,
    &cursor_rect
  );

  if (this->geometry != popup_rect) {
    this->geometry = popup_rect;
    request_all_output_frames(world(), true);
  }
}
} // namespace ura
