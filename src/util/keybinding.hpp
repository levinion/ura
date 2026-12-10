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

inline std::optional<uint64_t> get_keybinding_id(std::string_view pattern) {
  // modifiers str to modifiers bit
  auto keys = split(pattern, '+');
  if (keys.empty())
    return {};
  for (auto& key : keys) {
    key = ascii_lower(strip_ascii_whitespace(key));
  }
  uint8_t mod = 0;
  if (keys.size() > 1) {
    for (std::size_t i = 0; i < keys.size() - 1; i++) {
      auto m = keys[i];
      if (m == "super") {
        mod |= ModifierLogo;
      } else if (m == "alt") {
        mod |= ModifierAlt;
      } else if (m == "ctrl") {
        mod |= ModifierCtrl;
      } else if (m == "shift") {
        mod |= ModifierShift;
      } else if (m == "caps") {
        mod |= ModifierCaps;
      } else if (m == "mod2") {
        mod |= ModifierMod2;
      } else if (m == "mod3") {
        mod |= ModifierMod3;
      } else if (m == "mod5") {
        mod |= ModifierMod5;
      } else {
        return {};
      }
    }
  }
  xkb_keysym_t sym = xkb_keysym_from_name(
    std::string(keys.back()).c_str(),
    XKB_KEYSYM_CASE_INSENSITIVE
  );

  // if shift is pressed, then upper sym should be binded
  if (mod & ModifierShift && sym >= XKB_KEY_a && sym <= XKB_KEY_z) {
    sym -= (XKB_KEY_a - XKB_KEY_A);
  }

  if (sym == XKB_KEY_NoSymbol) {
    auto key = keys.back();
    // TODO: add more key event
    if (key == "mouseleft")
      sym = KeybindingDeviceType::Mouse | BTN_LEFT;
    else if (key == "mouseright")
      sym = KeybindingDeviceType::Mouse | BTN_RIGHT;
    else if (key == "mousemiddle")
      sym = KeybindingDeviceType::Mouse | BTN_MIDDLE;
    else if (key == "mouseside")
      sym = KeybindingDeviceType::Mouse | BTN_SIDE;
    else if (key == "mouseextra")
      sym = KeybindingDeviceType::Mouse | BTN_EXTRA;
    else if (key == "wheelup")
      sym = KeybindingDeviceType::Mouse | (uint32_t)KeyCodeExtra::WheelUp;
    else if (key == "wheeldown")
      sym = KeybindingDeviceType::Mouse | (uint32_t)KeyCodeExtra::WheelDown;
    else if (key == "wheelleft")
      sym = KeybindingDeviceType::Mouse | (uint32_t)KeyCodeExtra::WheelLeft;
    else if (key == "wheelright")
      sym = KeybindingDeviceType::Mouse | (uint32_t)KeyCodeExtra::WheelRight;
    else
      return {};
  }

  return construct_keybinding_id(mod, sym);
}

} // namespace ura::util
