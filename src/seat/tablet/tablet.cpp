#include "seat/tablet.hpp"
#include "seat/seat.hpp"
#include "core/wl_callbacks.hpp"
#include "core/runtime_state.hpp"
#include "seat/seat_state.hpp"
#include "core/wl_listeners.hpp"
#include "internal/wlr_headers.hpp"

namespace ura {

void Tablet::init(wlr_input_device* device) {
  this->handle = wlr_tablet_from_input_device(device);
  this->tablet_v2 =
    wlr_tablet_create(seat_state().tablet_manager, seat_state().seat, device);
  auto data = entity_to_userdata(this->entity);
  if (this->handle) {
    this->handle->data = data;
    wl_listeners().register_callback(
      &this->handle->events.tip,
      on_tablet_tip,
      data
    );
    wl_listeners().register_callback(
      &this->handle->events.axis,
      on_tablet_axis,
      data
    );
    wl_listeners().register_callback(
      &this->handle->events.button,
      on_tablet_button,
      data
    );
    wl_listeners().register_callback(
      &this->handle->events.proximity,
      on_tablet_proximity,
      data
    );
  }
  wl_listeners().register_callback(
    &device->events.destroy,
    on_tablet_destroy,
    data
  );
}

namespace tablet {
  void
  init(hierro::World& world, entt::entity entity, wlr_input_device* device) {
    world.registry().get<Tablet>(entity).init(device);
  }
} // namespace tablet

} // namespace ura
