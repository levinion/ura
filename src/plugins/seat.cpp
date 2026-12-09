#include "ura/plugins/plugins.hpp"

#include "ura/core/callback.hpp"
#include "ura/core/runtime.hpp"
#include "ura/core/server.hpp"
#include "ura/seat/seat.hpp"
#include "src/internal/wlr_headers.hpp"

namespace ura {

std::string_view SeatPlugin::name() const {
  return "ura_seat";
}

std::vector<hierro::PluginId> SeatPlugin::requires_plugins() const {
  return {
    hierro::plugin_id<WaylandPlugin>(),
    hierro::plugin_id<ScenePlugin>(),
  };
}

hierro::Status SeatPlugin::build(hierro::App& app) {
  (void)app;
  auto* server = UraServer::get_instance();
  if (!server->display || !server->runtime || !server->backend)
    return hierro::FailedPrecondition("Wayland plugin must be built first");

  server->seat = std::make_unique<UraSeat>();
  server->seat->init();
  auto& runtime = *server->runtime;

  server->keyboard_shortcuts_inhibit_manager =
    wlr_keyboard_shortcuts_inhibit_v1_create(server->display);
  runtime.register_callback(
    &server->keyboard_shortcuts_inhibit_manager->events.new_inhibitor,
    on_new_keyboard_shortcuts_inhibitor,
    nullptr
  );

  server->relative_pointer_manager =
    wlr_relative_pointer_manager_v1_create(server->display);

  server->pointer_constraints =
    wlr_pointer_constraints_v1_create(server->display);
  runtime.register_callback(
    &server->pointer_constraints->events.new_constraint,
    on_pointer_constraints_new_constraint,
    nullptr
  );

  server->tablet_manager = wlr_tablet_v2_create(server->display);

  server->virtual_pointer_manager =
    wlr_virtual_pointer_manager_v1_create(server->display);
  runtime.register_callback(
    &server->virtual_pointer_manager->events.new_virtual_pointer,
    on_new_virtual_pointer,
    nullptr
  );

  server->text_input_manager =
    wlr_text_input_manager_v3_create(server->display);
  runtime.register_callback(
    &server->text_input_manager->events.new_text_input,
    on_new_text_input,
    nullptr
  );

  server->input_method_manager =
    wlr_input_method_manager_v2_create(server->display);
  runtime.register_callback(
    &server->input_method_manager->events.new_input_method,
    on_new_input_method,
    nullptr
  );

  server->virtual_keyboard_manager =
    wlr_virtual_keyboard_manager_v1_create(server->display);
  runtime.register_callback(
    &server->virtual_keyboard_manager->events.new_virtual_keyboard,
    on_new_virtual_keyboard,
    nullptr
  );

  return hierro::Ok();
}

} // namespace ura
