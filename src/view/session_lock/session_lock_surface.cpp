#include "view/session_lock.hpp"
#include "scene/scene.hpp"
#include "view/frame_scheduling.hpp"
#include "view/output_registry.hpp"
#include "scene/frame_scheduler.hpp"
#include "seat/seat_state.hpp"
#include "seat/seat.hpp"
#include "internal/wlr_headers.hpp"

namespace ura {

void UraSessionLockSurface::focus() {
  auto keyboard = wlr_seat_get_keyboard(seat_state().seat->seat);
  if (keyboard) {
    wlr_seat_keyboard_notify_enter(
      seat_state().seat->seat,
      this->surface->surface,
      keyboard->keycodes,
      keyboard->num_keycodes,
      &keyboard->modifiers
    );
  }
}

UraSessionLockSurface* UraSessionLockSurface::from(wlr_surface* surface) {
  return static_cast<UraSessionLockSurface*>(surface->data);
}

void UraSessionLockSurface::update_scene_geometry() {
  if (this->entity == entt::null || !this->output)
    return;

  auto geometry = this->output->logical_geometry();
  Rect<double> bounds {
    .x = static_cast<double>(geometry.x),
    .y = static_cast<double>(geometry.y),
    .width = static_cast<double>(geometry.width),
    .height = static_cast<double>(geometry.height),
  };
  scene_resource().set_layout_target(this->entity, bounds);
  scene_resource().set_node_bounds(this->entity, bounds);
}

void UraSessionLockSurface::update_visibility() {
  if (this->entity == entt::null)
    return;

  // DPMS temporarily disables the output; keep the lock surface in the scene
  // so waking the output does not require a new lock-client commit.
  auto enabled = this->output && this->output->output
    && (this->output->output->enabled || this->output->dpms_off);
  scene_resource().set_visible(
    this->entity,
    enabled && this->surface->surface->mapped
  );
}

} // namespace ura
