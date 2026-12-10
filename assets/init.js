// @ts-check
// Type definitions live in `ura.d.ts`; point your editor at it for completion:
//   /// <reference path="/usr/share/ura/ura.d.ts" />

import animations, { easings } from "ura/animations";
import tiling from "ura/layouts";

/**
 * Ura's built-in script entry point.
 * @param {import("ura").ExtensionAPI} ura
 */
export default function (ura) {
  ura.use(tiling, {
    inner: 10,
    outer: 10,
    animation: { duration: 200, easing: easings.easeOutCubic },
  });
  ura.use(animations, {
    duration: 200,
    easing: easings.easeOutCubic,
  });

  ura.registerKeybind("super+t", () => ura.spawn(["foot"]));
  ura.registerKeybind("super+q", () => ura.window.focused()?.close());
  ura.registerKeybind("super+shift+r", () => ura.reload());
  ura.registerKeybind("super+shift+e", () => ura.quit());

  ura.registerKeybind("super+f", () => {
    const win = ura.window.focused();
    if (win) win.setFullscreen(!win.fullscreen);
  });
  ura.registerKeybind("alt+space", () => {
    const win = ura.window.focused();
    if (win) win.setFloating(!win.floating);
  });

  ura.registerKeybind("super+h", () => ura.runCommand("layout.focus-left"));
  ura.registerKeybind("super+j", () => ura.runCommand("layout.focus-down"));
  ura.registerKeybind("super+k", () => ura.runCommand("layout.focus-up"));
  ura.registerKeybind("super+l", () => ura.runCommand("layout.focus-right"));
  ura.registerKeybind("super+left", () => ura.runCommand("layout.shrink"));
  ura.registerKeybind("super+right", () => ura.runCommand("layout.expand"));
  ura.registerKeybind("super+shift+f", () =>
    ura.runCommand("layout.toggle-monocle")
  );
}
