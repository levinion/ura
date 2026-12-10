#include "view/layer_shell.hpp"
#include <algorithm>
#include <chrono>
#include "view/protocols.hpp"
#include "core/entity.hpp"
#include "core/wlr.hpp"
#include "core/app.hpp"
#include "core/wlr_headers.hpp"
#include "scene/scene.hpp"
#include "seat/seat.hpp"
#include "render/plugin.hpp"
#include "view/output.hpp"
#include "view/surface_extensions.hpp"
#include "view/client.hpp"
#include "view/toplevel.hpp"
#include "script/events.hpp"

namespace ura {

namespace {

  void handle_layer_shell_new_surface(
    hierro::World& world,
    wlr_layer_surface_v1* surface
  );
  void
  handle_layer_shell_surface_commit(hierro::World& world, entt::entity entity);
  void
  handle_layer_shell_surface_destroy(hierro::World& world, entt::entity entity);
  void
  handle_layer_shell_surface_map(hierro::World& world, entt::entity entity);
  void
  handle_layer_shell_surface_unmap(hierro::World& world, entt::entity entity);

  Scene& scene(hierro::World& world) {
    return world.resource<Scene>();
  }

  void dismiss_popups(hierro::World& world, entt::entity entity) {
    auto* shell = world.registry().try_get<LayerShell>(entity);
    if (!shell || !shell->surface)
      return;
    wlr::for_each_safe<wlr_xdg_popup>(
      &shell->surface->popups,
      &wlr_xdg_popup::link,
      [](wlr_xdg_popup& popup) { wlr_xdg_popup_destroy(&popup); }
    );
    (void)world;
  }

  entt::entity output_for(hierro::World& world, entt::entity entity) {
    auto* shell = world.registry().try_get<LayerShell>(entity);
    if (!shell)
      return entt::null;
    if (shell->output != entt::null) {
      auto* out = world.registry().try_get<Output>(shell->output);
      if (out)
        return shell->output;
    }
    return output::find_by_name(world, shell->output_name);
  }

} // namespace

namespace layer_shell {

  entt::entity
  spawn(hierro::World& world, wlr_layer_surface_v1* layer_surface) {
    if (!layer_surface)
      return entt::null;
    auto entity = world.spawn();
    auto& registry = world.registry();
    registry.emplace<EntityUserdata>(entity);

    auto output_entity = output::find_by_wlr(world, layer_surface->output);
    if (output_entity == entt::null)
      output_entity = output::current(world);
    if (output_entity != entt::null)
      layer_surface->output = registry.get<Output>(output_entity).handle;
    auto* out = output_entity != entt::null
      ? &registry.get<Output>(output_entity)
      : nullptr;

    auto& layer_shell = registry.emplace<LayerShell>(
      entity,
      LayerShell {
        .surface = layer_surface,
        .output_name = out ? out->name : std::string {},
        .output = output_entity,
        .layer = static_cast<LayerShellLayer>(layer_surface->pending.layer),
      }
    );
    layer_shell.world = &world;
    auto data = entity_to_userdata(entity);
    layer_surface->data = data;
    layer_surface->surface->data = data;

    scene(world).attach_layer_shell(
      entity,
      Rect<double> {},
      ZOrder {
        LayerShellView::z_index(
          static_cast<LayerShellLayer>(layer_surface->pending.layer)
        ),
        0,
      }
    );

    if (layer_surface->output)
      world.resource<SurfaceExtensionsState>().notify_scale(
        layer_surface->surface,
        layer_surface->output->scale
      );

    auto& signals = world.registry().get<LayerShell>(entity).listeners;
    signals.connect(&layer_surface->surface->events.commit, [&world, entity] {
      handle_layer_shell_surface_commit(world, entity);
    });
    signals.connect(&layer_surface->surface->events.map, [&world, entity] {
      handle_layer_shell_surface_map(world, entity);
    });
    signals.connect(&layer_surface->surface->events.unmap, [&world, entity] {
      handle_layer_shell_surface_unmap(world, entity);
    });
    signals.connect(&layer_surface->events.destroy, [&world, entity] {
      handle_layer_shell_surface_destroy(world, entity);
    });
    return entity;
  }

  entt::entity from_surface(hierro::World& world, wlr_surface* surface) {
    if (!surface)
      return entt::null;
    auto entity = entity_from_userdata(surface->data);
    return entity != entt::null && world.registry().all_of<LayerShell>(entity)
      ? entity
      : entt::null;
  }

  entt::entity from_id(hierro::World& world, uint64_t id) {
    auto entity = ura::from_id(id);
    return world.registry().valid(entity)
        && world.registry().all_of<LayerShell>(entity)
      ? entity
      : entt::null;
  }

  entt::entity
  from_layer_surface(hierro::World& world, wlr_layer_surface_v1* surface) {
    if (!surface)
      return entt::null;
    auto entity = entity_from_userdata(surface->data);
    if (entity != entt::null && world.registry().all_of<LayerShell>(entity))
      return entity;
    return from_surface(world, surface->surface);
  }

