#include "core/wlr.hpp"
#include "protocols/protocols.hpp"

#include "core/wayland_state.hpp"
#include "internal/wlr_headers.hpp"
#include "plugins/plugins.hpp"
#include "protocols/protocols.hpp"

namespace ura {

void on_layer_shell_new_surface(wlr_layer_surface_v1* surface);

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
  state.signals.connect<wlr_layer_surface_v1>(
    &state.layer_shell->events.new_surface,
    [](wlr_layer_surface_v1* surface) { on_layer_shell_new_surface(surface); }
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
    .named("layer_shell_protocol_shutdown")
    .before_system("wayland_destroy_backend");
  return hierro::Ok();
}

} // namespace ura
