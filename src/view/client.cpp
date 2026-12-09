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

void UraClient::focus() {
  switch (this->type) {
    case UraSurfaceType::Toplevel:
      if (auto* toplevel = UraToplevel::from(this->surface))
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

UraClient UraClient::from(wlr_surface* surface) {
  UraClient client;
  client.type = get_surface_type(surface);
  client.surface = surface;
  if (!surface)
    return client;
  switch (client.type) {
    case UraSurfaceType::Toplevel:
      if (auto* toplevel = UraToplevel::from(surface))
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

UraClient UraClient::from(UraToplevel* toplevel) {
  UraClient client;
  client.type = UraSurfaceType::Toplevel;
  client.entity = toplevel ? toplevel->entity : entt::null;
  client.surface = toplevel ? toplevel->xdg_toplevel->base->surface : nullptr;
  return client;
}

} // namespace ura
