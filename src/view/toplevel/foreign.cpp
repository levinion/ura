#include "view/toplevel.hpp"
#include "view/output.hpp"
#include "core/entity.hpp"
#include "core/world_context.hpp"
#include "core/lua_state.hpp"
#include "internal/wlr_headers.hpp"
#include "core/wl_callbacks.hpp"
#include "core/lua.hpp"

namespace ura {
// toplevel/foreign.cpp
void on_foreign_toplevel_handle_request_activate(
  wl_listener* listener,
  void* data
) {
  auto event =
    static_cast<wlr_foreign_toplevel_handle_v1_activated_event*>(data);
  auto entity = entity_from_userdata(event->toplevel->data);
  auto* toplevel = world().registry().try_get<Toplevel>(entity);
  if (toplevel)
    toplevel->activate();
}

void on_foreign_toplevel_handle_request_fullscreen(
  wl_listener* listener,
  void* data
) {
  auto event =
    static_cast<wlr_foreign_toplevel_handle_v1_fullscreen_event*>(data);
  auto entity = entity_from_userdata(event->toplevel->data);
  auto* toplevel = world().registry().try_get<Toplevel>(entity);
  if (!toplevel)
    return;

  auto args = flexible::create_table();
  args.set("id", toplevel->id());
  args.set("fullscreen", event->fullscreen);
  auto output = output::find_by_wlr(world(), event->output);
  if (output != entt::null) {
    args.set("output_id", output::id(world(), output));
    if (event->fullscreen)
      toplevel->set_fullscreen_output(output);
  }
  lua_state().lua->emit_hook("window-request-fullscreen", args);
}
} // namespace ura
