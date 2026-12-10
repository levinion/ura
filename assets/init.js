// @ts-check
// Type definitions live in `ura.d.ts`; point your editor at it for completion:
//   /// <reference path="/usr/share/ura/ura.d.ts" />

/**
 * Ura's built-in script entry point.
 * @param {import("ura").ExtensionAPI} ura
 */
export default function (ura) {
  ura.registerKeybind("super", "Return", () => {
    ura.spawn(["foot"]);
  });

  ura.registerKeybind("super", "q", () => {
    ura.window.focused()?.close();
  });

  ura.registerKeybind("super", "r", () => {
    ura.log("reloading compositor configuration");
    ura.notify("Ura", "Configuration reload requested");
  });

  // Declarative window rules are matched in C++ before JS handlers run.
  ura.registerRule({
    app_id: "mpv",
    floating: true,
  });

  ura.registerRule({
    app_id: "pavucontrol",
    tags: ["scratch"],
  });

  ura.registerCommand("window.close-focused", {
    description: "Close the focused window",
    handler: () => ura.window.focused()?.close(),
  });

  ura.registerCommand("window.list", {
    description: "Print the current window list",
    handler: () => {
      return ura.window
        .all()
        .map((window) => `${window.id}: ${window.title}`)
        .join("\n");
    },
  });

  ura.on("window.open", (event) => {
    ura.log(`window opened: ${event.id}`);
  });

  ura.on("window.focus", (event) => {
    ura.log(`window focused: ${event.id}`);
  });

  // High-frequency pointer events are coalesced to one notification per frame.
  ura.on("cursor.move", (event) => {
    // Use event.x / event.y for cursor-driven overlays or HUDs.
    void event;
  });
}
