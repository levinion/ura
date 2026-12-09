#include "core/wlr.hpp"
#include "protocols/protocols.hpp"

#include "core/schedules.hpp"
#include "core/wayland_state.hpp"
#include "internal/wlr_headers.hpp"
#include "plugins/plugins.hpp"
#include "protocols/protocols.hpp"
#include "scene/events.hpp"
#include "view/output.hpp"

namespace ura {

void on_new_output(wlr_output* output);
void on_output_manager_apply(wlr_output_configuration_v1* config);
void on_output_layout_change();
void on_output_power_manager_set_mode(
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

  auto& state = app.world().ensure_resource<OutputProtocolState>();
  state.signals.connect<wlr_output>(
    &wayland->backend->events.new_output,
    [](wlr_output* output) { on_new_output(output); }
  );
  state.signals.connect(&wayland->output_layout->events.change, [] {
    on_output_layout_change();
  });

  wlr_xdg_output_manager_v1_create(wayland->display, wayland->output_layout);
  state.output_manager = wlr_output_manager_v1_create(wayland->display);
  state.signals.connect<wlr_output_configuration_v1>(
    &state.output_manager->events.apply,
    [](wlr_output_configuration_v1* config) { on_output_manager_apply(config); }
  );
  state.output_power_manager =
    wlr_output_power_manager_v1_create(wayland->display);
  state.signals.connect<wlr_output_power_v1_set_mode_event>(
    &state.output_power_manager->events.set_mode,
    [](wlr_output_power_v1_set_mode_event* event) {
      on_output_power_manager_set_mode(event);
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
