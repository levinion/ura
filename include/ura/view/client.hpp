#pragma once

#include <utility>
#include "ura/view/layer_shell.hpp"
#include "ura/view/popup.hpp"
#include "ura/view/toplevel.hpp"
#include "ura/view/session_lock.hpp"

namespace ura {
enum class UraSurfaceType {
  Toplevel,
  LayerShell,
  Popup,
  SessionLock,
  Unknown,
  Null
};

UraSurfaceType get_surface_type(wlr_surface* surface);

class UraClient {
public:
  UraSurfaceType type;
  wlr_surface* surface;
  std::optional<double> sx; // offset from cursor to left-up corner
  std::optional<double> sy;

  template<typename T>
  T* transform() {
    if constexpr (std::is_same_v<T, UraToplevel>) {
      return UraToplevel::from(this->surface);
    } else if constexpr (std::is_same_v<T, UraLayerShell>) {
      return UraLayerShell::from(this->surface);
    } else if constexpr (std::is_same_v<T, UraPopup>) {
      return UraPopup::from(this->surface);
    } else if constexpr (std::is_same_v<T, UraSessionLockSurface>) {
      return UraSessionLockSurface::from(this->surface);
    }
    std::unreachable();
  }

  static UraClient from(wlr_surface* surface);
  static UraClient from(UraToplevel* toplevel);
  static UraClient from(UraLayerShell* layer_shell);
  static UraClient from(UraPopup* popup);
  static UraClient from(UraSessionLockSurface* session_lock);

  static UraClient null() {
    auto client = UraClient();
    client.type = UraSurfaceType::Null;
    client.surface = nullptr;
    return client;
  }

  inline bool operator==(const UraClient& rhs) const {
    return this->surface == rhs.surface;
  }

  void focus();
};
} // namespace ura
