#pragma once

#include <cstdint>

namespace ura {

// Public mirror of enum zwlr_layer_shell_v1_layer. Keeping the enum local
// avoids including the generated protocol header from a public header.
enum class LayerShellLayer : uint32_t {
  Background = 0,
  Bottom = 1,
  Top = 2,
  Overlay = 3,
};

using UraLayerShellLayer = LayerShellLayer;

enum UraSceneLayer {
  Clear = -50,
  Background = 0,
  Bottom = 50,
  Normal = 100,
  Top = 150,
  Floating = 200,
  Fullscreen = 250,
  PopupLayer = 300,
  Overlay = 350,
  LockScreen = 400
};

} // namespace ura
