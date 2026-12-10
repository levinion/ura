// @ts-check
// Type definitions live in `ura.d.ts`; point your editor at it for completion:
//   /// <reference path="./ura.d.ts" />

/**
 * Ura configuration entry point.
 * @param {import("ura").ExtensionAPI} ura
 */
export default function (ura) {
  ura.registerKeybind("super+t", () => ura.spawn(["foot"]));
  ura.registerKeybind("super+q", () => ura.window.focused()?.close());
  ura.registerKeybind("super+f", () => {
    const window = ura.window.focused();
    if (window) window.setFullscreen(!window.fullscreen);
  });
  ura.registerKeybind("alt+space", () => {
    const window = ura.window.focused();
    if (window) window.setFloating(!window.floating);
  });
  ura.registerKeybind("super+shift+r", () => ura.reload());
  ura.registerKeybind("super+shift+e", () => ura.quit());

  for (let index = 1; index <= 5; index++) {
    ura.registerKeybind(`super+${index}`, () => {
      ura.output.focused()?.select([String(index)]);
    });
  }
  ura.registerKeybind("super+tab", () => {
    ura.output.focused()?.selectPrevious();
  });
}
