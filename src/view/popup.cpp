#include "view/popup.hpp"
#include <cmath>
#include <string>
#include "view/protocols.hpp"
#include "core/entity.hpp"
#include "core/wlr.hpp"
#include "core/app.hpp"
#include "core/wlr_headers.hpp"
#include "scene/scene.hpp"
#include "view/client.hpp"
#include "render/plugin.hpp"
#include "view/layer_shell.hpp"
#include "view/output.hpp"
#include "view/session_lock.hpp"
#include "view/toplevel.hpp"
#include "script/events.hpp"

namespace ura {

namespace {

  void handle_popup_commit(hierro::World& world, entt::entity entity);
  void handle_popup_destroy(hierro::World& world, entt::entity entity);

  entt::entity parent_entity(hierro::World& world, wlr_surface* surface) {
    if (!surface)
      return entt::null;
    switch (get_surface_type(surface)) {
      case SurfaceType::Toplevel:
        if (auto* toplevel = toplevel::from_surface(world, surface))
          return toplevel->entity;
        break;
      case SurfaceType::LayerShell:
        return layer_shell::from_surface(world, surface);
      case SurfaceType::Popup:
        return popup::from_surface(world, surface);
      case SurfaceType::SessionLock:
        return session_lock::from_surface(world, surface);
      default:
        break;
    }
    return entt::null;
  }

  entt::entity output_for_parent(hierro::World& world, entt::entity parent) {
    auto& registry = world;
    if (parent == entt::null || !registry.valid(parent))
      return entt::null;
    if (auto* toplevel = world.try_get_mut<Toplevel>(parent))
      return toplevel->output_entity();
    if (auto* shell = registry.try_get_mut<LayerShell>(parent)) {
      if (shell->output != entt::null && registry.has<Output>(shell->output))
        return shell->output;
      return output::find_by_name(world, shell->output_name);
    }
    if (auto* popup = registry.try_get_mut<Popup>(parent))
      return output_for_parent(world, popup->parent);
    return entt::null;
  }

  void dismiss_popups(hierro::World& world, entt::entity entity) {
    auto* popup = world.try_get_mut<Popup>(entity);
    if (!popup || !popup->xdg_popup)
      return;
    wlr::for_each_safe<wlr_xdg_popup>(
      &popup->xdg_popup->base->popups,
      &wlr_xdg_popup::link,
      [](wlr_xdg_popup& child) { wlr_xdg_popup_destroy(&child); }
    );
    (void)world;
  }

} // namespace

namespace popup {

  entt::entity spawn(hierro::World& world, wlr_xdg_popup* xdg_popup) {
    if (!xdg_popup)
      return entt::null;
    auto entity = world.spawn();
    auto parent = parent_entity(world, xdg_popup->parent);
    world.emplace<Popup>(
      entity,
      Popup { .xdg_popup = xdg_popup, .parent = parent }
    );
    auto data = entity_to_userdata(entity);
    xdg_popup->base->data = data;
    if (xdg_popup->base->surface)
      xdg_popup->base->surface->data = data;

    auto& signals = world.get_mut<Popup>(entity).listeners;
    signals.connect(&xdg_popup->base->surface->events.commit, [&world, entity] {
      handle_popup_commit(world, entity);
    });
    signals.connect(&xdg_popup->events.destroy, [&world, entity] {
      handle_popup_destroy(world, entity);
    });
    signals.connect<wlr_xdg_popup_configure>(
      &xdg_popup->events.reposition,
      [&world, entity](wlr_xdg_popup_configure*) {
        unconstrain(world, entity);
      }
    );
    return entity;
  }

  entt::entity from_surface(hierro::World& world, wlr_surface* surface) {
    if (!surface)
      return entt::null;
    auto entity = entity_from_userdata(surface->data);
    return entity != entt::null && world.has<Popup>(entity) ? entity
                                                            : entt::null;
  }

  entt::entity from_id(hierro::World& world, uint64_t id) {
    auto entity = ura::from_id(id);
    return world.valid(entity) && world.has<Popup>(entity) ? entity
                                                           : entt::null;
  }

