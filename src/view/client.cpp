#include "view/client.hpp"

#include "core/world_context.hpp"
#include "internal/wlr_headers.hpp"
#include "view/layer_shell.hpp"
#include "view/popup.hpp"
#include "view/session_lock.hpp"
#include "view/toplevel.hpp"

namespace ura {

SurfaceType get_surface_type(wlr_surface* surface) {
  if (!surface)
    return SurfaceType::Null;
  if (wlr_xdg_toplevel_try_from_wlr_surface(surface))
    return SurfaceType::Toplevel;
  if (wlr_layer_surface_v1_try_from_wlr_surface(surface))
    return SurfaceType::LayerShell;
  if (wlr_xdg_popup_try_from_wlr_surface(surface))
    return SurfaceType::Popup;
  if (wlr_session_lock_surface_v1_try_from_wlr_surface(surface))
    return SurfaceType::SessionLock;
  return SurfaceType::Unknown;
}

Toplevel* Client::toplevel() const {
  if (this->entity == entt::null)
    return nullptr;
  return world().registry().try_get<Toplevel>(this->entity);
}

void Client::focus() {
  switch (this->type) {
    case SurfaceType::Toplevel:
      if (auto* toplevel = this->toplevel())
        toplevel->focus();
      break;
    case SurfaceType::LayerShell:
      layer_shell::focus(world(), this->entity);
      break;
    case SurfaceType::SessionLock:
      session_lock::focus(world(), this->entity);
      break;
    default:
      break;
  }
}

Client Client::from(entt::entity entity) {
  Client client;
  client.entity = entity;
  auto& registry = world().registry();
  if (auto* toplevel = registry.try_get<Toplevel>(entity)) {
    client.type = SurfaceType::Toplevel;
    client.surface = toplevel->handle->base->surface;
    return client;
  }
  if (auto* shell = registry.try_get<LayerShell>(entity)) {
    client.type = SurfaceType::LayerShell;
    client.surface = shell->surface ? shell->surface->surface : nullptr;
    return client;
  }
  if (auto* popup = registry.try_get<Popup>(entity)) {
    client.type = SurfaceType::Popup;
    client.surface =
      popup->xdg_popup ? popup->xdg_popup->base->surface : nullptr;
    return client;
  }
  if (auto* lock = registry.try_get<SessionLockSurface>(entity)) {
    client.type = SurfaceType::SessionLock;
    client.surface = lock->surface ? lock->surface->surface : nullptr;
    return client;
  }
  return client;
}

Client Client::from(wlr_surface* surface) {
  Client client;
  client.type = get_surface_type(surface);
  client.surface = surface;
  if (!surface)
    return client;
  switch (client.type) {
    case SurfaceType::Toplevel:
      if (auto* toplevel = Toplevel::from(surface))
        client.entity = toplevel->entity;
      break;
    case SurfaceType::LayerShell:
      client.entity = layer_shell::from_surface(world(), surface);
      break;
    case SurfaceType::Popup:
      client.entity = popup::from_surface(world(), surface);
      break;
    case SurfaceType::SessionLock:
      client.entity = session_lock::from_surface(world(), surface);
      break;
    default:
      break;
  }
  return client;
}

} // namespace ura
