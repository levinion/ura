// @ts-check

// Optional plugins. Run `ura plugin install` for `ura/layouts` and
// `ura/animations`, then uncomment the imports below and the plugin
// section inside the configuration function.
// import layouts from "ura/layouts";
// import animations from "ura/animations";

/**
 * Ura configuration entry point.
 * @param {import("ura").ExtensionAPI} ura
 */
export default function (ura) {
  ura.registerKeybind("super+t", () => ura.spawn(["foot"]));
  ura.registerKeybind("super+q", () => ura.window.focused()?.close());
  ura.registerKeybind("super+f", () => ura.window.focused()?.toggleFullscreen());
  ura.registerKeybind("alt+space", () => ura.window.focused()?.toggleFloating());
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
      ura.output.focused()?.setTags([String(index)]);
    });
  }
  ura.registerKeybind("super+tab", () => {
    ura.output.focused()?.restoreTags();
  });

  // Optional layouts and animations. Requires `ura plugin install`.
  // ura.use() returns the plugin's controller handle, so bindings call
  // typed methods directly instead of stringly-typed runCommand calls:
  // const layout = ura.use(layouts, { inner: 10, outer: 10 });
  // ura.use(animations, { duration: 200, easing: ura.animation.easings.easeOutCubic });
  // ura.registerKeybind("super+space", () => layout.next());
  // ura.registerKeybind("super+m", () => layout.toggle("monocle"));
  // ura.registerKeybind("super+h", () => layout.focus("left"));
  // ura.registerKeybind("super+j", () => layout.focus("down"));
  // ura.registerKeybind("super+k", () => layout.focus("up"));
  // ura.registerKeybind("super+l", () => layout.focus("right"));
  // ura.registerKeybind("super+left", () => layout.dispatch("shrink"));
  // ura.registerKeybind("super+right", () => layout.dispatch("expand"));
  // ura.registerKeybind("super+shift+h", () => layout.swap("left"));
  // ura.registerKeybind("super+shift+return", () => layout.dispatch("promote"));
}
