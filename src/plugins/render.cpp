#include "plugins/plugins.hpp"

#include "core/log.hpp"
#include "internal/wlr_headers.hpp"
#include "render/renderer.hpp"
#include "core/wayland_state.hpp"

namespace ura {

std::string_view HierroRenderPlugin::name() const {
  return "ura_hierro_render";
}

std::vector<hierro::PluginId> HierroRenderPlugin::requires_plugins() const {
  return { hierro::plugin_id<WaylandPlugin>() };
}

hierro::Status HierroRenderPlugin::build(hierro::App& app) {
  auto* wayland = app.world().try_resource<WaylandState>();
  if (!wayland || !wayland->display || !wayland->backend)
    return hierro::FailedPrecondition("Wayland plugin must be built first");

  auto& state = app.world().ensure_resource<RenderState>();
  state.renderer = ura_renderer_create(wayland->backend);
  if (!state.renderer)
    return hierro::DeviceError("failed to create hierro Vulkan renderer");

  state.allocator = wlr_allocator_autocreate(wayland->backend, state.renderer);
  if (!state.allocator)
    return hierro::ResourceExhausted("failed to create wlroots allocator");

  wlr_compositor_create(wayland->display, 5, state.renderer);
  wlr_subcompositor_create(wayland->display);
  wlr_drm_lease_v1_manager_create(wayland->display, wayland->backend);

  auto drm_fd = wlr_renderer_get_drm_fd(state.renderer);
  if (drm_fd > 0)
    wlr_linux_drm_syncobj_manager_v1_create(wayland->display, 1, drm_fd);
  wlr_linux_dmabuf_v1_create_with_renderer(wayland->display, 4, state.renderer);
  wlr_shm_create_with_renderer(wayland->display, 2, state.renderer);
  wlr_presentation_create(wayland->display, wayland->backend, 2);

  app
    .add_system(
      hierro::Stage::Shutdown,
      [](hierro::World& world) -> hierro::Status {
        auto* state = world.try_resource<RenderState>();
        if (!state)
          return hierro::Ok();
        if (state->allocator) {
          wlr_allocator_destroy(state->allocator);
          state->allocator = nullptr;
        }
        if (state->renderer) {
          wlr_renderer_destroy(state->renderer);
          state->renderer = nullptr;
        }
        return hierro::Ok();
      }
    )
    .named("render_destroy_resources")
    .after_system("core_clear_state");

  log::info("Using hierro/Vulkan renderer backend");
  return hierro::Ok();
}

} // namespace ura
