#include "core/wlr.hpp"
#include "view/protocols.hpp"
#include "core/app.hpp"
#include "core/wlr_headers.hpp"
#include "scene/components.hpp"
#include "view/output.hpp"

namespace ura {

std::string_view OutputProtocolPlugin::name() const {
  return "ura_protocol_output";
}

std::vector<hierro::PluginId> OutputProtocolPlugin::requires_plugins() const {
  return {
    hierro::plugin_id<WaylandPlugin>(),
    hierro::plugin_id<ScenePlugin>(),
  };
}

hierro::Status OutputProtocolPlugin::build(hierro::App& app) {
  auto* wayland = app.world().try_resource<WaylandState>();
  if (
    !wayland || !wayland->display || !wayland->backend
    || !wayland->output_layout
  )
    return hierro::FailedPrecondition("Wayland plugin must be built first");

  auto& world = app.world();
  auto& state = world.ensure_resource<OutputProtocolState>();
  state.world = &world;
  wlr_xdg_output_manager_v1_create(wayland->display, wayland->output_layout);
  state.output_manager = wlr_output_manager_v1_create(wayland->display);
  state.output_power_manager =
    wlr_output_power_manager_v1_create(wayland->display);
  output::install_protocols(world, state);

  app.add_event<OutputLayoutChangedEvent>();
  app
    .add_system(
      hierro::Stage::Shutdown,
      [](hierro::World& world) -> hierro::Status {
        if (auto* state = world.try_resource<OutputProtocolState>())
          *state = OutputProtocolState {};
        return hierro::Ok();
      }
    )
    .named("output_protocol_shutdown")
    .before_system("wayland_destroy_backend");
  return hierro::Ok();
}

} // namespace ura
