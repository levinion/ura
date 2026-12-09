#include <memory>
#include <cstdlib>
#include "ura/core/dispatcher.hpp"
#include "ura/core/log.hpp"
#include "ura/seat/cursor.hpp"
#include "ura/seat/seat.hpp"
#include "ura/core/server.hpp"
#include "ura/core/callback.hpp"
#include "ura/core/runtime.hpp"
#include "src/internal/wlr_headers.hpp"
#include "ura/view/view.hpp"
#include "ura/core/lua.hpp"
#include "ura/render/backend.hpp"
#include "ura/render/effect_registry.hpp"
#include "ura/ext_workspace.hpp"
#include <sys/epoll.h>

namespace ura {

Status UraServer::init() {
  this->setup_signal();
  this->logger = UraLogger::init();
  this->runtime = UraRuntime::init();
  this->entities = std::make_unique<UraEntityRegistry>();
  this->effects = std::make_unique<EffectRegistry>();
  this->view = UraView::init(*this->entities);
  ASSIGN_OR_RETURN(this->dispatcher, UraDispatcher<128>::init());
  this->lua = Lua::init();

  RETURN_IF_ERROR(this->setup_base());
  RETURN_IF_ERROR(this->setup_ipc());
  this->setup_drm();
  this->setup_compositor();
  this->setup_output();
  this->setup_toplevel();
  this->setup_popup();
  this->setup_decoration();
  this->setup_layer_shell();
  this->setup_seat();
  this->setup_idle();
  this->setup_session_lock();
  this->setup_activation();
  this->setup_foreign();
  this->setup_text_input();
  this->setup_others();
  return Ok();
}

Status UraServer::setup_base() {
  this->display = wl_display_create();
  if (!this->display)
    return ResourceExhausted("failed to create Wayland display");
  this->ext_workspace = UraExtWorkspace::create(this->display);

  auto event_loop = wl_display_get_event_loop(this->display);
  this->backend = wlr_backend_autocreate(event_loop, &this->session);
  if (!this->backend)
    return DeviceError("failed to create wlroots backend");

  this->renderer = ura_renderer_create(this->backend);
  if (!this->renderer)
    return DeviceError("failed to create renderer");
#if defined(URA_RENDERER_HIERRO)
  log::info("Using hierro/Vulkan renderer backend");
#else
  log::info("Using raylib/GLES2 renderer backend");
#endif

  this->allocator = wlr_allocator_autocreate(this->backend, this->renderer);
  if (!this->allocator)
    return ResourceExhausted("failed to create wlroots allocator");

  return Ok();
}

void UraServer::setup_compositor() {
  wlr_compositor_create(this->display, 5, this->renderer);
  wlr_subcompositor_create(this->display);
}

void UraServer::setup_drm() {
  wlr_drm_lease_v1_manager_create(this->display, this->backend);
  auto drm_fd = wlr_renderer_get_drm_fd(this->renderer);
  if (drm_fd > 0)
    wlr_linux_drm_syncobj_manager_v1_create(this->display, 1, drm_fd);
}

void UraServer::setup_output() {
  // create output layout
  this->output_layout = wlr_output_layout_create(this->display);

  this->runtime->register_callback(
    &this->backend->events.new_output,
    on_new_output,
    nullptr
  );

  this->runtime->register_callback(
    &this->output_layout->events.change,
    on_output_layout_change,
    nullptr
  );

  // output_manager_v1
  wlr_xdg_output_manager_v1_create(this->display, this->output_layout);
  this->output_manager = wlr_output_manager_v1_create(this->display);
  this->runtime->register_callback(
    &this->output_manager->events.apply,
    on_output_manager_apply,
    nullptr
  );
  // output_power_manager_v1
  this->output_power_manager =
    wlr_output_power_manager_v1_create(this->display);
  this->runtime->register_callback(
    &this->output_power_manager->events.set_mode,
    on_output_power_manager_set_mode,
    nullptr
  );
}

void UraServer::setup_toplevel() {
  // create xdg_shell
  this->xdg_shell = wlr_xdg_shell_create(this->display, 6);
  // new toplevel callback
  this->runtime->register_callback(
    &this->xdg_shell->events.new_toplevel,
    on_new_toplevel,
    nullptr
  );

  this->toplevel_icon_manager =
    wlr_xdg_toplevel_icon_manager_v1_create(this->display, 1);
  if (this->toplevel_icon_manager) {
    int sizes[] = { 16, 24, 32, 48, 64 };
    wlr_xdg_toplevel_icon_manager_v1_set_sizes(
      this->toplevel_icon_manager,
      sizes,
      std::size(sizes)
    );
    this->runtime->register_callback(
      &this->toplevel_icon_manager->events.set_icon,
      on_toplevel_set_icon,
      nullptr
    );
  }
}

void UraServer::setup_popup() {
  this->runtime->register_callback(
    &this->xdg_shell->events.new_popup,
    on_new_popup,
    nullptr
  );
}

void UraServer::setup_seat() {
  this->seat = std::make_unique<UraSeat>();
  this->seat->init();

  // keyboard shortcuts inhibitor protocol
  this->keyboard_shortcuts_inhibit_manager =
    wlr_keyboard_shortcuts_inhibit_v1_create(this->display);
  this->runtime->register_callback(
    &this->keyboard_shortcuts_inhibit_manager->events.new_inhibitor,
    on_new_keyboard_shortcuts_inhibitor,
    nullptr
  );

  // relative pointer protocol
  this->relative_pointer_manager =
    wlr_relative_pointer_manager_v1_create(this->display);

  // pointer pointer constraints protocol
  this->pointer_constraints = wlr_pointer_constraints_v1_create(this->display);
  this->runtime->register_callback(
    &this->pointer_constraints->events.new_constraint,
    on_pointer_constraints_new_constraint,
    nullptr
  );

  // tablet protocol
  this->tablet_manager = wlr_tablet_v2_create(this->display);

  // virtual pointer protocol
  this->virtual_pointer_manager =
    wlr_virtual_pointer_manager_v1_create(this->display);
  this->runtime->register_callback(
    &this->virtual_pointer_manager->events.new_virtual_pointer,
    on_new_virtual_pointer,
    nullptr
  );
}

void UraServer::setup_decoration() {
  this->server_decoration_manager =
    wlr_server_decoration_manager_create(this->display);
  wlr_server_decoration_manager_set_default_mode(
    server_decoration_manager,
    WLR_SERVER_DECORATION_MANAGER_MODE_SERVER
  );
  this->runtime->register_callback(
    &this->server_decoration_manager->events.new_decoration,
    on_new_server_decoration,
    nullptr
  );
  this->decoration_manager =
    wlr_xdg_decoration_manager_v1_create(this->display);
  this->runtime->register_callback(
    &this->decoration_manager->events.new_toplevel_decoration,
    on_new_toplevel_decoration,
    nullptr
  );
}

void UraServer::setup_layer_shell() {
  this->layer_shell = wlr_layer_shell_v1_create(this->display, 4);
  this->runtime->register_callback(
    &this->layer_shell->events.new_surface,
    on_layer_shell_new_surface,
    nullptr
  );
}

void UraServer::setup_activation() {
  this->activation = wlr_xdg_activation_v1_create(this->display);
  this->runtime->register_callback(
    &this->activation->events.request_activate,
    on_activation_request_activate,
    nullptr
  );
}

void UraServer::setup_foreign() {
  auto foreign_registry = wlr_xdg_foreign_registry_create(this->display);
  wlr_xdg_foreign_v1_create(this->display, foreign_registry);
  wlr_xdg_foreign_v2_create(this->display, foreign_registry);
  this->foreign_manager = wlr_foreign_toplevel_manager_v1_create(this->display);
}

void UraServer::setup_text_input() {
  this->text_input_manager = wlr_text_input_manager_v3_create(this->display);
  this->runtime->register_callback(
    &this->text_input_manager->events.new_text_input,
    on_new_text_input,
    nullptr
  );

  this->input_method_manager =
    wlr_input_method_manager_v2_create(this->display);
  this->runtime->register_callback(
    &this->input_method_manager->events.new_input_method,
    on_new_input_method,
    nullptr
  );

  this->virtual_keyboard_manager =
    wlr_virtual_keyboard_manager_v1_create(this->display);
  this->runtime->register_callback(
    &this->virtual_keyboard_manager->events.new_virtual_keyboard,
    on_new_virtual_keyboard,
    nullptr
  );
}

void UraServer::setup_idle() {
  this->idle_notifier = wlr_idle_notifier_v1_create(this->display);
  this->idle_inhibit_manager = wlr_idle_inhibit_v1_create(this->display);
  this->runtime->register_callback(
    &this->idle_inhibit_manager->events.new_inhibitor,
    on_new_idle_inhibitor,
    nullptr
  );
}

void UraServer::setup_session_lock() {
  this->session_lock_manager =
    wlr_session_lock_manager_v1_create(this->display);
  this->runtime->register_callback(
    &this->session_lock_manager->events.new_lock,
    on_new_session_lock,
    nullptr
  );
}

void UraServer::setup_others() {
  wlr_data_device_manager_create(this->display);
  wlr_linux_dmabuf_v1_create_with_renderer(this->display, 4, this->renderer);
  wlr_export_dmabuf_manager_v1_create(this->display);
  wlr_primary_selection_v1_device_manager_create(this->display);
  wlr_shm_create_with_renderer(this->display, 2, this->renderer);
  wlr_fractional_scale_manager_v1_create(this->display, 1);
  wlr_viewporter_create(this->display);
  wlr_single_pixel_buffer_manager_v1_create(this->display);
  wlr_screencopy_manager_v1_create(this->display);
  wlr_ext_image_copy_capture_manager_v1_create(this->display, 1);
  wlr_ext_output_image_capture_source_manager_v1_create(this->display, 1);
  wlr_ext_data_control_manager_v1_create(this->display, 1);
  wlr_presentation_create(this->display, this->backend, 2);
  wlr_alpha_modifier_v1_create(this->display);
}

Status UraServer::run() {
  RETURN_IF_ERROR(this->lua->load_runtime());
  this->lua->emit_hook("prepare", {});

  // create wayland socket
  auto socket = wl_display_add_socket_auto(this->display);
  if (!socket)
    return IoError("failed to create Wayland socket");

  // start backend
  if (!wlr_backend_start(this->backend))
    return DeviceError("failed to start wlroots backend");

  // set env
  setenv("WAYLAND_DISPLAY", socket, true);
  log::info("Running Wayland compositor on WAYLAND_DISPLAY={}", socket);

  auto event_loop = wl_display_get_event_loop(this->display);
  // wayland event_loop
  RETURN_IF_ERROR(
    this->dispatcher->add_task(wl_event_loop_get_fd(event_loop), [=, this]() {
      // All output frame callbacks handled by this dispatch share one
      // animation sample. This prevents a second output from moving
      // SceneNode bounds again and rebuilding FrameScene.
      this->view->advance_frame_epoch();
      if (wl_event_loop_dispatch(event_loop, 0) == -1)
        return false;
      wl_display_flush_clients(this->display);
      return true;
    })
  );
  this->lua->emit_hook("ready", {});

  while (!this->quit) RETURN_IF_ERROR(this->dispatcher->dispatch());

  return Ok();
}

void UraServer::destroy() {
  if (this->view && this->view->frame_scheduler)
    this->view->frame_scheduler->shutdown();
  wl_display_destroy_clients(this->display);
  this->seat->cursor->destroy();
  if (this->view)
    this->view->clear_render_targets();
  this->ext_workspace.reset();
  wlr_allocator_destroy(this->allocator);
  wlr_renderer_destroy(this->renderer);
  wlr_backend_destroy(this->backend);
  this->runtime->remove(nullptr);
  wl_display_destroy(this->display);
}

UraServer::~UraServer() {
  this->destroy();
}

void UraServer::setup_signal() {
  struct sigaction sa;
  sa.sa_handler = [](int signo) { while (waitpid(-1, NULL, WNOHANG) > 0); };
  sigemptyset(&sa.sa_mask);
  sa.sa_flags = SA_RESTART | SA_NOCLDSTOP;
  sigaction(SIGCHLD, &sa, nullptr);
}

Status UraServer::setup_ipc() {
  this->ipc = ura_ipc_create(this->display);
  if (!this->ipc)
    return ResourceExhausted("failed to create ura IPC global");

  this->runtime->register_callback(
    &this->ipc->events.request,
    on_ura_ipc_request,
    nullptr
  );
  return Ok();
}

} // namespace ura
