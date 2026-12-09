#include "plugins/plugins.hpp"

#include "core/entity.hpp"
#include "protocols/callbacks.hpp"
#include "core/runtime_state.hpp"
#include "internal/wlr_headers.hpp"
#include "seat/cursor.hpp"
#include "seat/seat.hpp"
#include "seat/text_input.hpp"
#include "seat/keyboard.hpp"
#include "seat/pointer.hpp"
#include "seat/tablet.hpp"
#include "seat/seat.hpp"
#include "core/wayland_state.hpp"

namespace ura {

std::string_view SeatPlugin::name() const {
  return "ura_seat";
}

std::vector<hierro::PluginId> SeatPlugin::requires_plugins() const {
  return {
    hierro::plugin_id<WaylandPlugin>(),
    hierro::plugin_id<ScenePlugin>(),
  };
}

hierro::Status SeatPlugin::build(hierro::App& app) {
  auto* wayland = app.world().try_resource<WaylandState>();
  auto* runtime = app.world().try_resource<RuntimeState>();
  if (!wayland || !wayland->display || !wayland->backend || !runtime)
    return hierro::FailedPrecondition("Wayland plugin must be built first");

  auto& state = app.world().ensure_resource<SeatState>();
  app.world().ensure_resource<InputProtocolsState>();
  app.world().ensure_resource<CursorState>();
  app.world().ensure_resource<TextInputState>();
  state.init();
  return hierro::Ok();
}

} // namespace ura
