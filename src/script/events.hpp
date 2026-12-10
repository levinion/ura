#pragma once

#include <concepts>
#include <cstdint>
#include <functional>
#include <string_view>
#include <utility>
#include <glaze/json/generic.hpp>
#include <hierro/core/world.hpp>
#include "core/ipc.hpp"
#include "script/plugin.hpp"

namespace ura {

bool has_event_interest(
  const hierro::World& world,
  std::string_view event_name
);

void emit_compositor_event(
  hierro::World& world,
  std::string_view event_name,
  glz::generic data = nullptr
);

template<typename Fn>
  requires std::invocable<Fn>
void emit_compositor_event(
  hierro::World& world,
  std::string_view event_name,
  Fn&& make_data
) {
  if (!has_event_interest(world, event_name))
    return;
  emit_compositor_event(
    world,
    event_name,
    std::invoke(std::forward<Fn>(make_data))
  );
}

// Flag the JS snapshot as stale so the next publish (or keybind dispatch)
// rebuilds it from current world state.
void mark_script_snapshot_dirty(hierro::World& world);

bool dispatch_script_keybinding(hierro::World& world, uint64_t id);
bool dispatch_script_keybinding(
  hierro::World& world,
  uint64_t id,
  bool locked_only,
  bool release_only
);
bool keybind_has_repeat(hierro::World& world, uint64_t id);
bool has_script_keybinding(hierro::World& world, uint64_t id);

} // namespace ura
