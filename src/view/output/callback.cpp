#include "core/wl_callbacks.hpp"
#include "core/entity.hpp"
#include "core/wl_listeners.hpp"
#include "core/runtime_state.hpp"
#include "internal/wlr_headers.hpp"
#include "seat/seat.hpp"
#include "seat/seat_state.hpp"
#include "frame/plan.hpp"
#include "frame/scheduling.hpp"
#include "view/output.hpp"
#include "view/toplevel.hpp"
#include "view/view_queries.hpp"

namespace ura {
namespace {

  entt::entity entity_from_listener(wl_listener* listener) {
    auto* data = wl_listeners().fetch<void*>(listener);
    return entity_from_userdata(data);
  }

} // namespace

void on_new_output(wl_listener* listener, void* data) {
  (void)listener;
  output::spawn(world(), static_cast<wlr_output*>(data));
}

void on_output_frame(wl_listener* listener, void* data) {
  (void)data;
  auto entity = entity_from_listener(listener);
  if (auto* state = world().registry().try_get<OutputCompositorState>(entity)) {
    state->needs_render = true;
    state->damage_dirty = true;
    state->scene_dirty = true;
  }
}

void on_output_request_state(wl_listener* listener, void* data) {
  auto entity = entity_from_listener(listener);
  auto* out = world().registry().try_get<Output>(entity);
  auto* event = static_cast<wlr_output_event_request_state*>(data);
  if (out && out->handle)
    wlr_output_commit_state(out->handle, event->state);
}

void on_output_damage(wl_listener* listener, void* data) {
  auto entity = entity_from_listener(listener);
  auto& registry = world().registry();
  auto* out = registry.try_get<Output>(entity);
  auto* state = registry.try_get<OutputRenderState>(entity);
  auto* event = static_cast<wlr_output_event_damage*>(data);
  if (!out || !out->handle || !out->handle->enabled || !event->damage || !state)
    return;
  if (auto* ring = state->damage_ring.get())
    wlr_damage_ring_add(ring, event->damage);
  request_output_frame(world(), entity);
  if (auto* compositor = registry.try_get<OutputCompositorState>(entity)) {
    compositor->needs_render = true;
    compositor->damage_dirty = true;
  }
}

void on_output_needs_frame(wl_listener* listener, void* data) {
  (void)data;
  request_output_frame(world(), entity_from_listener(listener));
}

void on_output_destroy(wl_listener* listener, void* data) {
  (void)data;
  output::destroy(world(), entity_from_listener(listener));
}

void on_output_manager_apply(wl_listener* listener, void* data) {
  (void)listener;
  auto config = static_cast<wlr_output_configuration_v1*>(data);
  auto view = world().registry().view<Output>();
  if (!view.empty()) {
    output::apply(world(), *view.begin(), config);
    return;
  }
  wlr_output_configuration_v1_send_failed(config);
  wlr_output_configuration_v1_destroy(config);
}

void on_output_layout_change(wl_listener* listener, void* data) {
  (void)listener;
  (void)data;
  auto view = world().registry().view<Output>();
  for (auto entity : view) output::refresh_geometry(world(), entity);

  bool needs_refocus = false;
  for (auto toplevel : toplevels(world())) {
    toplevel->update_output();
    if (!toplevel->handle->base->surface->mapped)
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
    seat_state().focus_lru();
}

void on_output_power_manager_set_mode(wl_listener* listener, void* data) {
  (void)listener;
  auto event = static_cast<wlr_output_power_v1_set_mode_event*>(data);
  auto entity = output::find_by_wlr(world(), event->output);
  if (entity != entt::null)
    output::set_dpms_mode(world(), entity, event->mode);
}

} // namespace ura
