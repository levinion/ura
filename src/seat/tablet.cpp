#include "view/protocols.hpp"
#include "seat/tablet.hpp"
#include "seat/seat.hpp"
#include "view/protocols.hpp"
#include "core/app.hpp"
#include "seat/seat.hpp"
#include "core/wlr.hpp"
#include "core/wlr_headers.hpp"
#include "view/protocols.hpp"

namespace ura {

void on_tablet_tip(wlr_tablet_tool_tip_event* event);
void on_tablet_button(wlr_tablet_tool_button_event* event);
void on_tablet_axis(wlr_tablet_tool_axis_event* event);
void on_tablet_proximity(wlr_tablet_tool_proximity_event* event);
void on_tablet_destroy(entt::entity entity);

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
    this->listeners.connect<wlr_tablet_tool_tip_event>(
      &this->handle->events.tip,
      [](wlr_tablet_tool_tip_event* event) { on_tablet_tip(event); }
    );
    this->listeners.connect<wlr_tablet_tool_axis_event>(
      &this->handle->events.axis,
      [](wlr_tablet_tool_axis_event* event) { on_tablet_axis(event); }
    );
    this->listeners.connect<wlr_tablet_tool_button_event>(
      &this->handle->events.button,
      [](wlr_tablet_tool_button_event* event) { on_tablet_button(event); }
    );
    this->listeners.connect<wlr_tablet_tool_proximity_event>(
      &this->handle->events.proximity,
      [](wlr_tablet_tool_proximity_event* event) { on_tablet_proximity(event); }
    );
  }
  auto entity = this->entity;
  this->listeners.connect(&device->events.destroy, [entity] {
    on_tablet_destroy(entity);
  });
}

namespace tablet {
  void
  init(hierro::World& world, entt::entity entity, wlr_input_device* device) {
    registry_of(world).get<Tablet>(entity).init(device);
  }
} // namespace tablet

} // namespace ura

#include "view/protocols.hpp"
#include "core/entity.hpp"
#include <utility>
#include "core/wlr.hpp"
#include "seat/seat.hpp"
#include "core/app.hpp"
#include "seat/seat.hpp"
#include "seat/tablet.hpp"
#include "view/client.hpp"
#include "core/wlr_headers.hpp"
#include "render/plugin.hpp"
#include "view/client.hpp"
#include "view/layer_shell.hpp"
#include "view/toplevel.hpp"
#include "view/protocols.hpp"

namespace ura {

void on_tablet_tip(wlr_tablet_tool_tip_event* event) {
  if (!event->tool->data)
    return;
  auto tool = static_cast<wlr_tablet_v2_tablet_tool*>(event->tool->data);
  switch (event->state) {
    case WLR_TABLET_TOOL_TIP_DOWN:
      wlr_tablet_v2_tablet_tool_notify_down(tool);
      break;
    case WLR_TABLET_TOOL_TIP_UP:
      wlr_tablet_v2_tablet_tool_notify_up(tool);
      break;
  }
}

void on_tablet_button(wlr_tablet_tool_button_event* event) {
  if (!event->tool->data)
    return;
  auto tool = static_cast<wlr_tablet_v2_tablet_tool*>(event->tool->data);
  auto state = event->state == WLR_BUTTON_PRESSED
    ? ZWP_TABLET_PAD_V2_BUTTON_STATE_PRESSED
    : ZWP_TABLET_PAD_V2_BUTTON_STATE_RELEASED;
  wlr_tablet_v2_tablet_tool_notify_button(tool, event->button, state);
}

void on_tablet_axis(wlr_tablet_tool_axis_event* event) {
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

void on_tablet_proximity(wlr_tablet_tool_proximity_event* event) {
  auto entity = entity_from_userdata(event->tablet->data);
  auto* tablet = registry_of(application_world()).try_get<Tablet>(entity);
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
      auto client = Client::foreground(application_world());
      if (!client)
        return;
      wlr_tablet_v2_tablet_tool_notify_proximity_in(
        tool,
        tablet_v2,
        client->surface
      );
      break;
    }
    case WLR_TABLET_TOOL_PROXIMITY_OUT:
      wlr_tablet_v2_tablet_tool_notify_proximity_out(tool);
      break;
  }
}

void on_tablet_destroy(entt::entity entity) {
  if (auto* tablet = registry_of(application_world()).try_get<Tablet>(entity))
    tablet->listeners = wlr::SignalGroup {};
  destroy_entity(application_world(), entity);
}

} // namespace ura
