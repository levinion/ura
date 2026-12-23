#include "seat/text_input.hpp"
#include <algorithm>
#include "core/wlr_headers.hpp"
#include "view/protocols.hpp"
#include "core/app.hpp"
#include "seat/seat.hpp"
#include <wayland-util.h>
#include "core/wlr.hpp"
#include "view/client.hpp"
#include "view/output.hpp"
#include "render/plugin.hpp"
#include "view/layer_shell.hpp"
#include "view/toplevel.hpp"

namespace ura {

namespace {

  void handle_new_text_input(
    hierro::World& world,
    wlr_text_input_v3* text_input
  );
  void handle_new_input_method(
    hierro::World& world,
    wlr_input_method_v2* input_method
  );

} // namespace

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

void TextInputState::deactivate_input_method() {
  // Clear held modifiers on any live IME keyboard grab so a modifier pressed
  // before lock (e.g. Ctrl+... lock hotkey) cannot stay stuck in the IME
  // after unlock while keyboard events bypass the grab.
  wlr_keyboard_modifiers cleared {};
  for (auto& [keyboard_grab, signals] : this->keyboard_grabs) {
    (void)signals;
    if (keyboard_grab && keyboard_grab->resource)
      wlr_input_method_keyboard_grab_v2_send_modifiers(
        keyboard_grab,
        &cleared
      );
  }
  if (this->input_method && this->input_method->active)
    wlr_input_method_v2_send_deactivate(this->input_method);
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

} // namespace ura

// TEXT INPUT V3
namespace ura {

namespace {

  void handle_new_text_input(
    hierro::World& world,
    wlr_text_input_v3* text_input
  ) {
    if (!text_input)
      return;

    auto& state = world.resource<TextInputState>();
    state.text_inputs.push_back(text_input);
    auto& signals = state.text_input_signals[text_input];
    signals.connect(&text_input->events.enable, [&world, text_input] {
      auto* seat = world.try_resource<SeatState>();
      if (seat && seat->locked)
        return;
      auto input_method = world.resource<TextInputState>().input_method;
      if (input_method) {
        if (!input_method->active)
          wlr_input_method_v2_send_activate(input_method);
        world.resource<TextInputState>().send_state(text_input);
      }
    });
    signals.connect(&text_input->events.disable, [&world, text_input] {
      auto input_method = world.resource<TextInputState>().input_method;
      if (input_method) {
        world.resource<TextInputState>().send_state(text_input);
        wlr_input_method_v2_send_deactivate(input_method);
      }
    });
    signals.connect(&text_input->events.commit, [&world, text_input] {
      world.resource<TextInputState>().send_state(text_input);
    });
    // If the surface this text input belongs to already has keyboard
    // focus, enter it now instead of waiting for the next focus change.
    if (
      auto* seat = world.try_resource<SeatState>();
      seat && !seat->locked && seat->seat
      && seat->seat->keyboard_state.focused_surface
      && wl_resource_get_client(text_input->resource)
        == wl_resource_get_client(
             seat->seat->keyboard_state.focused_surface->resource
           )
      && !state.get_active_text_input()
    ) {
      state.focus_text_input(seat->seat->keyboard_state.focused_surface);
    }
    signals.connect(&text_input->events.destroy, [&world, text_input] {
      auto& state = world.resource<TextInputState>();
      if (
        state.input_method && text_input == state.get_active_text_input()
        && state.input_method->active
      )
        wlr_input_method_v2_send_deactivate(state.input_method);
      std::erase(state.text_inputs, text_input);
      state.text_input_signals.erase(text_input);
    });
  }

