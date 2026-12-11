// @ts-check

// Optional plugins. Run `ura plugin install` for `ura/layouts` and
// `ura/animations`, then uncomment the imports below and the plugin
// section inside the configuration function.
// import layouts from "ura/layouts";
// import animations, { easings } from "ura/animations";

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
  ura.registerKeybind("super+mouse_left", () =>
    ura.window.atCursor()?.beginMove(),
  );
  ura.registerKeybind("super+mouse_right", () =>
    ura.window.atCursor()?.beginResize(),
  );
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

  // Optional layouts and animations. Requires `ura plugin install`:
  // ura.use(layouts, { inner: 10, outer: 10 });
  // ura.use(animations, { duration: 200, easing: easings.easeOutCubic });
  // ura.registerKeybind("super+space", () => ura.runCommand("layout.next"));
  // ura.registerKeybind("super+m", () =>
  //   ura.runCommand("layout.toggle", { name: "monocle" }),
  // );
  // ura.registerKeybind("super+h", () => ura.runCommand("layout.focus_left"));
  // ura.registerKeybind("super+j", () => ura.runCommand("layout.focus_down"));
  // ura.registerKeybind("super+k", () => ura.runCommand("layout.focus_up"));
  // ura.registerKeybind("super+l", () => ura.runCommand("layout.focus_right"));
  // ura.registerKeybind("super+left", () => ura.runCommand("layout.shrink"));
  // ura.registerKeybind("super+right", () => ura.runCommand("layout.expand"));
}
