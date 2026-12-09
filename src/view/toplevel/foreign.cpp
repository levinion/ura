#include "view/toplevel.hpp"
#include "view/output.hpp"
#include "core/lua_state.hpp"
#include "internal/wlr_headers.hpp"
#include "core/callback.hpp"
#include "core/lua.hpp"

namespace ura {
// toplevel/foreign.cpp
void on_foreign_toplevel_handle_request_activate(
  wl_listener* listener,
  void* data
) {
  auto event =
    static_cast<wlr_foreign_toplevel_handle_v1_activated_event*>(data);
  auto toplevel = static_cast<UraToplevel*>(event->toplevel->data);
  toplevel->activate();
}

void on_foreign_toplevel_handle_request_fullscreen(
  wl_listener* listener,
  void* data
) {
  auto event =
    static_cast<wlr_foreign_toplevel_handle_v1_fullscreen_event*>(data);
  auto toplevel = static_cast<UraToplevel*>(event->toplevel->data);

  auto args = flexible::create_table();
  args.set("id", toplevel->id());
  args.set("fullscreen", event->fullscreen);
  if (auto output = UraOutput::from(event->output)) {
    args.set("output_id", output->id());
    if (event->fullscreen)
      toplevel->set_fullscreen_output(output);
  }
  lua_state().lua->emit_hook("window-request-fullscreen", args);
}
} // namespace ura