  void focus(hierro::World& world, entt::entity entity) {
    (void)world;
    auto* shell = world.registry().try_get<LayerShell>(entity);
    if (!shell || !shell->surface)
      return;
    auto keyboard = wlr_seat_get_keyboard(world.resource<SeatState>().seat);
    if (keyboard) {
      wlr_seat_keyboard_notify_enter(
        world.resource<SeatState>().seat,
        shell->surface->surface,
        keyboard->keycodes,
        keyboard->num_keycodes,
        &keyboard->modifiers
      );
    }
    shell->lru = std::chrono::steady_clock::now().time_since_epoch().count();
  }

  void unfocus(hierro::World& world, entt::entity entity) {
    dismiss_popups(world, entity);
  }

  void map(hierro::World& world, entt::entity entity) {
    auto* shell = world.registry().try_get<LayerShell>(entity);
    if (!shell)
      return;
    auto output_entity = output_for(world, entity);
    auto* out = output_entity != entt::null
      ? world.registry().try_get<Output>(output_entity)
      : nullptr;
    auto geometry =
      out ? output::logical_geometry(world, output_entity) : Rect<int> {};
    if (!out || geometry.width <= 0 || geometry.height <= 0) {
      refresh_visibility(world, entity, false);
      return;
    }
    refresh_visibility(world, entity, true);
    output::configure_layers(world, output_entity);
  }

  void unmap(hierro::World& world, entt::entity entity) {
    refresh_visibility(world, entity, false);
    auto output_entity = output_for(world, entity);
    if (output_entity != entt::null)
      output::configure_layers(world, output_entity);
  }

  void commit(hierro::World& world, entt::entity entity) {
    auto* shell = world.registry().try_get<LayerShell>(entity);
    if (!shell || !shell->surface)
      return;
    auto output_entity = output_for(world, entity);
    auto* out = output_entity != entt::null
      ? world.registry().try_get<Output>(output_entity)
      : nullptr;
    if (!out)
      return;

    auto* surface = shell->surface->surface;
    if (surface->current.width > 0 && surface->current.height > 0) {
      scene(world).set_surface_content(
        entity,
        SurfaceContent {
          .geometry =
            Rect<int> {
              .width = surface->current.width,
              .height = surface->current.height,
            },
        }
      );
      scene(world).sync_scene_node(entity);
    }

    auto layer_changed = false;
    if (
      shell->surface->initialized
      && shell->surface->current.committed & WLR_LAYER_SURFACE_V1_STATE_LAYER
    ) {
      shell->layer =
        static_cast<LayerShellLayer>(shell->surface->current.layer);
      set_scene_layer(world, entity, LayerShellView::z_index(shell->layer));
      layer_changed = true;
    }

    auto output_geo = output::logical_geometry(world, output_entity);
    if (output_geo.width <= 0 || output_geo.height <= 0)
      return;

    auto width = shell->surface->current.desired_width;
    auto height = shell->surface->current.desired_height;
    if (width == 0)
      width = output_geo.width;
    if (height == 0)
      height = output_geo.height;
    if (
      layer_changed || width != shell->surface->current.actual_width
      || height != shell->surface->current.actual_height
    ) {
      if (width <= 0 || height <= 0)
        return;
      output::configure_layers(world, output_entity);
    }

    if (shell->surface->initial_commit && focusable(world, entity))
      world.resource<SeatState>().focus_layer_shell(entity);
  }

