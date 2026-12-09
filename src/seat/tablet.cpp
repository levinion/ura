#include "protocols/protocols.hpp"
#include "seat/tablet.hpp"
#include "seat/seat.hpp"
#include "protocols/callbacks.hpp"
#include "core/runtime_state.hpp"
#include "seat/seat.hpp"
#include "core/wl_listeners.hpp"
#include "internal/wlr_headers.hpp"
#include "protocols/callbacks.hpp"

namespace ura {

void Tablet::init(wlr_input_device* device) {
  this->handle = wlr_tablet_from_input_device(device);
  this->tablet_v2 = wlr_tablet_create(
    input_protocols_state().tablet_manager,
    seat_state().seat,
    device
  );
  auto data = entity_to_userdata(this->entity);
  if (this->handle) {
    this->handle->data = data;
    this->listeners
      .register_callback(&this->handle->events.tip, on_tablet_tip, data);
    this->listeners
      .register_callback(&this->handle->events.axis, on_tablet_axis, data);
    this->listeners
      .register_callback(&this->handle->events.button, on_tablet_button, data);
    this->listeners.register_callback(
      &this->handle->events.proximity,
      on_tablet_proximity,
      data
    );
  }
  this->listeners
    .register_callback(&device->events.destroy, on_tablet_destroy, data);
}

namespace tablet {
  void
  init(hierro::World& world, entt::entity entity, wlr_input_device* device) {
    world.registry().get<Tablet>(entity).init(device);
  }
} // namespace tablet

} // namespace ura

#include "protocols/callbacks.hpp"
#include "core/entity.hpp"
#include <utility>
#include "core/wl_listeners.hpp"
#include "seat/seat.hpp"
#include "core/runtime_state.hpp"
#include "seat/seat.hpp"
#include "seat/tablet.hpp"
#include "view/client.hpp"
#include "internal/wlr_headers.hpp"
#include "frame/plugin.hpp"
#include "view/view_queries.hpp"
#include "protocols/protocols.hpp"

namespace ura {

void on_tablet_tip(wl_listener* listener, void* data) {
  auto event = static_cast<wlr_tablet_tool_tip_event*>(data);
  if (!event->tool->data)
    return;
  auto tool = static_cast<wlr_tablet_v2_tablet_tool*>(event->tool->data);
  switch (event->state) {
    case WLR_TABLET_TOOL_TIP_DOWN: {
      wlr_tablet_v2_tablet_tool_notify_down(tool);
      break;
    }
    case WLR_TABLET_TOOL_TIP_UP: {
      wlr_tablet_v2_tablet_tool_notify_up(tool);
      break;
    }
  };
}

void on_tablet_button(wl_listener* listener, void* data) {
  auto event = static_cast<wlr_tablet_tool_button_event*>(data);
  if (!event->tool->data)
    return;
  auto tool = static_cast<wlr_tablet_v2_tablet_tool*>(event->tool->data);

  zwp_tablet_pad_v2_button_state state;
  switch (event->state) {
    case WLR_BUTTON_PRESSED: {
      state = ZWP_TABLET_PAD_V2_BUTTON_STATE_PRESSED;
      break;
    }
    case WLR_BUTTON_RELEASED: {
      state = ZWP_TABLET_PAD_V2_BUTTON_STATE_RELEASED;
      break;
    }
    default:
      std::unreachable();
  };

  wlr_tablet_v2_tablet_tool_notify_button(tool, event->button, state);
}

void on_tablet_axis(wl_listener* listener, void* data) {
  auto event = static_cast<wlr_tablet_tool_axis_event*>(data);
  if (!event->tool->data)
    return;
  auto tool = static_cast<wlr_tablet_v2_tablet_tool*>(event->tool->data);
  wlr_tablet_v2_tablet_tool_notify_distance(tool, event->distance);
  wlr_tablet_v2_tablet_tool_notify_motion(tool, event->dx, event->dy);
  wlr_tablet_v2_tablet_tool_notify_pressure(tool, event->pressure);
  wlr_tablet_v2_tablet_tool_notify_rotation(tool, event->rotation);
  wlr_tablet_v2_tablet_tool_notify_slider(tool, event->slider);
  wlr_tablet_v2_tablet_tool_notify_tilt(tool, event->tilt_x, event->tilt_y);
}

void on_tablet_proximity(wl_listener* listener, void* data) {
  auto event = static_cast<wlr_tablet_tool_proximity_event*>(data);

  auto entity = entity_from_userdata(event->tablet->data);
  auto* tablet = world().registry().try_get<Tablet>(entity);
  if (!tablet || !tablet->tablet_v2)
    return;
  auto* tablet_v2 = tablet->tablet_v2;

  if (!event->tool->data) {
    event->tool->data = wlr_tablet_tool_create(
      input_protocols_state().tablet_manager,
      seat_state().seat,
      event->tool
    );
  }

  auto tool = static_cast<wlr_tablet_v2_tablet_tool*>(event->tool->data);

  switch (event->state) {
    case WLR_TABLET_TOOL_PROXIMITY_IN: {
      auto client = foreground_client(world());
      if (!client)
        return;
      wlr_tablet_v2_tablet_tool_notify_proximity_in(
        tool,
        tablet_v2,
        client->surface
      );
      break;
    }
    case WLR_TABLET_TOOL_PROXIMITY_OUT: {
      wlr_tablet_v2_tablet_tool_notify_proximity_out(tool);
      break;
    }
  }
}

void on_tablet_destroy(wl_listener* listener, void* data) {
  (void)data;
  auto entity = entity_from_userdata(wl_listeners().fetch<void*>(listener));
  if (auto* tablet = world().registry().try_get<Tablet>(entity))
    tablet->listeners = WlListenerGroup {};
  destroy_entity(world(), entity);
}
} // namespace ura
