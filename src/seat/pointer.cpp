#include "seat/pointer.hpp"
#include <libinput.h>
#include "core/wlr_headers.hpp"
#include "view/protocols.hpp"
#include "core/entity.hpp"
#include "core/app.hpp"
#include "seat/seat.hpp"
#include "core/wlr.hpp"
#include "seat/cursor.hpp"

namespace ura {

void Pointer::init(wlr_input_device* device) {
  this->handle = wlr_pointer_from_input_device(device);
  if (this->handle)
    this->handle->data = entity_to_userdata(this->entity);
  this->apply_config();
  auto* world = this->world;
  auto entity = this->entity;
  this->listeners.connect(&device->events.destroy, [world, entity] {
    if (auto* self = world->try_get_mut<Pointer>(entity)) {
      if (self->handle)
        self->handle->data = nullptr;
      self->listeners = wlr::SignalGroup {};
    }
    destroy_entity(*world, entity);
    world->resource<SeatState>().update_capability();
  });
}

void Pointer::apply_config() {
  auto* device = this->device();
  if (!device)
    return;
  auto& seat = this->world->resource<SeatState>();

  if (libinput_device_config_tap_get_finger_count(device) > 0) {
    // Touchpad.
    if (seat.touchpad_tap_to_click) {
      libinput_device_config_tap_set_enabled(
        device,
        *seat.touchpad_tap_to_click
          ? LIBINPUT_CONFIG_TAP_ENABLED
          : LIBINPUT_CONFIG_TAP_DISABLED
      );
    }
    if (seat.touchpad_natural_scroll) {
      libinput_device_config_scroll_set_natural_scroll_enabled(
        device,
        *seat.touchpad_natural_scroll ? 1 : 0
      );
    }
    if (seat.touchpad_disable_while_typing) {
      libinput_device_config_dwt_set_enabled(
        device,
        *seat.touchpad_disable_while_typing
          ? LIBINPUT_CONFIG_DWT_ENABLED
          : LIBINPUT_CONFIG_DWT_DISABLED
      );
    }
    if (seat.touchpad_accel_speed) {
      libinput_device_config_accel_set_speed(device, *seat.touchpad_accel_speed);
    }
    return;
  }

  // Plain pointer.
  if (seat.pointer_accel_speed)
    libinput_device_config_accel_set_speed(device, *seat.pointer_accel_speed);
  if (!seat.pointer_accel_profile.empty()) {
    libinput_device_config_accel_set_profile(
      device,
      seat.pointer_accel_profile == "flat"
        ? LIBINPUT_CONFIG_ACCEL_PROFILE_FLAT
        : LIBINPUT_CONFIG_ACCEL_PROFILE_ADAPTIVE
    );
  }
  if (seat.pointer_natural_scroll) {
    libinput_device_config_scroll_set_natural_scroll_enabled(
      device,
      *seat.pointer_natural_scroll ? 1 : 0
    );
  }
}

std::optional<std::string> Pointer::name() {
  auto device = this->device();
  if (!device)
    return {};
  return libinput_device_get_name(device);
}

libinput_device* Pointer::device() {
  auto device = &this->handle->base;
  if (!wlr_input_device_is_libinput(device))
    return nullptr;
  return wlr_libinput_get_device_handle(device);
}

namespace pointer {
  void
  init(hierro::World& world, entt::entity entity, wlr_input_device* device) {
    world.get_mut<Pointer>(entity).init(device);
  }

  void apply_config(hierro::World& world, entt::entity entity) {
    world.get_mut<Pointer>(entity).apply_config();
  }

  std::optional<std::string> name(hierro::World& world, entt::entity entity) {
    return world.get_mut<Pointer>(entity).name();
  }

  void sync_constraint(hierro::World& world) {
    auto* state = world.try_resource<InputProtocolsState>();
    auto* seat = world.try_resource<SeatState>();
    if (!state || !state->pointer_constraints || !seat || !seat->seat)
      return;

    wlr_surface* focused =
      seat->locked ? nullptr : seat->seat->pointer_state.focused_surface;
    wlr_pointer_constraint_v1* next = focused
      ? wlr_pointer_constraints_v1_constraint_for_surface(
          state->pointer_constraints,
          focused,
          seat->seat
        )
      : nullptr;

    // A constraint whose destroy signal already fired must never be
    // posted to again: during client teardown its resource may be
    // mid-destruction (posting can crash inside wl_resource_post_event)
    // even though the struct lingers until wlroots frees it. This also
    // covers the still-linked dying constraint that
    // constraint_for_surface() can return while its destroy signal is
    // being emitted.
    if (next && state->dead_constraints.contains(next))
      next = nullptr;
    if (state->active_constraint == next)
      return;
    if (auto* prev = state->active_constraint;
        prev && !state->dead_constraints.contains(prev) && prev->resource
        && prev->surface && prev->surface->mapped)
      wlr_pointer_constraint_v1_send_deactivated(prev);
    state->active_constraint = next;
    if (next)
      wlr_pointer_constraint_v1_send_activated(next);
  }
} // namespace pointer

} // namespace ura

namespace ura {

namespace {

  void handle_pointer_constraints_new_constraint(
    hierro::World& world,
    wlr_pointer_constraint_v1* constraint
  ) {
    auto* state = &world.resource<InputProtocolsState>();
    auto& signals = state->constraints[constraint];
    signals.connect(&constraint->events.set_region, [&world] {
      pointer::sync_constraint(world);
    });
    signals.connect(&constraint->events.destroy, [&world, constraint] {
      auto* state = world.try_resource<InputProtocolsState>();
      if (state) {
        state->dead_constraints.insert(constraint);
        if (state->active_constraint == constraint)
          state->active_constraint = nullptr;
        state->constraints.erase(constraint);
      }
      pointer::sync_constraint(world);
      if (state)
        state->dead_constraints.erase(constraint);
    });
    pointer::sync_constraint(world);
  }

  void handle_new_virtual_pointer(
    hierro::World& world,
    wlr_virtual_pointer_v1_new_pointer_event* event
  ) {
    auto virtual_pointer = event->new_pointer;
    auto device = &virtual_pointer->pointer.base;
    auto entity = spawn_entity(world);
    auto& pointer = (world).emplace<Pointer>(entity);
    pointer.entity = entity;
    pointer.virt = true;
    pointer.world = &world;
    pointer.init(device);
    world.resource<CursorState>().attach_device(device);
    world.resource<SeatState>().update_capability();
  }

} // namespace

namespace pointer {

  void install_protocols(hierro::World& world, InputProtocolsState& state) {
    state.signals.connect<wlr_pointer_constraint_v1>(
      &state.pointer_constraints->events.new_constraint,
      [&world](wlr_pointer_constraint_v1* constraint) {
        handle_pointer_constraints_new_constraint(world, constraint);
      }
    );
    state.signals.connect<wlr_virtual_pointer_v1_new_pointer_event>(
      &state.virtual_pointer_manager->events.new_virtual_pointer,
      [&world](wlr_virtual_pointer_v1_new_pointer_event* event) {
        handle_new_virtual_pointer(world, event);
      }
    );
  }

} // namespace pointer

} // namespace ura
