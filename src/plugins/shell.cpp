#include "ura/plugins/plugins.hpp"

#include <iterator>

#include "ura/core/callback.hpp"
#include "ura/core/runtime.hpp"
#include "ura/core/server.hpp"
#include "src/internal/wlr_headers.hpp"

namespace ura {

std::string_view ShellPlugin::name() const {
  return "ura_shell";
}

std::vector<hierro::PluginId> ShellPlugin::requires_plugins() const {
  return {
    hierro::plugin_id<WaylandPlugin>(),
    hierro::plugin_id<HierroRenderPlugin>(),
    hierro::plugin_id<ScenePlugin>(),
  };
}

hierro::Status ShellPlugin::build(hierro::App& app) {
  (void)app;
  auto* server = UraServer::get_instance();
  if (!server->display || !server->runtime || !server->output_layout)
    return hierro::FailedPrecondition("Wayland plugin must be built first");

  auto& runtime = *server->runtime;

  runtime.register_callback(
    &server->backend->events.new_output,
    on_new_output,
    nullptr
  );
  runtime.register_callback(
    &server->output_layout->events.change,
    on_output_layout_change,
    nullptr
  );

  wlr_xdg_output_manager_v1_create(server->display, server->output_layout);
  server->output_manager = wlr_output_manager_v1_create(server->display);
  runtime.register_callback(
    &server->output_manager->events.apply,
    on_output_manager_apply,
    nullptr
  );
  server->output_power_manager =
    wlr_output_power_manager_v1_create(server->display);
  runtime.register_callback(
    &server->output_power_manager->events.set_mode,
    on_output_power_manager_set_mode,
    nullptr
  );

  server->xdg_shell = wlr_xdg_shell_create(server->display, 6);
  runtime.register_callback(
    &server->xdg_shell->events.new_toplevel,
    on_new_toplevel,
    nullptr
  );
  runtime.register_callback(
    &server->xdg_shell->events.new_popup,
    on_new_popup,
    nullptr
  );

  server->toplevel_icon_manager =
    wlr_xdg_toplevel_icon_manager_v1_create(server->display, 1);
  if (server->toplevel_icon_manager) {
    int sizes[] = { 16, 24, 32, 48, 64 };
    wlr_xdg_toplevel_icon_manager_v1_set_sizes(
      server->toplevel_icon_manager,
      sizes,
      std::size(sizes)
    );
    runtime.register_callback(
      &server->toplevel_icon_manager->events.set_icon,
      on_toplevel_set_icon,
      nullptr
    );
  }

  server->server_decoration_manager =
    wlr_server_decoration_manager_create(server->display);
  wlr_server_decoration_manager_set_default_mode(
    server->server_decoration_manager,
    WLR_SERVER_DECORATION_MANAGER_MODE_SERVER
  );
  runtime.register_callback(
    &server->server_decoration_manager->events.new_decoration,
    on_new_server_decoration,
    nullptr
  );
  server->decoration_manager =
    wlr_xdg_decoration_manager_v1_create(server->display);
  runtime.register_callback(
    &server->decoration_manager->events.new_toplevel_decoration,
    on_new_toplevel_decoration,
    nullptr
  );

  server->layer_shell = wlr_layer_shell_v1_create(server->display, 4);
  runtime.register_callback(
    &server->layer_shell->events.new_surface,
    on_layer_shell_new_surface,
    nullptr
  );

  server->activation = wlr_xdg_activation_v1_create(server->display);
  runtime.register_callback(
    &server->activation->events.request_activate,
    on_activation_request_activate,
    nullptr
  );

  auto* foreign_registry = wlr_xdg_foreign_registry_create(server->display);
  wlr_xdg_foreign_v1_create(server->display, foreign_registry);
  wlr_xdg_foreign_v2_create(server->display, foreign_registry);
  server->foreign_manager =
    wlr_foreign_toplevel_manager_v1_create(server->display);

  server->idle_notifier = wlr_idle_notifier_v1_create(server->display);
  server->idle_inhibit_manager = wlr_idle_inhibit_v1_create(server->display);
  runtime.register_callback(
    &server->idle_inhibit_manager->events.new_inhibitor,
    on_new_idle_inhibitor,
    nullptr
  );

  server->session_lock_manager =
    wlr_session_lock_manager_v1_create(server->display);
  runtime.register_callback(
    &server->session_lock_manager->events.new_lock,
    on_new_session_lock,
    nullptr
  );

  wlr_data_device_manager_create(server->display);
  wlr_export_dmabuf_manager_v1_create(server->display);
  wlr_primary_selection_v1_device_manager_create(server->display);
  wlr_fractional_scale_manager_v1_create(server->display, 1);
  wlr_viewporter_create(server->display);
  wlr_single_pixel_buffer_manager_v1_create(server->display);
  wlr_screencopy_manager_v1_create(server->display);
  wlr_ext_image_copy_capture_manager_v1_create(server->display, 1);
  wlr_ext_output_image_capture_source_manager_v1_create(server->display, 1);
  wlr_ext_data_control_manager_v1_create(server->display, 1);
  wlr_alpha_modifier_v1_create(server->display);

  return hierro::Ok();
}

} // namespace ura
