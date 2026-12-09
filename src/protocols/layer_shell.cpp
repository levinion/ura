#include "core/wl_listeners.hpp"
#include "protocols/protocols.hpp"

#include "core/wayland_state.hpp"
#include "internal/wlr_headers.hpp"
#include "plugins/plugins.hpp"
#include "protocols/callbacks.hpp"

namespace ura {

std::string_view LayerShellPlugin::name() const {
  return "ura_protocol_layer_shell";
}

std::vector<hierro::PluginId> LayerShellPlugin::requires_plugins() const {
  return { hierro::plugin_id<ScenePlugin>() };
}

hierro::Status LayerShellPlugin::build(hierro::App& app) {
  auto* wayland = app.world().try_resource<WaylandState>();
  if (!wayland || !wayland->display)
    return hierro::FailedPrecondition("Wayland plugin must be built first");

  auto& state = app.world().ensure_resource<LayerShellProtocolState>();
  state.layer_shell = wlr_layer_shell_v1_create(wayland->display, 4);
  wl_listeners().register_callback(
    &state.layer_shell->events.new_surface,
    on_layer_shell_new_surface,
    nullptr
  );

  app
    .add_system(
      hierro::Stage::Shutdown,
      [](hierro::World& world) -> hierro::Status {
        if (auto* state = world.try_resource<LayerShellProtocolState>())
          *state = LayerShellProtocolState {};
        return hierro::Ok();
      }
    )
    .named("layer_shell_protocol_shutdown");
  return hierro::Ok();
}

} // namespace ura
