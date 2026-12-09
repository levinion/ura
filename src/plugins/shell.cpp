#include "plugins/plugins.hpp"

#include <iterator>

#include "core/wl_callbacks.hpp"
#include "core/wl_listeners.hpp"
#include "core/runtime_state.hpp"
#include "core/wl_listeners.hpp"
#include "view/shell_state.hpp"
#include "core/wayland_state.hpp"
#include "internal/wlr_headers.hpp"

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
  auto* wayland = app.world().try_resource<WaylandState>();
  if (!wayland || !wayland->display || !wayland->output_layout)
    return hierro::FailedPrecondition("Wayland plugin must be built first");

  auto& runtime = wl_listeners();
  auto& shell = app.world().ensure_resource<ShellState>();

  runtime.register_callback(
    &wayland->backend->events.new_output,
    on_new_output,
    nullptr
  );
  runtime.register_callback(
    &wayland->output_layout->events.change,
    on_output_layout_change,
    nullptr
  );

  wlr_xdg_output_manager_v1_create(wayland->display, wayland->output_layout);
  shell.output_manager = wlr_output_manager_v1_create(wayland->display);
  runtime.register_callback(
    &shell.output_manager->events.apply,
    on_output_manager_apply,
    nullptr
  );
  shell.output_power_manager =
    wlr_output_power_manager_v1_create(wayland->display);
  runtime.register_callback(
    &shell.output_power_manager->events.set_mode,
    on_output_power_manager_set_mode,
    nullptr
  );

  shell.xdg_shell = wlr_xdg_shell_create(wayland->display, 6);
  runtime.register_callback(
    &shell.xdg_shell->events.new_toplevel,
    on_new_toplevel,
    nullptr
  );
  runtime.register_callback(
    &shell.xdg_shell->events.new_popup,
    on_new_popup,
    nullptr
  );

  shell.toplevel_icon_manager =
    wlr_xdg_toplevel_icon_manager_v1_create(wayland->display, 1);
  if (shell.toplevel_icon_manager) {
    int sizes[] = { 16, 24, 32, 48, 64 };
    wlr_xdg_toplevel_icon_manager_v1_set_sizes(
      shell.toplevel_icon_manager,
      sizes,
      std::size(sizes)
    );
    runtime.register_callback(
      &shell.toplevel_icon_manager->events.set_icon,
      on_toplevel_set_icon,
      nullptr
    );
  }

  shell.server_decoration_manager =
    wlr_server_decoration_manager_create(wayland->display);
  wlr_server_decoration_manager_set_default_mode(
    shell.server_decoration_manager,
    WLR_SERVER_DECORATION_MANAGER_MODE_SERVER
  );
  runtime.register_callback(
    &shell.server_decoration_manager->events.new_decoration,
    on_new_server_decoration,
    nullptr
  );
  shell.decoration_manager =
    wlr_xdg_decoration_manager_v1_create(wayland->display);
  runtime.register_callback(
    &shell.decoration_manager->events.new_toplevel_decoration,
    on_new_toplevel_decoration,
    nullptr
  );

  shell.layer_shell = wlr_layer_shell_v1_create(wayland->display, 4);
  runtime.register_callback(
    &shell.layer_shell->events.new_surface,
    on_layer_shell_new_surface,
    nullptr
  );

  shell.activation = wlr_xdg_activation_v1_create(wayland->display);
  runtime.register_callback(
    &shell.activation->events.request_activate,
    on_activation_request_activate,
    nullptr
  );

  auto* foreign_registry = wlr_xdg_foreign_registry_create(wayland->display);
  wlr_xdg_foreign_v1_create(wayland->display, foreign_registry);
  wlr_xdg_foreign_v2_create(wayland->display, foreign_registry);
  shell.foreign_manager =
    wlr_foreign_toplevel_manager_v1_create(wayland->display);

  shell.idle_notifier = wlr_idle_notifier_v1_create(wayland->display);
  shell.idle_inhibit_manager = wlr_idle_inhibit_v1_create(wayland->display);
  runtime.register_callback(
    &shell.idle_inhibit_manager->events.new_inhibitor,
    on_new_idle_inhibitor,
    nullptr
  );

  shell.session_lock_manager =
    wlr_session_lock_manager_v1_create(wayland->display);
  runtime.register_callback(
    &shell.session_lock_manager->events.new_lock,
    on_new_session_lock,
    nullptr
  );

  wlr_data_device_manager_create(wayland->display);
  wlr_export_dmabuf_manager_v1_create(wayland->display);
  wlr_primary_selection_v1_device_manager_create(wayland->display);
  wlr_fractional_scale_manager_v1_create(wayland->display, 1);
  wlr_viewporter_create(wayland->display);
  wlr_single_pixel_buffer_manager_v1_create(wayland->display);
  wlr_screencopy_manager_v1_create(wayland->display);
  wlr_ext_image_copy_capture_manager_v1_create(wayland->display, 1);
  wlr_ext_output_image_capture_source_manager_v1_create(wayland->display, 1);
  wlr_ext_data_control_manager_v1_create(wayland->display, 1);
  wlr_alpha_modifier_v1_create(wayland->display);

  app
    .add_system(
      hierro::Stage::Shutdown,
      [](hierro::World& world) -> hierro::Status {
        if (auto* shell = world.try_resource<ShellState>())
          *shell = ShellState {};
        return hierro::Ok();
      }
    )
    .named("shell_shutdown")
    .after_system("wayland_destroy_clients");

  return hierro::Ok();
}

} // namespace ura
