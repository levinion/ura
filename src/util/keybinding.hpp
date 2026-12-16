#pragma once

#include <wayland-server-protocol.h>
#include <xkbcommon/xkbcommon.h>
#include <xkbcommon/xkbcommon-keysyms.h>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>
#include "util/string.hpp"
#include <linux/input-event-codes.h>

namespace ura::util {

// Stable modifier bits used by the keybinding parser. The numeric values match
// enum wlr_keyboard_modifier; keeping them here avoids exposing
// <wlr/types/wlr_keyboard.h> through a public header.
enum Modifier : uint32_t {
  ModifierShift = 1u << 0,
  ModifierCaps = 1u << 1,
  ModifierCtrl = 1u << 2,
  ModifierAlt = 1u << 3,
  ModifierMod2 = 1u << 4,
  ModifierMod3 = 1u << 5,
  ModifierLogo = 1u << 6,
  ModifierMod5 = 1u << 7,
};

enum KeybindingDeviceType : uint32_t {
  Keyboard = 0u,
  Mouse = 1u << 31,
};

enum KeyCodeExtra : uint32_t {
  WheelUp = 0x1001u,
  WheelDown = 0x1002u,
  WheelLeft = 0x1003u,
  WheelRight = 0x1004u,
};

// mod: 8bit | sym: 32bit (3+29)
inline uint64_t construct_keybinding_id(uint8_t mod, uint32_t sym) {
  return (static_cast<uint64_t>(mod) << 32) | sym;
}

// Lock modifiers (Caps Lock / Num Lock) are ignored while matching bindings
// so an active lock key does not break unrelated chords.
inline constexpr uint32_t kLockModifierMask =
  static_cast<uint32_t>(ModifierCaps | ModifierMod2);

inline uint8_t keybinding_lookup_modifiers(uint32_t modifiers) {
  return static_cast<uint8_t>(modifiers & ~kLockModifierMask);
}

// Canonical modifier and key aliases. Names are compared case-insensitively
// and tokens are trimmed, so "Super + Enter" works.
inline std::optional<std::string> canonical_modifier(std::string_view name) {
  if (name == "super" || name == "mod4" || name == "logo")
    return std::string("super");
  if (name == "alt" || name == "mod1")
    return std::string("alt");
  if (name == "ctrl" || name == "control")
    return std::string("ctrl");
  if (name == "shift")
    return std::string("shift");
  if (name == "caps")
    return std::string("caps");
  if (name == "mod2")
    return std::string("mod2");
  if (name == "mod3")
    return std::string("mod3");
  if (name == "mod5")
    return std::string("mod5");
  return {};
}

inline std::optional<std::string> canonical_key(std::string_view name) {
  if (name == "enter")
    return std::string("Return");
  if (name == "esc")
    return std::string("Escape");
  if (name == "bs" || name == "backspace")
    return std::string("BackSpace");
  if (name == "del")
    return std::string("Delete");
  if (name == "pgup" || name == "pageup")
    return std::string("Page_Up");
  if (name == "pgdn" || name == "pagedown")
    return std::string("Page_Down");
  return {};
}

inline std::optional<uint64_t> get_keybinding_id(std::string_view pattern) {
  // modifiers str to modifiers bit
  auto keys = split(pattern, '+');
  if (keys.empty())
    return {};
  for (auto& key : keys) {
    key = ascii_lower(strip_ascii_whitespace(key));
    if (key.empty())
      return {};
  }
  uint8_t mod = 0;
  if (keys.size() > 1) {
    for (std::size_t i = 0; i < keys.size() - 1; i++) {
      auto m = canonical_modifier(keys[i]);
      if (!m)
        return {};
      if (*m == "super") {
        mod |= ModifierLogo;
      } else if (*m == "alt") {
        mod |= ModifierAlt;
      } else if (*m == "ctrl") {
        mod |= ModifierCtrl;
      } else if (*m == "shift") {
        mod |= ModifierShift;
      } else if (*m == "caps") {
        mod |= ModifierCaps;
      } else if (*m == "mod2") {
        mod |= ModifierMod2;
      } else if (*m == "mod3") {
        mod |= ModifierMod3;
      } else if (*m == "mod5") {
        mod |= ModifierMod5;
      }
    }
  }

  auto key_name = keys.back();
  if (auto alias = canonical_key(key_name))
    key_name = ascii_lower(*alias);

  xkb_keysym_t sym = xkb_keysym_from_name(
    std::string(key_name).c_str(),
    XKB_KEYSYM_CASE_INSENSITIVE
  );

  // if shift is pressed, then upper sym should be binded
  if (mod & ModifierShift && sym >= XKB_KEY_a && sym <= XKB_KEY_z) {
    sym -= (XKB_KEY_a - XKB_KEY_A);
  }


  if (sym == XKB_KEY_NoSymbol) {
    auto key = keys.back();
    if (key == "mouse_left")
      sym = KeybindingDeviceType::Mouse | BTN_LEFT;
    else if (key == "mouse_right")
      sym = KeybindingDeviceType::Mouse | BTN_RIGHT;
    else if (key == "mouse_middle")
      sym = KeybindingDeviceType::Mouse | BTN_MIDDLE;
    else if (key == "mouse_side")
      sym = KeybindingDeviceType::Mouse | BTN_SIDE;
    else if (key == "mouse_extra")
      sym = KeybindingDeviceType::Mouse | BTN_EXTRA;
    else if (key == "wheel_up")
      sym = KeybindingDeviceType::Mouse | (uint32_t)KeyCodeExtra::WheelUp;
    else if (key == "wheel_down")
      sym = KeybindingDeviceType::Mouse | (uint32_t)KeyCodeExtra::WheelDown;
    else if (key == "wheel_left")
      sym = KeybindingDeviceType::Mouse | (uint32_t)KeyCodeExtra::WheelLeft;
    else if (key == "wheel_right")
      sym = KeybindingDeviceType::Mouse | (uint32_t)KeyCodeExtra::WheelRight;
    else
      return {};
  }

  return construct_keybinding_id(mod, sym);
}

} // namespace ura::util
