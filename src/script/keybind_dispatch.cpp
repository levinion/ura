#include "script/events.hpp"

#include <glaze/json/generic.hpp>
#include "script/plugin.hpp"

namespace ura {

bool dispatch_script_keybinding(
  hierro::World& world,
  uint64_t id,
  bool locked_only,
  bool release_only
) {
  auto* state = world.try_resource<ScriptState>();
  if (!state)
    return false;
  ScriptEngine* engine = state->engine_alias ? state->engine_alias
                                              : state->engine.get();
  if (!engine)
    return false;
  auto it = state->keybinds.find(id);
  if (it == state->keybinds.end())
    return false;
  const auto& binding = it->second;
  if (release_only != binding.release)
    return false;
  if (locked_only && !binding.locked)
    return false;
  if (state->snapshot_dirty && state->flush_snapshot)
    state->flush_snapshot(world);
  engine->run_command_async(binding.command, glz::generic {}, {});
  return true;
}

bool dispatch_script_keybinding(hierro::World& world, uint64_t id) {
  return dispatch_script_keybinding(world, id, false, false);
}

bool keybind_has_repeat(hierro::World& world, uint64_t id) {
  auto* state = world.try_resource<ScriptState>();
  if (!state)
    return false;
  auto it = state->keybinds.find(id);
  return it != state->keybinds.end() && it->second.repeat;
}

bool has_script_keybinding(hierro::World& world, uint64_t id) {
  auto* state = world.try_resource<ScriptState>();
  return state && state->keybinds.contains(id);
}

} // namespace ura
