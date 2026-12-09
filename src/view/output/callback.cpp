#include "core/runtime_state.hpp"
#include "seat/seat_state.hpp"
#include "core/callback.hpp"
#include "core/runtime.hpp"
#include "view/output.hpp"
#include "view/toplevel.hpp"
#include "view/frame_scheduling.hpp"
#include "view/output_registry.hpp"
#include "view/view_queries.hpp"
#include "scene/frame_scheduler.hpp"
#include "seat/seat.hpp"
#include "internal/wlr_headers.hpp"

namespace ura {

void on_new_output(wl_listener* listener, void* data) {
  auto _wlr_output = static_cast<wlr_output*>(data);
  auto output = new UraOutput();
  output->init(_wlr_output);
}

void on_output_frame(wl_listener* listener, void* data) {
  auto output = runtime_state().runtime->fetch<UraOutput*>(listener);
  output->commit();
}

void on_output_request_state(wl_listener* listener, void* data) {
  auto output = runtime_state().runtime->fetch<UraOutput*>(listener);
  auto event = static_cast<wlr_output_event_request_state*>(data);
  wlr_output_commit_state(output->output, event->state);
}

void on_output_damage(wl_listener* listener, void* data) {
  auto output = runtime_state().runtime->fetch<UraOutput*>(listener);
  auto event = static_cast<wlr_output_event_damage*>(data);
  if (!output->output || !output->output->enabled || !event->damage)
    return;
  wlr_damage_ring_add(output->damage_ring(), event->damage);
  request_output_frame(world(), output);
}

void on_output_needs_frame(wl_listener* listener, void* data) {
  auto output = runtime_state().runtime->fetch<UraOutput*>(listener);
  if (output->output && output->output->enabled)
    request_output_frame(world(), output);
}

void on_output_destroy(wl_listener* listener, void* data) {
  auto output = runtime_state().runtime->fetch<UraOutput*>(listener);
  output->destroy();
  delete output;
}

void on_output_manager_apply(wl_listener* listener, void* data) {
  auto config = static_cast<wlr_output_configuration_v1*>(data);
  if (!output_registry().outputs.empty()) {
    output_registry().outputs.begin()->second->apply(config);
    return;
  }
  wlr_output_configuration_v1_send_failed(config);
  wlr_output_configuration_v1_destroy(config);
}

void on_output_layout_change(wl_listener* listener, void* data) {
  for (auto [_, output] : output_registry().outputs) output->refresh_geometry();

  bool needs_refocus = false;
  for (auto toplevel : toplevels(world())) {
    toplevel->update_output();
    if (!toplevel->xdg_toplevel->base->surface->mapped)
      continue;
    if (toplevel->is_tag_matched()) {
      if (!toplevel->mapped())
        toplevel->map();
    } else if (toplevel->mapped()) {
      needs_refocus = needs_refocus || toplevel->is_focused();
      toplevel->unmap();
    }
  }
  if (needs_refocus)
    seat_state().seat->focus_lru();
}

void on_output_power_manager_set_mode(wl_listener* listener, void* data) {
  auto event = static_cast<wlr_output_power_v1_set_mode_event*>(data);
  auto output = UraOutput::from(event->output);
  output->set_dpms_mode(event->mode);
}
} // namespace ura