  void handle_new_input_method(
    hierro::World& world,
    wlr_input_method_v2* input_method
  ) {
    auto& state = world.resource<TextInputState>();
    if (state.input_method && state.input_method != input_method) {
      state.input_method_signals = wlr::SignalGroup {};
      state.unfocus_active_text_input();
    }
    state.input_method = input_method;
    auto& signals = state.input_method_signals;
    signals.connect(&input_method->events.commit, [&world, input_method] {
      auto active_text_input =
        world.resource<TextInputState>().get_active_text_input();
      if (!active_text_input)
        return;
      auto& current = input_method->current;
      if (current.preedit.text) {
        wlr_text_input_v3_send_preedit_string(
          active_text_input,
          current.preedit.text,
          current.preedit.cursor_begin,
          current.preedit.cursor_end
        );
      }
      if (current.commit_text) {
        wlr_text_input_v3_send_commit_string(
          active_text_input,
          current.commit_text
        );
      }
      if (current.delete_.before_length || current.delete_.after_length) {
        wlr_text_input_v3_send_delete_surrounding_text(
          active_text_input,
          current.delete_.before_length,
          current.delete_.after_length
        );
      }
      wlr_text_input_v3_send_done(active_text_input);
    });
    signals.connect(&input_method->events.destroy, [&world, input_method] {
      auto& state = world.resource<TextInputState>();
      if (state.input_method == input_method)
        state.input_method = nullptr;
      state.input_method_signals = wlr::SignalGroup {};
      state.unfocus_active_text_input();
    });
    signals.connect<wlr_input_method_keyboard_grab_v2>(
      &input_method->events.grab_keyboard,
      [&world](wlr_input_method_keyboard_grab_v2* keyboard_grab) {
        auto keyboard =
          world.resource<SeatState>().seat->keyboard_state.keyboard;
        wlr_input_method_keyboard_grab_v2_set_keyboard(keyboard_grab, keyboard);
        auto& signals =
          world.resource<TextInputState>().keyboard_grabs[keyboard_grab];
        signals.connect(
          &keyboard_grab->events.destroy,
          [&world, keyboard_grab] {
            auto* seat_state = world.try_resource<SeatState>();
            if (
              seat_state && !seat_state->locked && seat_state->seat
              && keyboard_grab->keyboard
            ) {
              wlr_seat_set_keyboard(seat_state->seat, keyboard_grab->keyboard);
              wlr_seat_keyboard_notify_modifiers(
                seat_state->seat,
                &keyboard_grab->keyboard->modifiers
              );
            }
            world.resource<TextInputState>().keyboard_grabs.erase(
              keyboard_grab
            );
          }
        );
      }
    );
    signals.connect<wlr_input_popup_surface_v2>(
      &input_method->events.new_popup_surface,
      [&world](wlr_input_popup_surface_v2* popup_surface) {
        auto popup = std::make_unique<InputMethodPopup>();
        popup->world = &world;
        popup->popup_surface = popup_surface;
        popup->popup_surface->data = popup.get();

        // IME popups belong to the keyboard-focused window, not whatever is
        // under the cursor.
        auto focused = world.resource<SeatState>().focused_client();
        if (!focused || !focused->surface) {
          auto* active_text_input =
            world.resource<TextInputState>().get_active_text_input();
          if (active_text_input && active_text_input->focused_surface) {
            auto from_text_input =
              Client::from(world, active_text_input->focused_surface);
            if (from_text_input.surface)
              focused = from_text_input;
          }
        }
        if (!focused || focused->type != SurfaceType::Toplevel) {
          popup_surface->data = nullptr;
          return;
        }
        popup->parent = focused->entity;
        auto* raw = popup.get();
        world.resource<TextInputState>().popups.push_back(std::move(popup));

        raw->signals.connect(&popup_surface->events.destroy, [&world, raw] {
          auto& popups = world.resource<TextInputState>().popups;
          if (raw->popup_surface)
            raw->popup_surface->data = nullptr;
          std::erase_if(popups, [raw](const auto& value) {
            return value.get() == raw;
          });
          request_all_output_frames(world);
        });
        raw->signals.connect(
          &popup_surface->surface->events.map,
          [&world, raw] {
            auto active_text_input =
              world.resource<TextInputState>().get_active_text_input();
            if (!active_text_input)
              return;
            raw->constrain(active_text_input);
            request_all_output_frames(world);
          }
        );
        raw->signals.connect(&popup_surface->surface->events.unmap, [&world] {
          request_all_output_frames(world);
        });
        raw->signals.connect(
          &popup_surface->surface->events.commit,
          [&world, raw] {
            if (!raw->popup_surface->surface->mapped)
              return;
            auto active_text_input =
              world.resource<TextInputState>().get_active_text_input();
            if (!active_text_input)
              return;
            raw->constrain(active_text_input);
            request_all_output_frames(world);
          }
        );
      }
    );
    if (world.resource<TextInputState>().get_active_text_input())
      wlr_input_method_v2_send_activate(input_method);
  }

} // namespace

void InputMethodPopup::constrain(wlr_text_input_v3* text_input) {
  if (!text_input || !text_input->focused_surface)
    return;
  auto client = Client::from(*this->world, text_input->focused_surface);
  if (client.type != SurfaceType::Toplevel)
    return;
  auto parent_entity = client.entity;
  auto* parent = this->world->try_get_mut<Toplevel>(parent_entity);
  if (!parent)
    return;
  auto cursor_rect = text_input->current.cursor_rectangle;

  auto popup_rect = Rect<int>();
  popup_rect.x = cursor_rect.x;
  popup_rect.y = cursor_rect.y + cursor_rect.height;
  popup_rect.width = this->popup_surface->surface->current.width;
  popup_rect.height = this->popup_surface->surface->current.height;

  auto output_entity = parent->output_entity();
  if (output_entity == entt::null)
    return;
  auto geo = output::logical_geometry(*this->world, output_entity);
  auto parent_bounds = parent->node().bounds;
  auto parent_x = static_cast<int>(std::lround(parent_bounds.x));
  auto parent_y = static_cast<int>(std::lround(parent_bounds.y));
  auto available_right =
    geo.x + geo.width - (parent_x + popup_rect.x + popup_rect.width);
  auto available_bottom =
    geo.y + geo.height - (parent_y + popup_rect.y + popup_rect.height);
  if (available_right < 0)
    popup_rect.x = geo.x + geo.width - popup_rect.width - parent_x;
  if (available_bottom < 0)
    popup_rect.y -= cursor_rect.height + popup_rect.height;

  wlr_input_popup_surface_v2_send_text_input_rectangle(
    this->popup_surface,
    &cursor_rect
  );

  if (this->geometry != popup_rect) {
    this->geometry = popup_rect;
    request_all_output_frames(*this->world);
  }
}

namespace text_input {

  void install_protocols(hierro::World& world, InputProtocolsState& state) {
    state.signals.connect<wlr_text_input_v3>(
      &state.text_input_manager->events.new_text_input,
      [&world](wlr_text_input_v3* text_input) {
        handle_new_text_input(world, text_input);
      }
    );
    state.signals.connect<wlr_input_method_v2>(
      &state.input_method_manager->events.new_input_method,
      [&world](wlr_input_method_v2* input_method) {
        handle_new_input_method(world, input_method);
      }
    );
  }

} // namespace text_input

} // namespace ura
