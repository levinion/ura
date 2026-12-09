#include "seat/tablet.hpp"
#include "seat/seat.hpp"
#include "core/callback.hpp"
#include "core/runtime_state.hpp"
#include "seat/seat_state.hpp"
#include "core/runtime.hpp"
#include "internal/wlr_headers.hpp"

namespace ura {

void UraTablet::init(wlr_input_device* device) {
  this->tablet = wlr_tablet_create(
    seat_state().tablet_manager,
    seat_state().seat->seat,
    device
  );
  this->tablet->wlr_tablet->data = this->tablet;
  runtime_state().runtime->register_callback(
    &this->tablet->wlr_tablet->events.tip,
    on_tablet_tip,
    this
  );
  runtime_state().runtime->register_callback(
    &this->tablet->wlr_tablet->events.axis,
    on_tablet_axis,
    this
  );
  runtime_state().runtime->register_callback(
    &this->tablet->wlr_tablet->events.button,
    on_tablet_button,
    this
  );
  runtime_state().runtime->register_callback(
    &this->tablet->wlr_tablet->events.proximity,
    on_tablet_proximity,
    this
  );
  runtime_state().runtime->register_callback(
    &device->events.destroy,
    on_tablet_destroy,
    this
  );
}

} // namespace ura
