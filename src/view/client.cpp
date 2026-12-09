#include "view/client.hpp"

#include "core/world_context.hpp"
#include "internal/wlr_headers.hpp"
#include "view/layer_shell.hpp"
#include "view/popup.hpp"
#include "view/session_lock.hpp"
#include "view/toplevel.hpp"

namespace ura {

UraSurfaceType get_surface_type(wlr_surface* surface) {
  if (!surface)
    return UraSurfaceType::Null;
  if (wlr_xdg_toplevel_try_from_wlr_surface(surface))
    return UraSurfaceType::Toplevel;
  if (wlr_layer_surface_v1_try_from_wlr_surface(surface))
    return UraSurfaceType::LayerShell;
  if (wlr_xdg_popup_try_from_wlr_surface(surface))
    return UraSurfaceType::Popup;
  if (wlr_session_lock_surface_v1_try_from_wlr_surface(surface))
    return UraSurfaceType::SessionLock;
  return UraSurfaceType::Unknown;
}

Toplevel* UraClient::toplevel() const {
  if (this->entity == entt::null)
    return nullptr;
  return world().registry().try_get<Toplevel>(this->entity);
}

void UraClient::focus() {
  switch (this->type) {
    case UraSurfaceType::Toplevel:
      if (auto* toplevel = this->toplevel())
        toplevel->focus();
      break;
    case UraSurfaceType::LayerShell:
      layer_shell::focus(world(), this->entity);
      break;
    case UraSurfaceType::SessionLock:
      session_lock::focus(world(), this->entity);
      break;
    default:
      break;
  }
}

UraClient UraClient::from(entt::entity entity) {
  UraClient client;
  client.entity = entity;
  auto& registry = world().registry();
  if (auto* toplevel = registry.try_get<Toplevel>(entity)) {
    client.type = UraSurfaceType::Toplevel;
    client.surface = toplevel->handle->base->surface;
    return client;
  }
  if (auto* shell = registry.try_get<LayerShell>(entity)) {
    client.type = UraSurfaceType::LayerShell;
    client.surface = shell->surface ? shell->surface->surface : nullptr;
    return client;
  }
  if (auto* popup = registry.try_get<Popup>(entity)) {
    client.type = UraSurfaceType::Popup;
    client.surface =
      popup->xdg_popup ? popup->xdg_popup->base->surface : nullptr;
    return client;
  }
  if (auto* lock = registry.try_get<SessionLockSurface>(entity)) {
    client.type = UraSurfaceType::SessionLock;
    client.surface = lock->surface ? lock->surface->surface : nullptr;
    return client;
  }
  return client;
}

UraClient UraClient::from(wlr_surface* surface) {
  UraClient client;
  client.type = get_surface_type(surface);
  client.surface = surface;
  if (!surface)
    return client;
  switch (client.type) {
    case UraSurfaceType::Toplevel:
      if (auto* toplevel = Toplevel::from(surface))
        client.entity = toplevel->entity;
      break;
    case UraSurfaceType::LayerShell:
      client.entity = layer_shell::from_surface(world(), surface);
      break;
    case UraSurfaceType::Popup:
      client.entity = popup::from_surface(world(), surface);
      break;
    case UraSurfaceType::SessionLock:
      client.entity = session_lock::from_surface(world(), surface);
      break;
    default:
      break;
  }
  return client;
}

} // namespace ura
