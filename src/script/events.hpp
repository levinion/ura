#pragma once

#include <cstdint>
#include <string_view>

#include <glaze/json/generic.hpp>

namespace hierro {
class World;
}

namespace ura {

void emit_compositor_event(
  hierro::World& world,
  std::string_view event_name,
  glz::generic data = nullptr
);

bool dispatch_script_keybinding(hierro::World& world, uint64_t id);
bool has_script_keybinding(hierro::World& world, uint64_t id);

} // namespace ura
