#pragma once

#include <cstdint>

namespace ura::util {

// Stable modifier bits used by the keybinding parser. The numeric values match
// enum wlr_keyboard_modifier; keeping them here avoids exposing
// <wlr/types/wlr_keyboard.h> through a public header.
enum UraModifier : uint32_t {
  ModifierShift = 1u << 0,
  ModifierCaps = 1u << 1,
  ModifierCtrl = 1u << 2,
  ModifierAlt = 1u << 3,
  ModifierMod2 = 1u << 4,
  ModifierMod3 = 1u << 5,
  ModifierLogo = 1u << 6,
  ModifierMod5 = 1u << 7,
};

} // namespace ura::util
