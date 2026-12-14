#include "view/client.hpp"
#include "core/entity.hpp"
#include "core/wlr_headers.hpp"
#include "view/layer_shell.hpp"
#include "view/popup.hpp"
#include "view/session_lock.hpp"
#include "view/toplevel.hpp"
#include "scene/scene.hpp"
#include "seat/text_input.hpp"
#include "seat/seat.hpp"
#include "seat/cursor.hpp"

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
  return this->world->try_get_mut<Toplevel>(this->entity);
}

void Client::focus() {
  switch (this->type) {
    case SurfaceType::Toplevel:
      if (auto* toplevel = this->toplevel())
        toplevel->focus();
      break;
    case SurfaceType::LayerShell:
      layer_shell::focus(*this->world, this->entity);
      break;
    case SurfaceType::SessionLock:
      session_lock::focus(*this->world, this->entity);
      break;
    default:
      break;
  }
}

Client Client::from(hierro::World& world, entt::entity entity) {
  Client client;
  client.world = &world;
  client.entity = entity;
  auto& registry = (world);
  if (auto* toplevel = registry.try_get_mut<Toplevel>(entity)) {
    client.type = SurfaceType::Toplevel;
    client.surface = toplevel->handle->base->surface;
    return client;
  }
  if (auto* shell = registry.try_get_mut<LayerShell>(entity)) {
    client.type = SurfaceType::LayerShell;
    client.surface = shell->surface ? shell->surface->surface : nullptr;
    return client;
  }
  if (auto* popup = registry.try_get_mut<Popup>(entity)) {
    client.type = SurfaceType::Popup;
    client.surface =
      popup->xdg_popup ? popup->xdg_popup->base->surface : nullptr;
    return client;
  }
  if (auto* lock = registry.try_get_mut<SessionLockSurface>(entity)) {
    client.type = SurfaceType::SessionLock;
    client.surface = lock->surface ? lock->surface->surface : nullptr;
    return client;
  }
  return client;
}

Client Client::from(hierro::World& world, wlr_surface* surface) {
  Client client;
  client.world = &world;
  client.type = get_surface_type(surface);
  client.surface = surface;
  if (!surface)
    return client;
  switch (client.type) {
    case SurfaceType::Toplevel:
      if (auto* toplevel = Toplevel::from(world, surface))
        client.entity = toplevel->entity;
      break;
    case SurfaceType::LayerShell:
      client.entity = layer_shell::from_surface(world, surface);
      break;
    case SurfaceType::Popup:
      client.entity = popup::from_surface(world, surface);
      break;
    case SurfaceType::SessionLock:
      client.entity = session_lock::from_surface(world, surface);
      break;
    default:
      break;
  }
  return client;
}

std::optional<Client> Client::foreground(hierro::World& world) {
  auto [x, y] = world.resource<CursorState>().position();
  return Client::at(world, x, y);
}

