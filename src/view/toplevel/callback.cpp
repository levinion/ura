#include "core/wl_callbacks.hpp"
#include "core/entity.hpp"
#include "core/lua.hpp"
#include "core/lua_state.hpp"
#include "core/wl_listeners.hpp"
#include "core/runtime_state.hpp"
#include "internal/wlr_headers.hpp"
#include "util/flexible.hpp"
#include "view/output.hpp"
#include "view/toplevel.hpp"

namespace ura {
namespace {

  Toplevel* toplevel_from_listener(wl_listener* listener) {
    auto entity =
      entity_from_userdata(wl_listeners().fetch<void*>(listener));
    return world().registry().try_get<Toplevel>(entity);
  }

} // namespace

void on_new_toplevel(wl_listener* listener, void* data) {
  (void)listener;
  toplevel::spawn(world(), static_cast<wlr_xdg_toplevel*>(data));
}

void on_toplevel_map(wl_listener* listener, void* data) {
  (void)data;
  if (auto* toplevel = toplevel_from_listener(listener))
    toplevel->map();
}

void on_toplevel_unmap(wl_listener* listener, void* data) {
  (void)data;
  if (auto* toplevel = toplevel_from_listener(listener))
    toplevel->unmap();
}

void on_toplevel_commit(wl_listener* listener, void* data) {
  (void)data;
  if (auto* toplevel = toplevel_from_listener(listener))
    toplevel->commit();
}

void on_toplevel_destroy(wl_listener* listener, void* data) {
  (void)data;
  if (auto* toplevel = toplevel_from_listener(listener))
    toplevel->destroy();
}

void on_toplevel_request_maximize(wl_listener* listener, void* data) {
  (void)data;
  auto* toplevel = toplevel_from_listener(listener);
  if (!toplevel)
    return;
  auto args = flexible::create_table();
  args.set("id", toplevel->id());
  lua_state().lua->emit_hook("window-request-maximize", args);
}

void on_toplevel_request_fullscreen(wl_listener* listener, void* data) {
  (void)data;
  auto* toplevel = toplevel_from_listener(listener);
  if (!toplevel)
    return;
  auto args = flexible::create_table();
  args.set("id", toplevel->id());
  args.set("requested_fullscreen", toplevel->handle->requested.fullscreen);
  auto output =
    output::find_by_wlr(world(), toplevel->handle->requested.fullscreen_output);
  if (output != entt::null)
    args.set("output_id", output::id(world(), output));
  if (toplevel->handle->requested.fullscreen)
    toplevel->set_fullscreen_output(output);
  lua_state().lua->emit_hook("window-request-fullscreen", args);
}

void on_toplevel_set_app_id(wl_listener* listener, void* data) {
  (void)data;
  auto* toplevel = toplevel_from_listener(listener);
  if (toplevel)
    toplevel->set_app_id(
      toplevel->handle->app_id ? toplevel->handle->app_id : ""
    );
}

void on_toplevel_set_icon(wl_listener* listener, void* data) {
  (void)listener;
  auto* event =
    static_cast<wlr_xdg_toplevel_icon_manager_v1_set_icon_event*>(data);
  if (!event || !event->toplevel)
    return;
  auto* toplevel = Toplevel::from(event->toplevel->base->surface);
  if (toplevel)
    toplevel->set_icon(event->icon);
}

void on_toplevel_set_title(wl_listener* listener, void* data) {
  (void)data;
  auto* toplevel = toplevel_from_listener(listener);
  if (toplevel)
    toplevel->set_title(toplevel->handle->title ? toplevel->handle->title : "");
}

} // namespace ura
#include "core/wl_callbacks.hpp"
#include "view/client.hpp"
#include "view/toplevel.hpp"
#include "internal/wlr_headers.hpp"

namespace ura {
void on_activation_request_activate(wl_listener* listener, void* data) {
  auto event = static_cast<wlr_xdg_activation_v1_request_activate_event*>(data);
  auto surface = event->surface;
  auto client = Client::from(surface);
  if (client.type == UraSurfaceType::Toplevel) {
    auto toplevel = client.toplevel();
    toplevel->activate();
  }
}
} // namespace ura
