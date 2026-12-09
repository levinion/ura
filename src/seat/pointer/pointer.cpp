#include "seat/pointer.hpp"
#include "internal/wlr_headers.hpp"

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
