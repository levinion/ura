#include "seat/pointer.hpp"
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
    world.registry().get<Pointer>(entity).init(device);
  }

  std::optional<std::string> name(hierro::World& world, entt::entity entity) {
    return world.registry().get<Pointer>(entity).name();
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
    auto activate = [&world, constraint] {
      auto* state = world.try_resource<InputProtocolsState>();
      auto* seat = world.try_resource<SeatState>();
      if (
        !state || !seat || !seat->seat || !constraint->surface
        || constraint->surface != seat->seat->pointer_state.focused_surface
      )
        return;
      if (state->active_constraint == constraint)
        return;
      if (state->active_constraint)
        wlr_pointer_constraint_v1_send_deactivated(state->active_constraint);
      state->active_constraint = constraint;
      wlr_pointer_constraint_v1_send_activated(constraint);
    };

    auto& signals = state->constraints[constraint];
    signals.connect(&constraint->events.set_region, activate);
    signals.connect(&constraint->events.destroy, [&world, constraint] {
      auto* state = world.try_resource<InputProtocolsState>();
      if (!state)
        return;
      if (state->active_constraint == constraint)
        state->active_constraint = nullptr;
      state->constraints.erase(constraint);
    });
    activate();
  }

  void handle_new_virtual_pointer(
    hierro::World& world,
    wlr_virtual_pointer_v1_new_pointer_event* event
  ) {
    auto virtual_pointer = event->new_pointer;
    auto device = &virtual_pointer->pointer.base;
    auto entity = spawn_entity(world);
    auto& pointer = (world).registry().emplace<Pointer>(entity);
    pointer.entity = entity;
    pointer.virt = true;
    pointer.world = &world;
    pointer.init(device);
    world.resource<CursorState>().attach_device(device);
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