std::optional<Client> Client::at(hierro::World& world, double lx, double ly) {
  auto* scene = world.try_resource<Scene>();
  if (!scene)
    return {};

  const bool locked = world.resource<SeatState>().locked;
  const auto& im_popups = world.resource<TextInputState>().popups;

  auto make_client = [&world](wlr_surface* surface, double sx, double sy)
    -> std::optional<Client> {
    if (!surface)
      return {};
    auto client = Client::from(world, surface);
    client.sx = sx;
    client.sy = sy;
    return client;
  };

  auto make_direct_client = [&world](
                              entt::entity entity,
                              SurfaceType type,
                              wlr_surface* surface,
                              double sx,
                              double sy
                            ) -> std::optional<Client> {
    Client client;
    client.world = &world;
    client.entity = entity;
    client.type = type;
    client.surface = surface;
    client.sx = sx;
    client.sy = sy;
    return client;
  };

  auto& order = scene->ordered_entities();
  for (auto it = order.rbegin(); it != order.rend(); ++it) {
    const auto entity = *it;
    auto* visibility = scene->try_get<Visibility>(entity);
    if (!visibility || !visibility->visible)
      continue;

    if (locked) {
      auto* session_lock = world.try_get_mut<SessionLockSurface>(entity);
      if (
        !session_lock || !session_lock->surface
        || !session_lock->surface->surface->mapped
      )
        continue;
      auto* node = scene->try_get<SceneNode>(entity);
      auto* content = scene->try_get<SurfaceContent>(entity);
      if (!node || !content)
        continue;
      auto& bounds = node->bounds;
      if (bounds.width <= 0 || bounds.height <= 0)
        continue;
      auto scale_x = content->geometry.width > 0
        ? bounds.width / static_cast<double>(content->geometry.width)
        : 1.0;
      auto scale_y = content->geometry.height > 0
        ? bounds.height / static_cast<double>(content->geometry.height)
        : 1.0;
      double sx, sy;
      auto* root_surface = session_lock->surface->surface;
      auto* surface = wlr_surface_surface_at(
        root_surface,
        (lx - bounds.x) / scale_x,
        (ly - bounds.y) / scale_y,
        &sx,
        &sy
      );
      if (surface) {
        if (surface == root_surface)
          return make_direct_client(
            entity, SurfaceType::SessionLock, surface, sx, sy
          );
        return make_client(surface, sx, sy);
      }
      continue;
    }

    auto* node = scene->try_get<SceneNode>(entity);
    auto* content = scene->try_get<SurfaceContent>(entity);
    if (!node || !content)
      continue;

    auto& bounds = node->bounds;
    if (bounds.width <= 0 || bounds.height <= 0)
      continue;
    auto scale_x = content->geometry.width > 0
      ? bounds.width / static_cast<double>(content->geometry.width)
      : 1.0;
    auto scale_y = content->geometry.height > 0
      ? bounds.height / static_cast<double>(content->geometry.height)
      : 1.0;

    double sx, sy;
    if (auto* toplevel = world.try_get_mut<Toplevel>(entity)) {
      if (!toplevel->mapped())
        continue;

      auto local_x = (lx - bounds.x) / scale_x;
      auto local_y = (ly - bounds.y) / scale_y;

      // Input method popups sit above the regular xdg surface tree.
      for (auto popup = im_popups.rbegin(); popup != im_popups.rend();
           ++popup) {
        if ((*popup)->parent != toplevel->entity)
          continue;
        auto* popup_surface = (*popup)->popup_surface->surface;
        if (!popup_surface->mapped)
          continue;
        auto& geometry = (*popup)->geometry;
        auto* surface = wlr_surface_surface_at(
          popup_surface,
          local_x - geometry.x,
          local_y - geometry.y,
          &sx,
          &sy
        );
        if (surface)
          return make_client(surface, sx, sy);
      }

      auto* xdg_surface = toplevel->handle->base;
      auto* surface = wlr_xdg_surface_surface_at(
        xdg_surface,
        local_x + content->geometry.x,
        local_y + content->geometry.y,
        &sx,
        &sy
      );
      if (surface) {
        if (surface == xdg_surface->surface)
          return make_direct_client(
            entity, SurfaceType::Toplevel, surface, sx, sy
          );
        return make_client(surface, sx, sy);
      }
    } else if (auto* layer_shell = world.try_get_mut<LayerShell>(entity)) {
      if (!layer_shell->surface || !layer_shell->surface->surface->mapped)
        continue;

      auto* root_surface = layer_shell->surface->surface;
      auto* surface = wlr_layer_surface_v1_surface_at(
        layer_shell->surface,
        (lx - bounds.x) / scale_x,
        (ly - bounds.y) / scale_y,
        &sx,
        &sy
      );
      if (surface) {
        if (surface == root_surface)
          return make_direct_client(
            entity, SurfaceType::LayerShell, surface, sx, sy
          );
        return make_client(surface, sx, sy);
      }
    }
  }

  return {};
}
} // namespace ura
