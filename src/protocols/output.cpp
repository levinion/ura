#include "core/wl_listeners.hpp"
#include "protocols/protocols.hpp"

#include "core/schedules.hpp"
#include "core/wayland_state.hpp"
#include "internal/wlr_headers.hpp"
#include "plugins/plugins.hpp"
#include "protocols/callbacks.hpp"
#include "scene/events.hpp"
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

  auto& state = app.world().ensure_resource<OutputProtocolState>();
  auto& listeners = wl_listeners();
  listeners.register_callback(
    &wayland->backend->events.new_output,
    on_new_output,
    nullptr
  );
  listeners.register_callback(
    &wayland->output_layout->events.change,
    on_output_layout_change,
    nullptr
  );

  wlr_xdg_output_manager_v1_create(wayland->display, wayland->output_layout);
  state.output_manager = wlr_output_manager_v1_create(wayland->display);
  listeners.register_callback(
    &state.output_manager->events.apply,
    on_output_manager_apply,
    nullptr
  );
  state.output_power_manager =
    wlr_output_power_manager_v1_create(wayland->display);
  listeners.register_callback(
    &state.output_power_manager->events.set_mode,
    on_output_power_manager_set_mode,
    nullptr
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
    .named("output_protocol_shutdown");
  return hierro::Ok();
}

} // namespace ura
