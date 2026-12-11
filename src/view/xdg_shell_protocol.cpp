#include "view/protocols.hpp"
#include "core/app.hpp"
#include "core/wlr_headers.hpp"
#include "scene/components.hpp"
#include "seat/seat.hpp"
#include "view/client.hpp"
#include "view/popup.hpp"
#include "view/toplevel.hpp"
#include "view/layer_shell.hpp"

namespace ura {
namespace {

  void apply_server_decoration(
    hierro::World& world,
    wlr_xdg_toplevel_decoration_v1* decoration
  ) {
    if (!decoration || !decoration->toplevel)
      return;
    auto* toplevel = Toplevel::from(world, decoration->toplevel->base->surface);
    if (toplevel && toplevel->handle->base->initialized)
      wlr_xdg_toplevel_decoration_v1_set_mode(
        decoration,
        WLR_XDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE
      );
  }

  void attach_toplevel_decoration(
    hierro::World& world,
    wlr_xdg_toplevel_decoration_v1* decoration
  ) {
    if (!decoration || !decoration->toplevel)
      return;
    auto* toplevel = Toplevel::from(world, decoration->toplevel->base->surface);
    if (!toplevel)
      return;
    toplevel->decoration = decoration;
    auto* state = world.try_resource<XdgShellProtocolState>();
    if (!state)
      return;
    auto& signals = state->decorations[decoration];
    signals.connect(&decoration->events.request_mode, [&world, decoration] {
      apply_server_decoration(world, decoration);
    });
    signals.connect(&decoration->events.destroy, [&world, decoration] {
      if (
        decoration->toplevel && decoration->toplevel->base
        && decoration->toplevel->base->surface
      ) {
        if (auto* toplevel = Toplevel::from(
              world, decoration->toplevel->base->surface
            );
            toplevel && toplevel->decoration == decoration)
          toplevel->decoration = nullptr;
      }
      auto* state = world.try_resource<XdgShellProtocolState>();
      if (state)
        state->decorations.erase(decoration);
    });
    apply_server_decoration(world, decoration);
  }

  void attach_server_decoration(
    hierro::World& world,
    wlr_server_decoration* decoration
  ) {
    auto* state = world.try_resource<XdgShellProtocolState>();
    if (!state)
      return;
    auto& signals = state->server_decorations[decoration];
    signals.connect(&decoration->events.mode, [] {});
    signals.connect(&decoration->events.destroy, [&world, decoration] {
      auto* state = world.try_resource<XdgShellProtocolState>();
      if (state)
        state->server_decorations.erase(decoration);
    });
  }

} // namespace

std::string_view XdgShellPlugin::name() const {
  return "ura_protocol_xdg_shell";
}

std::vector<hierro::PluginId> XdgShellPlugin::requires_plugins() const {
  return {
    hierro::plugin_id<OutputProtocolPlugin>(),
    hierro::plugin_id<ScenePlugin>(),
  };
}

hierro::Status XdgShellPlugin::build(hierro::App& app) {
  auto* wayland = app.world().try_resource<WaylandState>();
  if (!wayland || !wayland->display)
    return hierro::FailedPrecondition("Wayland plugin must be built first");

  auto& world = app.world();
  auto& state = world.ensure_resource<XdgShellProtocolState>();

  state.xdg_shell = wlr_xdg_shell_create(wayland->display, 6);
  state.signals.connect<wlr_xdg_toplevel>(
    &state.xdg_shell->events.new_toplevel,
    [&world](wlr_xdg_toplevel* toplevel) { toplevel::spawn(world, toplevel); }
  );
  state.signals.connect<wlr_xdg_popup>(
    &state.xdg_shell->events.new_popup,
    [&world](wlr_xdg_popup* popup) { popup::spawn(world, popup); }
  );

  state.toplevel_icon_manager =
    wlr_xdg_toplevel_icon_manager_v1_create(wayland->display, 1);
  if (state.toplevel_icon_manager) {
    int sizes[] = { 16, 24, 32, 48, 64 };
    wlr_xdg_toplevel_icon_manager_v1_set_sizes(
      state.toplevel_icon_manager,
      sizes,
      std::size(sizes)
    );
    state.signals.connect<wlr_xdg_toplevel_icon_manager_v1_set_icon_event>(
      &state.toplevel_icon_manager->events.set_icon,
      [&world](wlr_xdg_toplevel_icon_manager_v1_set_icon_event* event) {
        if (!event || !event->toplevel)
          return;
        auto* toplevel = Toplevel::from(world, event->toplevel->base->surface);
        if (toplevel)
          toplevel->set_icon(event->icon);
      }
    );
  }

  state.server_decoration_manager =
    wlr_server_decoration_manager_create(wayland->display);
  wlr_server_decoration_manager_set_default_mode(
    state.server_decoration_manager,
    WLR_SERVER_DECORATION_MANAGER_MODE_SERVER
  );
  state.signals.connect<wlr_server_decoration>(
    &state.server_decoration_manager->events.new_decoration,
    [&world](wlr_server_decoration* decoration) {
      attach_server_decoration(world, decoration);
    }
  );
  state.decoration_manager =
    wlr_xdg_decoration_manager_v1_create(wayland->display);
  state.signals.connect<wlr_xdg_toplevel_decoration_v1>(
    &state.decoration_manager->events.new_toplevel_decoration,
    [&world](wlr_xdg_toplevel_decoration_v1* decoration) {
      attach_toplevel_decoration(world, decoration);
    }
  );

  state.activation = wlr_xdg_activation_v1_create(wayland->display);
  state.signals.connect<wlr_xdg_activation_v1_request_activate_event>(
    &state.activation->events.request_activate,
    [&world](wlr_xdg_activation_v1_request_activate_event* event) {
      auto client = Client::from(world, event->surface);
      if (client.type == SurfaceType::Toplevel) {
        if (auto* toplevel = client.toplevel())
          toplevel->activate();
      }
    }
  );

  auto* foreign_registry = wlr_xdg_foreign_registry_create(wayland->display);
  wlr_xdg_foreign_v1_create(wayland->display, foreign_registry);
  wlr_xdg_foreign_v2_create(wayland->display, foreign_registry);
  state.foreign_manager =
    wlr_foreign_toplevel_manager_v1_create(wayland->display);

  app.add_event<OutputLayoutChangedEvent>();
  world.observe<OutputLayoutChangedEvent>(
    [](hierro::World& world, const OutputLayoutChangedEvent&) {
      bool needs_refocus = false;
      for (auto* toplevel : toplevel::all(world)) {
        toplevel->update_output();
        auto* surface = toplevel->handle->base->surface;
        if (!surface->mapped)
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
        world.resource<SeatState>().focus_lru();
    }
  );

  app
    .add_system(
      hierro::Stage::Shutdown,
      [](hierro::World& world) -> hierro::Status {
        if (auto* state = world.try_resource<XdgShellProtocolState>())
          *state = XdgShellProtocolState {};
        return hierro::Ok();
      }
    )
    .named("xdg_shell_protocol_shutdown")
    .before_system("wayland_destroy_backend");
  return hierro::Ok();
}

} // namespace ura
