#include "seat/pointer.hpp"
#include "internal/wlr_headers.hpp"
#include "protocols/callbacks.hpp"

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

#include "protocols/callbacks.hpp"
#include "core/entity.hpp"
#include "core/runtime_state.hpp"
#include "seat/seat.hpp"
#include "core/wl_listeners.hpp"
#include "seat/pointer.hpp"
#include "seat/seat.hpp"
#include "seat/cursor.hpp"
#include "internal/wlr_headers.hpp"

namespace ura {

// TODO: impl pointer constraints protocol
void on_pointer_constraints_new_constraint(wl_listener* listener, void* data) {
  auto constraint = static_cast<wlr_pointer_constraint_v1*>(data);
  wl_listeners().register_callback(
    &constraint->events.set_region,
    on_pointer_constraints_constraint_set_region,
    constraint
  );
  wl_listeners().register_callback(
    &constraint->events.destroy,
    on_pointer_constraints_constraint_destroy,
    constraint
  );
}

// TODO: impl pointer_constraint
void on_pointer_constraints_constraint_set_region(
  wl_listener* listener,
  void* data
) {}

void on_pointer_constraints_constraint_destroy(
  wl_listener* listener,
  void* data
) {
  auto constraint = wl_listeners().fetch<wlr_pointer_constraint_v1*>(listener);
  wl_listeners().remove(constraint);
}

void on_new_virtual_pointer(wl_listener* listener, void* data) {
  auto event = static_cast<wlr_virtual_pointer_v1_new_pointer_event*>(data);
  auto virtual_pointer = event->new_pointer;
  auto device = &virtual_pointer->pointer.base;
  auto entity = world().spawn();
  world().registry().emplace<LuaUserdata>(entity);
  auto& pointer = world().registry().emplace<Pointer>(entity);
  pointer.entity = entity;
  pointer.virt = true;
  pointer.init(device);
  cursor_state().attach_device(device);
}
} // namespace ura
