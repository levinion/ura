#include "view/view_queries.hpp"

#include "core/entity.hpp"
#include "core/world_context.hpp"
#include "seat/seat.hpp"
#include "seat/seat_state.hpp"
#include "scene/scene.hpp"
#include "view/client.hpp"
#include "view/layer_shell.hpp"
#include "view/session_lock.hpp"
#include "view/toplevel.hpp"
#include "internal/wlr_headers.hpp"

namespace ura {

std::vector<UraToplevel*> toplevels(hierro::World& world) {
  std::vector<UraToplevel*> result;
  auto view = world.registry().view<ToplevelRef>();
  for (auto entity : view) {
    if (auto* toplevel = view.get<ToplevelRef>(entity).object)
      result.push_back(toplevel);
  }
  return result;
}

std::vector<entt::entity> layer_shells(hierro::World& world) {
  std::vector<entt::entity> result;
  for (auto entity : world.registry().view<LayerShell>())
    result.push_back(entity);
  return result;
}

std::optional<UraClient> foreground_client(hierro::World& world) {
  auto [x, y] = seat_state().seat->cursor->position();
  return client_at(world, x, y);
}

std::optional<UraClient> client_at(hierro::World& world, double lx, double ly) {
  auto* scene = world.try_resource<UraScene>();
  if (!scene)
    return {};

  auto make_client =
    [](wlr_surface* surface, double sx, double sy) -> std::optional<UraClient> {
    if (!surface)
      return {};
    auto client = UraClient::from(surface);
    client.sx = sx;
    client.sy = sy;
    return client;
  };

  auto& order = scene->ordered_entities();
  for (auto entity = order.rbegin(); entity != order.rend(); ++entity) {
    auto* visibility = scene->try_get<Visibility>(*entity);
    if (!visibility || !visibility->visible || visibility->occluded)
      continue;

    auto role = scene->role_of(*entity);
    auto is_lock = role == SceneRole::SessionLock;
    if (seat_state().seat->locked != is_lock)
      continue;

    auto* node = scene->try_get<SceneNode>(*entity);
    auto* content = scene->try_get<SurfaceContent>(*entity);
    if (!node || !content)
      continue;

    double sx, sy;

    auto& bounds = node->bounds;
    if (bounds.width <= 0 || bounds.height <= 0)
      continue;
    auto scale_x = content->geometry.width > 0
      ? bounds.width / static_cast<double>(content->geometry.width)
      : 1.0;
    auto scale_y = content->geometry.height > 0
      ? bounds.height / static_cast<double>(content->geometry.height)
      : 1.0;

    if (role == SceneRole::Toplevel) {
      auto* toplevel = entity_registry().toplevel(*entity);
      if (!toplevel || !toplevel->mapped())
        continue;

      auto local_x = (lx - bounds.x) / scale_x;
      auto local_y = (ly - bounds.y) / scale_y;

      // Input method popups sit above the regular xdg surface tree.
      auto* text_input = seat_state().seat->text_input.get();
      for (auto popup = text_input->popups.rbegin();
           popup != text_input->popups.rend();
           ++popup) {
        if ((*popup)->parent != toplevel)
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

      auto* xdg_surface = toplevel->xdg_toplevel->base;
      auto* surface = wlr_xdg_surface_surface_at(
        xdg_surface,
        local_x + content->geometry.x,
        local_y + content->geometry.y,
        &sx,
        &sy
      );
      if (surface)
        return make_client(surface, sx, sy);
    } else if (role == SceneRole::LayerShell) {
      auto* layer_shell = world.registry().try_get<LayerShell>(*entity);
      if (
        !layer_shell || !layer_shell->surface
        || !layer_shell->surface->surface->mapped
      )
        continue;

      auto* surface = wlr_layer_surface_v1_surface_at(
        layer_shell->surface,
        (lx - bounds.x) / scale_x,
        (ly - bounds.y) / scale_y,
        &sx,
        &sy
      );
      if (surface)
        return make_client(surface, sx, sy);
    } else if (role == SceneRole::SessionLock) {
      auto* session_lock =
        world.registry().try_get<SessionLockSurface>(*entity);
      if (
        !session_lock || !session_lock->surface
        || !session_lock->surface->surface->mapped
      )
        continue;

      auto* surface = wlr_surface_surface_at(
        session_lock->surface->surface,
        (lx - bounds.x) / scale_x,
        (ly - bounds.y) / scale_y,
        &sx,
        &sy
      );
      if (surface)
        return make_client(surface, sx, sy);
    }
  }

  return {};
}

int get_z_index_by_type(UraLayerShellLayer type) {
  switch (type) {
    case UraLayerShellLayer::Background:
      return UraSceneLayer::Background;
    case UraLayerShellLayer::Bottom:
      return UraSceneLayer::Bottom;
    case UraLayerShellLayer::Overlay:
      return UraSceneLayer::Overlay;
    case UraLayerShellLayer::Top:
      return UraSceneLayer::Top;
    default:
      std::unreachable();
  }
}

} // namespace ura
