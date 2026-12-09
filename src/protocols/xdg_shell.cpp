#include "core/wl_listeners.hpp"
#include "protocols/protocols.hpp"

#include "core/wayland_state.hpp"
#include "internal/wlr_headers.hpp"
#include "plugins/plugins.hpp"
#include "protocols/callbacks.hpp"
#include "scene/events.hpp"
#include "seat/seat.hpp"
#include "seat/seat.hpp"
#include "view/toplevel.hpp"
#include "view/view_queries.hpp"

namespace ura {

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

  auto& state = app.world().ensure_resource<XdgShellProtocolState>();
  auto& listeners = wl_listeners();

  state.xdg_shell = wlr_xdg_shell_create(wayland->display, 6);
  listeners.register_callback(
    &state.xdg_shell->events.new_toplevel,
    on_new_toplevel,
    nullptr
  );
  listeners.register_callback(
    &state.xdg_shell->events.new_popup,
    on_new_popup,
    nullptr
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
    listeners.register_callback(
      &state.toplevel_icon_manager->events.set_icon,
      on_toplevel_set_icon,
      nullptr
    );
  }

  state.server_decoration_manager =
    wlr_server_decoration_manager_create(wayland->display);
  wlr_server_decoration_manager_set_default_mode(
    state.server_decoration_manager,
    WLR_SERVER_DECORATION_MANAGER_MODE_SERVER
  );
  listeners.register_callback(
    &state.server_decoration_manager->events.new_decoration,
    on_new_server_decoration,
    nullptr
  );
  state.decoration_manager =
    wlr_xdg_decoration_manager_v1_create(wayland->display);
  listeners.register_callback(
    &state.decoration_manager->events.new_toplevel_decoration,
    on_new_toplevel_decoration,
    nullptr
  );

  state.activation = wlr_xdg_activation_v1_create(wayland->display);
  listeners.register_callback(
    &state.activation->events.request_activate,
    on_activation_request_activate,
    nullptr
  );

  auto* foreign_registry = wlr_xdg_foreign_registry_create(wayland->display);
  wlr_xdg_foreign_v1_create(wayland->display, foreign_registry);
  wlr_xdg_foreign_v2_create(wayland->display, foreign_registry);
  state.foreign_manager =
    wlr_foreign_toplevel_manager_v1_create(wayland->display);

  app.add_event<OutputLayoutChangedEvent>();
  app.world().observe<OutputLayoutChangedEvent>(
    [](hierro::World& world, const OutputLayoutChangedEvent&) {
      bool needs_refocus = false;
      for (auto* toplevel : toplevels(world)) {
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
        seat_state().focus_lru();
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
    .named("xdg_shell_protocol_shutdown");
  return hierro::Ok();
}

} // namespace ura
