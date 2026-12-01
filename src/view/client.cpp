#include "ura/view/client.hpp"
#include "src/internal/wlr_headers.hpp"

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

void UraClient::focus() {
  switch (this->type) {
    case UraSurfaceType::Toplevel:
      this->transform<UraToplevel>()->focus();
      break;
    case ura::UraSurfaceType::LayerShell:
      this->transform<UraLayerShell>()->focus();
      break;
    case ura::UraSurfaceType::SessionLock:
      this->transform<UraSessionLockSurface>()->focus();
      break;
    default:
      break;
  }
}

UraClient UraClient::from(wlr_surface* surface) {
  UraClient client;
  client.type = get_surface_type(surface);
  client.surface = surface;
  return client;
}

UraClient UraClient::from(UraToplevel* toplevel) {
  UraClient client;
  client.type = UraSurfaceType::Toplevel;
  client.surface = toplevel->xdg_toplevel->base->surface;
  return client;
}

UraClient UraClient::from(UraLayerShell* layer_shell) {
  UraClient client;
  client.type = UraSurfaceType::LayerShell;
  client.surface = layer_shell->layer_surface->surface;
  return client;
}

UraClient UraClient::from(UraPopup* popup) {
  UraClient client;
  client.type = UraSurfaceType::Popup;
  client.surface = popup->xdg_popup->base->surface;
  return client;
}

UraClient UraClient::from(UraSessionLockSurface* session_lock) {
  UraClient client;
  client.type = UraSurfaceType::SessionLock;
  client.surface = session_lock->surface->surface;
  return client;
}

} // namespace ura
