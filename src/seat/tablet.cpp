#include "view/protocols.hpp"
#include "seat/tablet.hpp"
#include "seat/seat.hpp"
#include "core/app.hpp"
#include "core/wlr.hpp"
#include "core/wlr_headers.hpp"
#include "core/entity.hpp"
#include <utility>
#include "view/client.hpp"
#include "render/plugin.hpp"
#include "view/layer_shell.hpp"
#include "view/toplevel.hpp"

namespace ura {

namespace {

  void
  handle_tablet_tip(hierro::World& world, wlr_tablet_tool_tip_event* event);
  void handle_tablet_button(
    hierro::World& world,
    wlr_tablet_tool_button_event* event
  );
  void
  handle_tablet_axis(hierro::World& world, wlr_tablet_tool_axis_event* event);
  void handle_tablet_proximity(
    hierro::World& world,
    wlr_tablet_tool_proximity_event* event
  );
  void handle_tablet_destroy(hierro::World& world, entt::entity entity);

} // namespace

void Tablet::init(wlr_input_device* device) {
  this->handle = wlr_tablet_from_input_device(device);
  this->tablet_v2 = wlr_tablet_create(
    this->world->resource<InputProtocolsState>().tablet_manager,
    this->world->resource<SeatState>().seat,
    device
  );
  auto data = entity_to_userdata(this->entity);
  if (this->handle) {
    this->handle->data = data;
    this->listeners.connect<wlr_tablet_tool_tip_event>(
      &this->handle->events.tip,
      [world = this->world](wlr_tablet_tool_tip_event* event) {
        handle_tablet_tip(*world, event);
      }
    );
    this->listeners.connect<wlr_tablet_tool_axis_event>(
      &this->handle->events.axis,
      [world = this->world](wlr_tablet_tool_axis_event* event) {
        handle_tablet_axis(*world, event);
      }
    );
    this->listeners.connect<wlr_tablet_tool_button_event>(
      &this->handle->events.button,
      [world = this->world](wlr_tablet_tool_button_event* event) {
        handle_tablet_button(*world, event);
      }
    );
    this->listeners.connect<wlr_tablet_tool_proximity_event>(
      &this->handle->events.proximity,
      [world = this->world](wlr_tablet_tool_proximity_event* event) {
        handle_tablet_proximity(*world, event);
      }
    );
  }
  auto entity = this->entity;
  this->listeners.connect(
    &device->events.destroy,
    [entity, world = this->world] { handle_tablet_destroy(*world, entity); }
  );
}

namespace tablet {
  void
  init(hierro::World& world, entt::entity entity, wlr_input_device* device) {
    world.get_mut<Tablet>(entity).init(device);
  }
} // namespace tablet

} // namespace ura

namespace ura {

namespace {

  void
  handle_tablet_tip(hierro::World& world, wlr_tablet_tool_tip_event* event) {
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

  void handle_tablet_button(
    hierro::World& world,
    wlr_tablet_tool_button_event* event
  ) {
    if (!event->tool->data)
      return;
    auto tool = static_cast<wlr_tablet_v2_tablet_tool*>(event->tool->data);
    auto state = event->state == WLR_BUTTON_PRESSED
      ? ZWP_TABLET_PAD_V2_BUTTON_STATE_PRESSED
      : ZWP_TABLET_PAD_V2_BUTTON_STATE_RELEASED;
    wlr_tablet_v2_tablet_tool_notify_button(tool, event->button, state);
  }

  void
  handle_tablet_axis(hierro::World& world, wlr_tablet_tool_axis_event* event) {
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

  void handle_tablet_proximity(
    hierro::World& world,
    wlr_tablet_tool_proximity_event* event
  ) {
    auto entity = entity_from_userdata(event->tablet->data);
    auto* tablet = (world).try_get_mut<Tablet>(entity);
    if (!tablet || !tablet->tablet_v2)
      return;
    auto* tablet_v2 = tablet->tablet_v2;
    if (!event->tool->data) {
      event->tool->data = wlr_tablet_tool_create(
        world.resource<InputProtocolsState>().tablet_manager,
        world.resource<SeatState>().seat,
        event->tool
      );
      if (!event->tool->data)
        return;
      auto* tool = event->tool;
      auto& signals =
        world.resource<InputProtocolsState>().tool_signals[tool];
      signals.connect(&tool->events.destroy, [&world, tool] {
        tool->data = nullptr;
        world.resource<InputProtocolsState>().tool_signals.erase(tool);
      });
    }
    auto tool = static_cast<wlr_tablet_v2_tablet_tool*>(event->tool->data);
    switch (event->state) {
      case WLR_TABLET_TOOL_PROXIMITY_IN: {
        auto client = Client::foreground(world);
        if (!client || !client->surface)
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

  void handle_tablet_destroy(hierro::World& world, entt::entity entity) {
    if (auto* tablet = (world).try_get_mut<Tablet>(entity))
      tablet->listeners = wlr::SignalGroup {};
    destroy_entity(world, entity);
  }

} // namespace

} // namespace ura
