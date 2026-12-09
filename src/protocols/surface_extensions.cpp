#include "protocols/surface_extensions.hpp"

#include <cmath>

#include "frame/planner.hpp"
#include "internal/wlr_headers.hpp"
#include "protocols/protocols.hpp"
#include "scene/events.hpp"
#include "scene/scene.hpp"
#include "core/wayland_state.hpp"
#include "plugins/plugins.hpp"
#include "protocols/callbacks.hpp"

namespace ura {

struct SurfaceExtensionsState::SurfaceListener {
  SurfaceExtensionsState* tracker;
  wlr_surface* surface;
  wl_listener commit;
  wl_listener destroy;
};

SurfaceExtensionsState::SurfaceExtensionsState(hierro::World& world) :
  world(&world) {}

SurfaceExtensionsState::~SurfaceExtensionsState() {
  this->clear();
}

void SurfaceExtensionsState::handle_surface_commit(
  wl_listener* listener,
  void* data
) {
  (void)data;
  SurfaceListener* surface_listener = nullptr;
  surface_listener = wl_container_of(listener, surface_listener, commit);
  surface_listener->tracker->world->send_event(
    SurfaceCommittedEvent { .surface = surface_listener->surface }
  );
}

void SurfaceExtensionsState::handle_surface_destroy(
  wl_listener* listener,
  void* data
) {
  (void)data;
  SurfaceListener* surface_listener = nullptr;
  surface_listener = wl_container_of(listener, surface_listener, destroy);
  auto* tracker = surface_listener->tracker;
  auto* surface = surface_listener->surface;
  forget_surface(*tracker->world, surface);
  tracker->world->trigger(SceneDirtyEvent {});
  wl_list_remove(&surface_listener->commit.link);
  wl_list_remove(&surface_listener->destroy.link);
  tracker->surface_listeners.erase(surface);
}

void SurfaceExtensionsState::track_surface(wlr_surface* surface) {
  if (!surface || this->surface_listeners.contains(surface))
    return;

  auto listener = std::make_unique<SurfaceListener>();
  listener->tracker = this;
  listener->surface = surface;
  listener->commit.notify = handle_surface_commit;
  listener->destroy.notify = handle_surface_destroy;
  wl_signal_add(&surface->events.commit, &listener->commit);
  wl_signal_add(&surface->events.destroy, &listener->destroy);
  this->surface_listeners[surface] = std::move(listener);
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
  for (auto& [surface, listener] : this->surface_listeners) {
    (void)surface;
    wl_list_remove(&listener->commit.link);
    wl_list_remove(&listener->destroy.link);
  }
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

hierro::Status SurfaceExtensionsPlugin::build(hierro::App& app) {
  auto* wayland = app.world().try_resource<WaylandState>();
  if (!wayland || !wayland->display)
    return hierro::FailedPrecondition("Wayland plugin must be built first");

  app.world().ensure_resource<SurfaceExtensionsState>(app.world());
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

  wayland->ext_workspace = ExtWorkspace::create(display);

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
    .named("surface_extensions_shutdown");
  return hierro::Ok();
}

} // namespace ura
