#include "core/wlr.hpp"
#include "view/surface_extensions.hpp"
#include <cmath>
#include "core/log.hpp"
#include "render/plan.hpp"
#include "render/planner.hpp"
#include "render/plugin.hpp"
#include "core/wlr_headers.hpp"
#include "view/protocols.hpp"
#include "scene/components.hpp"
#include "scene/scene.hpp"
#include "core/app.hpp"

namespace ura {

SurfaceExtensionsState::SurfaceExtensionsState(hierro::World& world) :
  world(&world) {}

SurfaceExtensionsState::~SurfaceExtensionsState() {
  this->clear();
}

void SurfaceExtensionsState::track_surface(wlr_surface* surface) {
  if (!surface || this->surface_listeners.contains(surface))
    return;

  auto group = std::make_unique<wlr::SignalGroup>();
  group->connect(&surface->events.commit, [this, surface] {
    // Bind wp_linux_drm_syncobj_v1 release once per buffer commit on the
    // underlying client buffer (`source`, which Texture and KMS actually lock),
    // never per-frame in output::commit() (which leaked listeners every frame
    // and fired prematurely on wlr_client_buffer->base).
    if (
      (surface->current.committed & WLR_SURFACE_STATE_BUFFER)
      && surface->buffer
    ) {
      if (auto* sync = wlr_linux_drm_syncobj_v1_get_surface_state(surface)) {
        wlr_buffer* release_buf =
          (surface->buffer->source && surface->buffer->source->n_locks > 0)
          ? surface->buffer->source
          : (surface->buffer->base.n_locks > 0 ? &surface->buffer->base
                                               : nullptr);
        if (
          release_buf
          && !wlr_linux_drm_syncobj_v1_state_signal_release_with_buffer(
            sync,
            release_buf
          )
        ) {
          log::error("Failed to signal surface release timeline");
        }
      }
    }

    // Accumulate surface-local effective damage across all commits between two
    // output frames: wlroots overwrites surface->buffer_damage on each commit,
    // so rapid multi-commit bursts (e.g. streaming terminals) would otherwise
    // drop earlier commits' damage before FrameExtract runs.
    pixman_region32_t effective;
    pixman_region32_init(&effective);
    wlr_surface_get_effective_damage(surface, &effective);
    if (pixman_region32_not_empty(&effective)) {
      for (auto [entity, state] :
           this->world->view<OutputCompositorState>().each()) {
        (void)entity;
        if (!state.initialized || !state.entered_surfaces.contains(surface))
          continue;
        auto& pending = state.pending_surface_damage[surface];
        pixman_region32_union(&pending.region, &pending.region, &effective);
      }
    }
    pixman_region32_fini(&effective);

    this->world->send_event(SurfaceCommittedEvent { .surface = surface });
  });
  group->connect(&surface->events.destroy, [this, surface] {
    forget_surface(*this->world, surface);
    this->world->trigger(SceneDirtyEvent {});
    this->surface_listeners.erase(surface);
  });
  this->surface_listeners[surface] = std::move(group);
}

void SurfaceExtensionsState::notify_scale(wlr_surface* surface, double scale) {
  if (!surface)
    return;
  wlr_fractional_scale_v1_notify_scale(surface, scale);
  wlr_surface_set_preferred_buffer_scale(
    surface,
    static_cast<int>(ceil(scale))
  );
}

void SurfaceExtensionsState::clear() {
  this->signals.clear();
  this->surface_listeners.clear();
}

std::string_view SurfaceExtensionsPlugin::name() const {
  return "ura_protocol_surface_extensions";
}

std::vector<hierro::PluginId>
SurfaceExtensionsPlugin::requires_plugins() const {
  return {
    hierro::plugin_id<WaylandPlugin>(),
    hierro::plugin_id<ScenePlugin>(),
  };
}

std::vector<hierro::PluginId>
SurfaceExtensionsPlugin::after_plugins() const {
  return { hierro::plugin_id<HierroRenderPlugin>() };
}

hierro::Status SurfaceExtensionsPlugin::build(hierro::App& app) {
  auto& world = app.world();
  auto* wayland = world.try_resource<WaylandState>();
  if (!wayland || !wayland->display)
    return hierro::FailedPrecondition("Wayland plugin must be built first");

  auto& state = world.ensure_resource<SurfaceExtensionsState>(world);
  if (wayland->compositor) {
    // Track every wl_surface at creation so popups, subsurfaces, layer shells,
    // and unrendered surfaces schedule frames and wire explicit-sync releases
    // from their very first commit instead of waiting until after first render.
    state.signals.connect<wlr_surface>(
      &wayland->compositor->events.new_surface,
      [&state](wlr_surface* surface) { state.track_surface(surface); }
    );
  }
  auto* display = wayland->display;
  wlr_data_device_manager_create(display);
  wlr_primary_selection_v1_device_manager_create(display);
  wlr_ext_data_control_manager_v1_create(display, 1);
  wlr_fractional_scale_manager_v1_create(display, 1);
  wlr_viewporter_create(display);
  wlr_single_pixel_buffer_manager_v1_create(display);
  wlr_alpha_modifier_v1_create(display);
  wlr_export_dmabuf_manager_v1_create(display);
  wlr_screencopy_manager_v1_create(display);
  wlr_ext_image_copy_capture_manager_v1_create(display, 1);
  wlr_ext_output_image_capture_source_manager_v1_create(display, 1);

  wayland->ext_workspace = ExtWorkspace::create(world, display);

  app
    .add_system(
      hierro::Stage::Shutdown,
      [](hierro::World& world) -> hierro::Status {
        if (auto* state = world.try_resource<SurfaceExtensionsState>())
          state->clear();
        if (auto* wayland = world.try_resource<WaylandState>())
          wayland->ext_workspace.reset();
        return hierro::Ok();
      }
    )
    .named("surface_extensions_shutdown")
    .before_system("wayland_destroy_backend");
  return hierro::Ok();
}

} // namespace ura