  void configure(
    hierro::World& world,
    entt::entity entity,
    wlr_box* full_area,
    wlr_box* usable_area
  ) {
    auto* shell = world.registry().try_get<LayerShell>(entity);
    if (!shell || !shell->surface || !full_area || !usable_area)
      return;
    if (!shell->surface->initialized)
      return;
    auto* state = &shell->surface->current;
    auto bounds = state->exclusive_zone == -1 ? *full_area : *usable_area;
    wlr_box box = {
      .x = 0,
      .y = 0,
      .width = static_cast<int>(state->desired_width),
      .height = static_cast<int>(state->desired_height),
    };
    if (box.width == 0) {
      box.x = bounds.x + state->margin.left;
      box.width = bounds.width - (state->margin.left + state->margin.right);
    } else if (
      state->anchor & ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT
      && state->anchor & ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT
    ) {
      box.x = bounds.x + bounds.width / 2 - box.width / 2;
    } else if (state->anchor & ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT) {
      box.x = bounds.x + state->margin.left;
    } else if (state->anchor & ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT) {
      box.x = bounds.x + bounds.width - box.width - state->margin.right;
    } else {
      box.x = bounds.x + bounds.width / 2 - box.width / 2;
    }
    if (box.height == 0) {
      box.y = bounds.y + state->margin.top;
      box.height = bounds.height - (state->margin.top + state->margin.bottom);
    } else if (
      state->anchor & ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP
      && state->anchor & ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM
    ) {
      box.y = bounds.y + bounds.height / 2 - box.height / 2;
    } else if (state->anchor & ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP) {
      box.y = bounds.y + state->margin.top;
    } else if (state->anchor & ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM) {
      box.y = bounds.y + bounds.height - box.height - state->margin.bottom;
    } else {
      box.y = bounds.y + bounds.height / 2 - box.height / 2;
    }

    scene(world).set_layout_target(
      entity,
      Rect<double> {
        .x = static_cast<double>(box.x),
        .y = static_cast<double>(box.y),
        .width = static_cast<double>(box.width),
        .height = static_cast<double>(box.height),
      }
    );
    scene(world).set_surface_content(
      entity,
      SurfaceContent {
        .geometry =
          Rect<int> {
            .width = box.width,
            .height = box.height,
          },
      }
    );
    scene(world).sync_scene_node(entity);
    wlr_layer_surface_v1_configure(shell->surface, box.width, box.height);

    if (shell->surface->surface->mapped && state->exclusive_zone > 0) {
      auto edge = wlr_layer_surface_v1_get_exclusive_edge(shell->surface);
      switch (edge) {
        case WLR_EDGE_NONE:
          break;
        case WLR_EDGE_TOP:
          usable_area->y += state->exclusive_zone + state->margin.top;
          usable_area->height -= state->exclusive_zone + state->margin.top;
          break;
        case WLR_EDGE_BOTTOM:
          usable_area->height -= state->exclusive_zone + state->margin.bottom;
          break;
        case WLR_EDGE_LEFT:
          usable_area->x += state->exclusive_zone + state->margin.left;
          usable_area->width -= state->exclusive_zone + state->margin.left;
          break;
        case WLR_EDGE_RIGHT:
          usable_area->width -= state->exclusive_zone + state->margin.right;
          break;
      }
      usable_area->width = std::max(usable_area->width, 0);
      usable_area->height = std::max(usable_area->height, 0);
    }
  }

  void refresh_visibility(
    hierro::World& world,
    entt::entity entity,
    bool output_enabled
  ) {
    auto* shell = world.registry().try_get<LayerShell>(entity);
    if (!shell || !shell->surface || !shell->surface->surface)
      return;
    scene(world).set_visible(
      entity,
      output_enabled && shell->surface->surface->mapped
    );
  }

  void set_scene_layer(hierro::World& world, entt::entity entity, int z) {
    scene(world).set_layer(entity, z);
    scene(world).raise(entity);
  }

  void destroy(hierro::World& world, entt::entity entity) {
    auto* shell = world.registry().try_get<LayerShell>(entity);
    if (!shell)
      return;
    shell->listeners = wlr::SignalGroup {};
    auto output_entity = output_for(world, entity);
    dismiss_popups(world, entity);
    // Remove the role from output queries before reconfiguring the remaining
    // layer surfaces.
    shell->output = entt::null;
    if (output_entity != entt::null)
      output::configure_layers(world, output_entity);
    destroy_entity(world, entity);
    request_all_output_frames(world, true);
  }

  uint64_t id(hierro::World& world, entt::entity entity) {
    (void)world;
    return to_id(entity);
  }

  bool focusable(hierro::World& world, entt::entity entity) {
    auto* shell = world.registry().try_get<LayerShell>(entity);
    return shell && shell->surface
      && shell->surface->current.keyboard_interactive
      != ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_NONE;
  }

  std::vector<entt::entity> all(hierro::World& world) {
    std::vector<entt::entity> result;
    auto view = world.registry().view<LayerShell>();
    for (auto entity : view) result.push_back(entity);
    return result;
  }

} // namespace layer_shell
} // namespace ura

namespace ura {

namespace {

  void handle_layer_shell_new_surface(
    hierro::World& world,
    wlr_layer_surface_v1* surface
  ) {
    layer_shell::spawn(world, surface);
  }

  void
  handle_layer_shell_surface_commit(hierro::World& world, entt::entity entity) {
    layer_shell::commit(world, entity);
  }

  void handle_layer_shell_surface_destroy(
    hierro::World& world,
    entt::entity entity
  ) {
    layer_shell::destroy(world, entity);
  }

  void
  handle_layer_shell_surface_map(hierro::World& world, entt::entity entity) {
    layer_shell::map(world, entity);
  }

  void
  handle_layer_shell_surface_unmap(hierro::World& world, entt::entity entity) {
    layer_shell::unmap(world, entity);
  }

} // namespace

namespace layer_shell {

  void install_protocols(hierro::World& world, LayerShellProtocolState& state) {
    state.signals.connect<wlr_layer_surface_v1>(
      &state.layer_shell->events.new_surface,
      [&world](wlr_layer_surface_v1* surface) {
        handle_layer_shell_new_surface(world, surface);
      }
    );
  }

} // namespace layer_shell

} // namespace ura
