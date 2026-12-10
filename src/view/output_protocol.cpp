#include "core/wlr.hpp"
#include "view/protocols.hpp"

#include "core/app.hpp"
#include "core/app.hpp"
#include "core/wlr_headers.hpp"
#include "core/app.hpp"
#include "view/protocols.hpp"
#include "scene/components.hpp"
#include "view/output.hpp"

namespace ura {

void on_new_output(hierro::World& world, wlr_output* output);
void on_output_manager_apply(
  hierro::World& world,
  wlr_output_configuration_v1* config
);
void on_output_layout_change(hierro::World& world);
void on_output_power_manager_set_mode(
  hierro::World& world,
  wlr_output_power_v1_set_mode_event* event
);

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
  state.signals.connect<wlr_output>(
    &wayland->backend->events.new_output,
    [&world](wlr_output* output) { on_new_output(world, output); }
  );
  state.signals.connect(&wayland->output_layout->events.change, [&world] {
    on_output_layout_change(world);
  });

  wlr_xdg_output_manager_v1_create(wayland->display, wayland->output_layout);
  state.output_manager = wlr_output_manager_v1_create(wayland->display);
  state.signals.connect<wlr_output_configuration_v1>(
    &state.output_manager->events.apply,
    [&world](wlr_output_configuration_v1* config) {
      on_output_manager_apply(world, config);
    }
  );
  state.output_power_manager =
    wlr_output_power_manager_v1_create(wayland->display);
  state.signals.connect<wlr_output_power_v1_set_mode_event>(
    &state.output_power_manager->events.set_mode,
    [&world](wlr_output_power_v1_set_mode_event* event) {
      on_output_power_manager_set_mode(world, event);
    }
  );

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
