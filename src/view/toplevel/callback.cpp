#include "ura/util/flexible.hpp"
#include "ura/view/toplevel.hpp"
#include "ura/view/output.hpp"
#include "ura/core/runtime.hpp"
#include "ura/core/server.hpp"
#include "ura/core/callback.hpp"
#include "ura/core/lua.hpp"
#include "src/internal/wlr_headers.hpp"

namespace ura {
// create a new toplevel
void on_new_toplevel(wl_listener* listener, void* data) {
  auto xdg_toplevel = static_cast<wlr_xdg_toplevel*>(data);
  auto toplevel = new UraToplevel {};
  toplevel->init(xdg_toplevel);
}

void on_toplevel_map(wl_listener* listener, void* data) {
  auto server = UraServer::get_instance();
  auto toplevel = server->runtime->fetch<UraToplevel*>(listener);
  toplevel->map();
}

void on_toplevel_unmap(wl_listener* listener, void* data) {
  auto server = UraServer::get_instance();
  auto toplevel = server->runtime->fetch<UraToplevel*>(listener);
  toplevel->unmap();
}

void on_toplevel_commit(wl_listener* listener, void* data) {
  auto server = UraServer::get_instance();
  auto toplevel = server->runtime->fetch<UraToplevel*>(listener);
  toplevel->commit();
}

void on_toplevel_destroy(wl_listener* listener, void* data) {
  auto server = UraServer::get_instance();
  auto toplevel = server->runtime->fetch<UraToplevel*>(listener);
  toplevel->destroy();
  delete toplevel;
}

// void on_toplevel_request_move(wl_listener* listener, void* data) {
//   auto server = UraServer::get_instance();
//   auto toplevel = server->runtime->fetch<UraToplevel*>(listener);
//   toplevel->move();
// }
//
// void on_toplevel_request_resize(wl_listener* listener, void* data) {
//   auto server = UraServer::get_instance();
//   auto toplevel = server->runtime->fetch<UraToplevel*>(listener);
//   auto event = static_cast<wlr_xdg_toplevel_resize_event*>(data);
//   toplevel->resize(event->edges);
// }

void on_toplevel_request_maximize(wl_listener* listener, void* data) {
  auto server = UraServer::get_instance();
  auto toplevel = server->runtime->fetch<UraToplevel*>(listener);
  auto args = flexible::create_table();
  args.set("id", toplevel->id());
  server->lua->emit_hook("window-request-maximize", args);
}

void on_toplevel_request_fullscreen(wl_listener* listener, void* data) {
  auto server = UraServer::get_instance();
  auto toplevel = server->runtime->fetch<UraToplevel*>(listener);
  auto args = flexible::create_table();
  args.set("id", toplevel->id());
  args.set(
    "requested_fullscreen",
    toplevel->xdg_toplevel->requested.fullscreen
  );
  auto output =
    UraOutput::from(toplevel->xdg_toplevel->requested.fullscreen_output);
  if (output)
    args.set("output_id", output->id());
  if (toplevel->xdg_toplevel->requested.fullscreen)
    toplevel->set_fullscreen_output(output);
  server->lua->emit_hook("window-request-fullscreen", args);
}

void on_toplevel_set_app_id(wl_listener* listener, void* data) {
  auto server = UraServer::get_instance();
  auto toplevel = server->runtime->fetch<UraToplevel*>(listener);
  toplevel->set_app_id(
    toplevel->xdg_toplevel->app_id ? toplevel->xdg_toplevel->app_id : ""
  );
}

void on_toplevel_set_icon(wl_listener* listener, void* data) {
  auto* event =
    static_cast<wlr_xdg_toplevel_icon_manager_v1_set_icon_event*>(data);
  if (!event || !event->toplevel)
    return;
  auto* toplevel = UraToplevel::from(event->toplevel->base->surface);
  if (!toplevel)
    return;
  toplevel->set_icon(event->icon);
}

void on_toplevel_set_title(wl_listener* listener, void* data) {
  auto server = UraServer::get_instance();
  auto toplevel = server->runtime->fetch<UraToplevel*>(listener);
  toplevel->set_title(
    toplevel->xdg_toplevel->title ? toplevel->xdg_toplevel->title : ""
  );
}
} // namespace ura
