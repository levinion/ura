#include "ura/plugins/plugins.hpp"

#include "ura/core/log.hpp"
#include "ura/core/server.hpp"
#include "ura/render/backend.hpp"
#include "src/internal/wlr_headers.hpp"

namespace ura {

std::string_view HierroRenderPlugin::name() const {
  return "ura_hierro_render";
}

std::vector<hierro::PluginId> HierroRenderPlugin::requires_plugins() const {
  return { hierro::plugin_id<WaylandPlugin>() };
}

hierro::Status HierroRenderPlugin::build(hierro::App& app) {
  (void)app;
  auto* server = UraServer::get_instance();
  if (!server->display || !server->backend)
    return hierro::FailedPrecondition("Wayland plugin must be built first");

  server->renderer = ura_renderer_create(server->backend);
  if (!server->renderer)
    return hierro::DeviceError("failed to create hierro Vulkan renderer");

  server->allocator =
    wlr_allocator_autocreate(server->backend, server->renderer);
  if (!server->allocator)
    return hierro::ResourceExhausted("failed to create wlroots allocator");

  wlr_compositor_create(server->display, 5, server->renderer);
  wlr_subcompositor_create(server->display);
  wlr_drm_lease_v1_manager_create(server->display, server->backend);

  auto drm_fd = wlr_renderer_get_drm_fd(server->renderer);
  if (drm_fd > 0)
    wlr_linux_drm_syncobj_manager_v1_create(server->display, 1, drm_fd);
  wlr_linux_dmabuf_v1_create_with_renderer(
    server->display,
    4,
    server->renderer
  );
  wlr_shm_create_with_renderer(server->display, 2, server->renderer);
  wlr_presentation_create(server->display, server->backend, 2);

  log::info("Using hierro/Vulkan renderer backend");
  return hierro::Ok();
}

} // namespace ura
