#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include <glaze/json/generic.hpp>
#include <wayland-server-core.h>
#include "core/wlr.hpp"
#include <hierro/core/plugin.hpp>
#include <hierro/core/world.hpp>
#include "script/commands.hpp"
#include "script/engine.hpp"
#include "script/snapshot.hpp"

namespace ura {

struct ScriptState {
  // Non-owning alias used by tests; when set, dispatch goes here instead of
  // the owning engine.
  ScriptEngine* engine_alias = nullptr;
  std::unique_ptr<ScriptEngine> engine;
  hierro::World* world = nullptr;
  wl_listener display_destroy {};
  bool display_listener_installed = false;
  wlr::EventSource command_source;
  struct KeybindBinding {
    std::string command;
    bool repeat = false;
    bool locked = false;
    bool release = false;
  };
  std::unordered_map<uint64_t, KeybindBinding> keybinds;
  std::vector<WindowRuleSpec> rules;
  std::unordered_set<uint64_t> floating_windows;
  std::optional<glz::generic> pending_cursor_move;
  bool snapshot_dirty = true;
  // Rebuilds the JS snapshot when dirty. Set by ScriptPlugin in the
  // compositor; null in unit tests that link only the dispatch helpers.
  void (*flush_snapshot)(hierro::World& world) = nullptr;
  std::vector<std::string> default_output_tags { ":1" };
  bool focus_follow_mouse = true;
  bool unfocus_on_leave = false;
  int focus_delay = 5;
};

class ScriptPlugin final: public hierro::Plugin {
public:
  std::string_view name() const override;
  hierro::Status build(hierro::App& app) override;
  std::vector<hierro::PluginId> requires_plugins() const override;
};

} // namespace ura