  entt::entity from_xdg_popup(hierro::World& world, wlr_xdg_popup* xdg_popup) {
    if (!xdg_popup)
      return entt::null;
    auto entity = entity_from_userdata(xdg_popup->base->data);
    if (entity != entt::null && world.has<Popup>(entity))
      return entity;
    return from_surface(world, xdg_popup->base->surface);
  }

  void unconstrain(hierro::World& world, entt::entity entity) {
    auto* popup = world.try_get_mut<Popup>(entity);
    if (!popup || !popup->xdg_popup)
      return;
    auto target_output = output_entity(world, entity);
    auto* out = target_output != entt::null
      ? world.try_get_mut<Output>(target_output)
      : nullptr;
    if (!out)
      return;
    auto box = wlr::to_wlr_box(output::logical_geometry(world, target_output));

    auto current = popup->parent;
    while (current != entt::null) {
      auto& registry = world;
      if (auto* toplevel = world.try_get_mut<Toplevel>(current)) {
        auto bounds = toplevel->node().bounds;
        box.x -= static_cast<int>(std::lround(bounds.x));
        box.y -= static_cast<int>(std::lround(bounds.y));
        break;
      }
      if (auto* shell = registry.try_get_mut<LayerShell>(current)) {
        if (auto* node = registry.try_get_mut<SceneNode>(current)) {
          box.x -= static_cast<int>(std::lround(node->bounds.x));
          box.y -= static_cast<int>(std::lround(node->bounds.y));
        }
        (void)shell;
        break;
      }
      auto* parent_popup = registry.try_get_mut<Popup>(current);
      if (!parent_popup)
        break;
      current = parent_popup->parent;
    }
    wlr_xdg_popup_unconstrain_from_box(popup->xdg_popup, &box);
  }

  void commit(hierro::World& world, entt::entity entity) {
    // Unconstraining sends a configure; doing it on every commit makes
    // clients that re-commit on configure (GTK/Qt/Chromium menus) ping
    // -pong forever. Only the initial commit needs constraining --
    // later adjustments arrive via the reposition event.
    auto* popup = world.try_get_mut<Popup>(entity);
    if (
      popup && popup->xdg_popup && popup->xdg_popup->base
      && popup->xdg_popup->base->initial_commit
    )
      unconstrain(world, entity);
  }

  void unfocus(hierro::World& world, entt::entity entity) {
    auto* popup = world.try_get_mut<Popup>(entity);
    if (!popup)
      return;
    auto parent = popup->parent;
    auto& registry = world;
    if (auto* toplevel = world.try_get_mut<Toplevel>(parent)) {
      toplevel->unfocus();
      return;
    }
    if (registry.has<LayerShell>(parent)) {
      layer_shell::unfocus(world, parent);
      return;
    }
    if (registry.has<Popup>(parent))
      unfocus(world, parent);
  }

  entt::entity output_entity(hierro::World& world, entt::entity entity) {
    auto* popup = world.try_get_mut<Popup>(entity);
    if (!popup)
      return entt::null;
    auto result = output_for_parent(world, popup->parent);
    return result != entt::null ? result : output::current(world);
  }

  void destroy(hierro::World& world, entt::entity entity) {
    auto* popup = world.try_get_mut<Popup>(entity);
    if (!popup)
      return;
    popup->listeners = wlr::SignalGroup {};
    dismiss_popups(world, entity);
    if (popup->xdg_popup && popup->xdg_popup->base) {
      popup->xdg_popup->base->data = nullptr;
      if (popup->xdg_popup->base->surface)
        popup->xdg_popup->base->surface->data = nullptr;
    }
    destroy_entity(world, entity);
    request_all_output_frames(world, true);
  }

  uint64_t id(hierro::World& world, entt::entity entity) {
    (void)world;
    return to_id(entity);
  }

} // namespace popup
} // namespace ura

namespace ura {

namespace {

  void handle_popup_commit(hierro::World& world, entt::entity entity) {
    popup::commit(world, entity);
  }

  void handle_popup_destroy(hierro::World& world, entt::entity entity) {
    popup::destroy(world, entity);
  }

} // namespace

} // namespace ura
