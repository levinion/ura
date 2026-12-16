# Configuration

Reference for `init.js`, tags, keybindings, window rules, `plugins.json`, and the official layout and animation plugins. Read it when you are writing or reviewing a configuration.

## Configuration lookup and editor setup

Ura resolves the configuration directory once at startup:

| Order | Path |
| --- | --- |
| 1 | `$XDG_CONFIG_HOME/ura/init.js` |
| 2 | `$HOME/.config/ura/init.js` |
| 3 | `/etc/ura/init.js` (installed default) |

The configuration directory also holds the declarative plugin list and the editor metadata:

| File | Role |
| --- | --- |
| `init.js` | Configuration entry point |
| `plugins.json` | Single source of truth for installed plugins |
| `ura.d.ts` | TypeScript declarations for the core `"ura"` module |
| `jsconfig.json` | Maps `"ura"` and every declared plugin to its declarations |

`plugins.json` is plain JSON and belongs in your dotfiles repository. On a new machine, `ura plugin install` with no argument clones every declared plugin again. Plugins are plain ES modules: `ura plugin install` clones them as-is, with no build step or external toolchain.

`ura init` writes `init.js`, `ura.d.ts`, and `jsconfig.json`. `ura plugin` writes and reads `plugins.json`:

```sh
ura init            # keep an existing init.js
ura init --force    # overwrite init.js, refresh declarations
ura types           # refresh ura.d.ts and jsconfig.json only
```

`jsconfig.json` is generated: it maps `"ura"` to `./ura.d.ts` and every plugin declared in `plugins.json` to its `index.d.ts` (falling back to the package entry). Editors with a TypeScript server then resolve imports and offer completion. `init.js` begins with `// @ts-check`, which enables checking without a build step.

## Entry point

`init.js` is an ES module. Its default export receives an `ExtensionAPI`:

```js
// @ts-check

export default function (ura) {
  ura.registerKeybind("super+t", () => ura.spawn(["foot"]));
}
```

The function runs once when the session starts and again after a reload. Startup is strict: a missing `init.js` or a module that fails to load stops the process with status 1 instead of presenting a session without keybindings.

`ura.reload()` and `ura reload` pre-validate every extension and its import graph in a throwaway realm. Only a fully loadable set tears down the live realm and evaluates `init.js` from disk. When validation fails, the running keybindings, commands, and scopes stay intact and the error is reported with the message and stack, including the `init.js` line and column.

## Autostart and spawning processes

`ura.spawn(argv)` starts a program detached from the compositor:

```js
// Single argument is treated as a program name.
ura.spawn("foot");

// Arrays express the exact argv.
ura.spawn(["foot", "-a", "scratch", "-e", "sh", "-c", "echo ready"]);
```

Arguments are converted to strings. The child inherits the compositor's environment, including `WAYLAND_DISPLAY`, `XDG_RUNTIME_DIR`, and `URA_SOCKET`.

`ura.shell(command)` runs a shell command through `sh -c`, using the same detached spawn path and environment inheritance:

```js
ura.shell("wl-paste --watch cliphist store");
```

When a user systemd manager is reachable (`$XDG_RUNTIME_DIR/systemd/private` accepts connections) and `systemd-run --user` passes a one-time availability probe, Ura runs the command through `systemd-run --user --scope` so it lands in the user's session. Otherwise it falls back to a direct detached spawn. A command that exits with a non-zero status through `systemd-run` is not retried.

Start session services when the compositor is ready. `compositor.ready` fires once per process, after the backend, script engine, and IPC socket exist, and never again on reload, so `WAYLAND_DISPLAY` and `URA_SOCKET` are live for anything spawned from the handler:

```js
ura.on("compositor.ready", () => {
  ura.spawn(["kanshi"]);
  ura.spawn(["wl-paste", "--watch", "cliphist", "store"]);
  ura.spawn(["dms", "run"]);
});
```

## Keybindings

`ura.registerKeybind(combo, handler, options?)` accepts a single chord or an array of chords that share one handler:

```js
ura.registerKeybind(["super+q", "super+shift+q"], () => {
  ura.window.focused()?.close();
});
```

Chords are `modifier+...+key`. The last token is the key; every preceding token is a modifier. Leading and trailing whitespace is ignored, and modifiers are case-insensitive.

| Modifier | Token |
| --- | --- |
| Super / Logo | `super`, `mod4`, `logo` |
| Alt | `alt`, `mod1` |
| Control | `ctrl`, `control` |
| Shift | `shift` |
| Caps Lock | `caps` |
| Mod2, Mod3, Mod5 | `mod2`, `mod3`, `mod5` |

Keys are XKB keysym names (`Return`, `space`, `left`, `bracketleft`, `XF86AudioRaiseVolume`, and so on). Common aliases are accepted: `enter` (`Return`), `esc` (`Escape`), `bs` / `backspace` (`BackSpace`), `del` (`Delete`), `pgup` / `pageup` (`Page_Up`), and `pgdn` / `pagedown` (`Page_Down`). Pointer and wheel chords use `snake_case` keys `mouse_left`, `mouse_right`, `mouse_middle`, `mouse_side`, `mouse_extra`, `wheel_up`, `wheel_down`, `wheel_left`, and `wheel_right`:

```js
ura.registerKeybind("super+wheel_up", () =>
  ura.output.focused()?.setTags(["1"])
);
```

Empty tokens, unknown modifiers, and unknown keys are rejected: `registerKeybind` throws an `Error` naming the chord instead of dropping it silently. Non-function handlers throw a `TypeError`.

Options adjust when the handler fires:

| Option | Effect |
| --- | --- |
| `repeat: true` | Re-triggers while held, following the keyboard repeat rate and delay |
| `locked: true` | Fires while the session lock is active |
| `release: true` | Fires on key or button release instead of press |

```js
ura.registerKeybind("super+minus", () => shrink(), { repeat: true });
ura.registerKeybind("super+l", () => lock(), { locked: true });
ura.registerKeybind("super+f", () => toggle(), { release: true });
```

`registerKeybind` returns a `Disposable`; disposing it removes every chord of that registration:

```js
const binding = ura.registerKeybind("super+space", () =>
  ura.runCommand("layout.next")
);
binding.dispose();
```

## Tags (`namespace:index`)

Ura has no fixed workspace list. A tag is a `namespace:index` pair, and every output and every window carries a set of tags. Windows are visible when their tags intersect the output's selected tags, so tags are both workspaces and dwm-style marks.

| Input | Canonical name | Meaning |
| --- | --- | --- |
| `"1"` | `":1"` | Default namespace, index 1 |
| `"web"` | `"web:1"` | Namespace `web`, index 1 |
| `"web:2"` | `"web:2"` | Namespace `web`, index 2 |

`ura.tag` inspects the live tag set:

```js
const parsed = ura.tag.parse("web:2"); // { namespace: "web", index: 2, name: "web:2" }
ura.tag.format("", 1);                 // ":1"
ura.tag.all();                         // e.g. [":1", ":2", "web:1"]
ura.tag.namespaces();                  // e.g. ["", "web"]
ura.tag.byNamespace("web");            // e.g. ["web:1", "web:2"]
ura.tag.windows("1");                  // mapped windows on the default tag 1
```

Viewing and stepping:

```js
const output = ura.output.focused();

output?.setTags(["1"]);            // show the default tag 1
output?.toggleTag("scratch");     // dwm toggleview: add or remove a tag
output?.restoreTags();         // back to the tag set selected before
output?.nextIndex();              // step the primary tag index forward
output?.prevIndex();              // step back, clamped at index 1
output?.nextNamespace();          // cycle to the next namespace in use
output?.prevNamespace();          // cycle to the previous namespace
output?.setNamespace("web");   // select the last index seen in a namespace
```

Marks with tags:

```js
const windows = ura.window.all();
windows[0]?.toggleTag("code:1");  // pin, dwm mark style
windows[0]?.addTag("scratch");    // add without toggling
windows[0]?.removeTag("scratch"); // removing never leaves a window untagged
```

Tags are canonicalized by the API, so `"1"` and `":1"` address the same tag. Removing the last tag is a no-op, which keeps every mapped window reachable.

## Window rules

`ura.registerRule(rule)` applies a rule when a window is mapped. Rules are evaluated before JavaScript event handlers for the same window, so handlers observe the final state.

| Field | Type | Meaning |
| --- | --- | --- |
| `app_id` | `string \| RegExp` | Exact match, or pattern test, against the window `app_id` |
| `title` | `string \| RegExp` | Exact match, or pattern test, against the window title |
| `output` | `string \| RegExp` | Exact match, or pattern test, against the output name |
| `tags` | `string[]` | Replaces the window's tags |
| `floating` | `boolean` | Marks the window floating or tiled |
| `fullscreen` | `boolean` | Sets the fullscreen state |
| `opacity` | `number` | Sets the window opacity |
| `border_color` | `string` | Sets the window border color |
| `corner_radius` | `number` | Corner radius in logical pixels |
| `width` | `number` | Target width: pixels when > 1, or a fraction of the output's usable width in `(0, 1]` |
| `height` | `number` | Target height: pixels when > 1, or a fraction of the output's usable height in `(0, 1]` |
| `center` | `boolean` | Centers the window in the output's usable area |
| `z_index` | `number` | Sets the stacking layer, such as `ura.layer.floating` |
| `focus` | `boolean` | Focuses the window when the rule applies |

Every provided field must match for the rule to apply; absent fields are ignored. All matching rules are applied in registration order in the configuration realm on `window.pre_map`, ahead of user handlers. Geometry fields (`width`, `height`, `center`) are re-asserted on `window.map` in case the client overrides its initial commit size.

```js
ura.registerRule({ app_id: "mpv", floating: true });
ura.registerRule({ app_id: "pavucontrol", tags: ["scratch"] });
ura.registerRule({ title: "Picture-in-Picture", floating: true });
ura.registerRule({ app_id: /^firefox/, opacity: 0.9 });
ura.registerRule({ title: /\(playing\)/i, border_color: "#ff5555" });
```

`registerRule` returns a `Disposable`.

## Input, cursor, environment, and idle

Four small namespaces cover day-to-day session setup. All of them take effect immediately and are remembered for devices that attach later.

```js
ura.input.setKeyboard({
  repeat_rate: 30,
  repeat_delay: 250,
  layout: "us",
  variant: "",
  options: "",
});

ura.input.setPointer({
  accel_speed: 0.5,
  accel_profile: "flat",
  natural_scroll: false,
});

ura.input.setTouchpad({
  tap_to_click: true,
  natural_scroll: true,
  disable_while_typing: true,
  accel_speed: 0.2,
});

ura.input.setFocus({
  follow_mouse: true,
  unfocus_on_leave: false,
  delay: 5,
});

ura.cursor.setTheme("default", 24);
ura.cursor.setShape("pointer");
ura.cursor.setVisible(true);
const pos = ura.cursor.pos();

ura.env.set("EDITOR", "nvim");
ura.env.set({ EDITOR: "nvim", BROWSER: "firefox" });
const editor = ura.env.get("EDITOR");
ura.env.unset("BROWSER");

ura.idle.setInhibitor(true);
ura.idle.notifyActivity();
```

Keyboard settings apply to connected and newly attached keyboards. Pointer and touchpad settings are distinguished by libinput touchpad finger count and apply to matching devices. `input.setFocus` controls pointer focus: `follow_mouse` follows the pointer, `unfocus_on_leave` clears focus when the pointer leaves a window, and `delay` sets the hover delay in milliseconds. `env` writes the compositor process environment, so later `ura.spawn()` calls inherit the values. `idle.setInhibitor` and `idle.notifyActivity` forward to the seat idle inhibitor and activity clock.

`win.center()` centers a window in its output usable area. `win.beginMove()` and `win.beginResize()` start an interactive drag while a pointer button is already held; the grab ends on release or when the window unmaps.

```js
ura.registerKeybind("alt+mouse_left", () => {
  ura.window.atCursor()?.beginMove();
});
ura.registerKeybind("alt+mouse_right", () => {
  ura.window.atCursor()?.beginResize();
});
```

## Plugins and `plugins.json`

Plugins are external ES modules declared in `<config>/plugins.json`:

```json
{
  "plugins": [
    "https://github.com/levinion/ura#main:plugins/ura-layouts",
    "https://github.com/levinion/ura#main:plugins/ura-animations"
  ]
}
```

Repositories are cloned once into `$XDG_DATA_HOME/ura/packages/repos/<repo>` (or `~/.local/share/ura/packages/repos/<repo>`). Multiple entries from the same repository share one clone; nothing is symlinked and no per-plugin manifest is written. System packages live directly under `/usr/share/ura/packages/`.

Sources accept these forms:

| Form | Example |
| --- | --- |
| Plain URL or local path | `https://github.com/example/ura-plugin` |
| Fragment ref | `https://github.com/levinion/ura#main` |
| Fragment ref and subdirectory | `https://github.com/levinion/ura#main:plugins/ura-layouts` |
| Fragment subdirectory only | `https://github.com/levinion/ura#:plugins/ura-layouts` |
| GitHub tree URL | `https://github.com/levinion/ura/tree/main/plugins/ura-layouts` |

```sh
ura plugin install "https://github.com/levinion/ura#main:plugins/ura-layouts"
ura plugin install            # sync every entry in plugins.json
ura plugin list
ura plugin upgrade            # pull each unique repository once
ura plugin remove ura/layouts
```

A plugin package declares its module entry in `package.json`:

```json
{
  "name": "ura/layouts",
  "version": "0.4.0",
  "main": "index.js",
  "types": "index.d.ts"
}
```

The package `name` becomes the import specifier. Declared plugins are also scanned for auto-loaded extension files in their `ura.extensions` list; files under `<config>/extensions/*.js` are discovered as loose extensions.

## Official plugins

### ura/layouts

```sh
ura plugin install "https://github.com/levinion/ura#main:plugins/ura-layouts"
```

```js
import layouts from "ura/layouts";

export default function (ura) {
  ura.use(layouts, {
    default: "columns",
    order: ["columns", "master_stack", "monocle"],
    scope: "tag",
    inner: 10,
    outer: 10,
  });
}
```

| Option | Type | Default | Meaning |
| --- | --- | --- | --- |
| `default` | layout name (built-in or from `custom`) | `"columns"` | Layout used before any explicit switch |
| `order` | layout name array | `["columns", "master_stack", "monocle"]` | Cycle order for `layout.next` and `layout.prev` |
| `scope` | `"tag" \| "output"` | `"tag"` | Track the active layout per output tag or per output |
| `inner` | `number` | `10` | Gap between columns and stacked windows |
| `outer` | `number \| { top, right, bottom, left }` | `10` | Gap between the tiling area and the usable area |
| `master_stack` | `{ ratio?, keybinds? }` | `ratio: 0.55` | Per-layout block: master width fraction (clamped to `[0.2, 0.8]`) and this layout's keybinds |
| `scrolling` | `{ column_width?, column_widths?, center_focused?, keybinds? }` | `0.5`, `[1/3, 0.5, 2/3, 1]`, `false` | Per-layout block for scrolling column width, width presets, centering, and its keybinds |
| `columns` / `layouts.<name>` | `{ keybinds?, ... }` | none | Per-layout blocks for other built-in or custom layouts |
| `resize_step` | `number` | `0.05` | Fraction of the screen width transferred per expand or shrink |
| `min_fraction` | `number` | `0.1` | Smallest allowed column fraction |
| `focus_commands` | `boolean` | `true` | Register the `layout.focus_*` commands |
| `keybinds` | `Partial<Record<LayoutAction, string \| string[]>>` | none | Global declarative chords for layout actions (`next`, `prev`, `expand`, `shrink`, `promote`, `focus_*`, `swap_*`, `cycle_column_width`, `center_column`); registered with descriptions, listed by `ura.keybinds()`, and removed on dispose. Per-layout keybinds in each layout's block fire only while that layout is active |

Strategies:

| Layout | Behavior |
| --- | --- |
| `columns` | Weighted vertical columns. Every column owns a normalized width fraction; `layout.expand` and `layout.shrink` move a fixed fraction of the screen width between the focused column and its neighbor, so the step stays constant with any window count. |
| `rows` | Horizontal rows with per-window height fractions; expand/shrink adjust the focused row height. |
| `master_stack` | The first window occupies the left master column, the rest stack vertically on the right. `layout.expand` and `layout.shrink` adjust the master ratio instead of column fractions. |
| `halves` | One window fills the area; with two or more, the first takes the left half and the rest stack on the right. |
| `grid` | Balanced 2D grid (`ceil(sqrt(n))` columns); the last row stretches to fill the width. |
| `spiral` | Dwindle spiral alternating vertical and horizontal half splits. |
| `monocle` | Every visible tiled window receives the full tiling area. |
| `scrolling` | Niri-style horizontal scrolling strip. Each window occupies the scrolling block's `column_width` (default `0.5`) of the usable width, the viewport pans to keep the focused window visible, and expand/shrink adjust the focused column width. |

Commands:

| Command | Arguments | Effect |
| --- | --- | --- |
| `layout.set` | `{ name }` or a layout name | Switch the active layout and retile |
| `layout.next` | none | Cycle forward in `order` |
| `layout.prev` | none | Cycle backward in `order` |
| `layout.toggle` | `{ name }` or a layout name | Switch to `name`, or restore the previous layout when it is already active |
| `layout.current` | none | Return `{ layout, scope }` for the focused output |
| `layout.expand` | `{ step? }` | Give the focused window more space |
| `layout.shrink` | `{ step? }` | Give the focused window less space |
| `layout.focus_left` | none | Focus the nearest window to the left |
| `layout.focus_right` | none | Focus the nearest window to the right |
| `layout.focus_up` | none | Focus the nearest window above |
| `layout.focus_down` | none | Focus the nearest window below |
| `layout.swap_left` / `layout.swap_right` / `layout.swap_up` / `layout.swap_down` | none | Swap the focused window with its neighbor in that direction |
| `layout.swap_next` / `layout.swap_prev` | none | Swap the focused window with the next/previous window in scope order |
| `layout.promote` | none | Move the focused window to the master slot; when already first, swap with the second window |
| `layout.cycle_column_width` | none | Scrolling: cycle the focused column through the `column_widths` presets |
| `layout.center_column` | none | Scrolling: center the focused column in the viewport |
| `layout.dispatch` | `{ action, args? }` or `[action, args?]` | Invoke a named action on the active layout strategy (for example `center_column` or a custom action) |

`layout.expand` and `layout.shrink` accept `{ step }` to override `resize_step` for one call. Windows tile in a per-scope order list shown in `layout.current` order; `layout.swap_*` and `layout.promote` rearrange it, and every strategy (including `master_stack` and `monocle`) respects the reordered sequence. In `monocle`, directional focus steps through that order instead of searching geometrically. Retiling runs on window map, unmap, close, tag changes, floating/fullscreen changes, output tag changes, usable-geometry changes, output add, and output resume. Additional strategies can be registered with `options.custom`, `ura.layout.register(...)`, or the typed `defineLayout` helper without forking the plugin; see [`plugins.md`](plugins.md). Floating and fullscreen are orthogonal per-window states rather than layouts: every strategy skips floating/fullscreen windows, and they are toggled with `toggleFloating()` / `toggleFullscreen()` or rules.

When the active layout actually changes, the plugin emits `layout.change` through `ura.emit()`:

```js
ura.on("layout.change", ({ layout, previous, scope }) => {
  ura.log(`${scope}: ${previous} -> ${layout}`);
});
```

`scope` is the tracking key (`tag:<output>:<tag>` or `output:<id>`), and `previous` is the layout that was active before the switch.

Directional focus is built into the runtime layout engine and works geometrically even without `ura/layouts`:

```js
export default function (ura) {
  ura.registerKeybind("super+h", () => ura.layout.focus("left"));
}
```

### ura/animations

```sh
ura plugin install "https://github.com/levinion/ura#main:plugins/ura-animations"
```

```js
import animations from "ura/animations";

export default function (ura) {
  ura.use(animations, {
    duration: 200,
    easing: ura.animation.easings.easeOutCubic,
    window_open: { style: "popin", scale: 0.88 },
    window_move: { duration: 200 },
    window_close: { style: "slide", direction: "bottom", distance: 32 },
  });
}
```

Global options:

| Option | Type | Default | Meaning |
| --- | --- | --- | --- |
| `enabled` | `boolean` | `true` | Master switch for every category |
| `slowdown` | `number` | `1.0` | Multiplies every duration; clamped at `0` |
| `duration` | `number` | `200` | Default duration in milliseconds |
| `easing` | `EasingSpec` | `ura.animation.easings.easeOutCubic` | Default curve |

Category options accept `false` to disable a category, or an object that inherits the global values:

| Category | Defaults | Fields |
| --- | --- | --- |
| `window_open` | `style: "popin"`, `scale: 0.88`, `fade: true` | `enabled`, `style`, `duration`, `easing`, `scale`, `fade`, `direction`, `distance`, `rotation` |
| `window_move` | `enabled: true` | `enabled`, `duration`, `easing` |
| `window_close` | `style: "fade"`, `fade: true` | Same fields as `window_open` |

Transition styles:

| Style | Behavior |
| --- | --- |
| `popin` | Starts scaled around the target center by `scale`, with an optional fade |
| `slide` | Starts shifted from the target by `direction` (`bottom`, `top`, `left`, `right`) and `distance` in pixels (default `48`), with an optional fade |
| `fade` | Starts at the target geometry with opacity 0 |
| `none` | No animation |

Custom styles can be registered with `options.styles`, or a strategy object can be passed directly as `window_open.style` / `window_close.style`; see [`plugins.md`](plugins.md).

The plugin cooperates with layouts through `ura.registerTransition()`: layouts call `setGeometry` without animation options, and the first geometry of a new window receives the open transition, later geometry receives the move transition, and `window.pre_unmap` runs the close transition. Layouts never duplicate animation configuration. Open animations fire at most once per newly mapped window regardless of whether `ura.use(animations)` runs before or after `ura.use(layouts)`.

The `ura.animation.easings` object contains presets and two constructors:

| Preset | Cubic Bézier |
| --- | --- |
| `linear` | `"linear"` |
| `easeInQuad` | `[0.11, 0, 0.5, 0]` |
| `easeOutQuad` | `[0.5, 1, 0.89, 1]` |
| `easeInOutQuad` | `[0.45, 0, 0.55, 1]` |
| `easeInCubic` | `[0.32, 0, 0.67, 0]` |
| `easeOutCubic` | `[0.33, 1, 0.68, 1]` |
| `easeInOutCubic` | `[0.65, 0, 0.35, 1]` |
| `easeOutExpo` | `[0.16, 1, 0.3, 1]` |
| `easeInOutSine` | `[0.37, 0, 0.63, 1]` |

```js
const curve = ura.animation.easings.cubicBezier(0.2, 0, 0.2, 1);
const bounce = ura.animation.easings.spring({ stiffness: 300, damping: 26 });
```

`ura.animation.easings.cubicBezier(x1, y1, x2, y2)` returns a four-element tuple. `ura.animation.easings.spring(options)` returns a function of `t` in `[0, 1]` with `f(0) === 0` and `f(1) === 1`; defaults are `stiffness: 300` and `damping: 26`.

## Custom commands

Register commands to expose operations to keybindings, `ura.runCommand()`, and `ura cmd`:

```js
ura.registerCommand("window.close_focused", {
  description: "Close the focused window",
  handler: () => ura.window.focused()?.close(),
});

ura.registerKeybind("super+q", () => ura.runCommand("window.close_focused"));
```

```sh
ura cmd window.close_focused
ura cmd --json layout.current
```

The handler receives the parsed argument object. `runCommand` returns the handler's return value; `ura cmd` prints the JSON `result` field. Registered commands are listed by `ura script status`, `ura cmd --list`, and can be invoked through `ura cmd <name>`.

A bare function can be passed instead of a spec object, and `ura.registerCommands({ ... })` registers a whole map in one call, returning a single `Disposable` that unregisters every entry:

```js
ura.registerCommand("window.close_focused", () =>
  ura.window.focused()?.close(),
);
ura.registerCommands({
  "layout.next": () => ura.layout.next(),
  "layout.prev": { description: "Previous layout", handler: () => ura.layout.prev() },
});
```

## Scoped extensions

`ura.use(plugin, options)` runs `plugin` in a child scope and returns a `Disposable`:

```js
const scratchpad = ura.use((child) => {
  child.registerKeybind("super+s", () => child.spawn(["foot"]));
  child.registerRule({ tags: ["scratch"], floating: true });

  return {
    dispose() {
      // Optional cleanup of resources outside the API, such as files or sockets.
    },
  };
});

scratchpad.dispose();
```

Disposing a scope removes its listeners, commands, keybindings, rules, timers, and transition resolvers, recursively disposes child scopes, and calls the `dispose()` returned by the plugin.

## Complete example

The following `init.js` wires the official plugins, autostart, window rules, tag navigation, and layout shortcuts in one place:

```js
// @ts-check

import layouts from "ura/layouts";
import animations from "ura/animations";

export default function (ura) {
  ura.use(layouts, {
    default: "columns",
    scope: "tag",
    inner: 10,
    outer: 10,
    resize_step: 0.05,
    min_fraction: 0.1,
  });

  ura.use(animations, {
    duration: 200,
    easing: ura.animation.easings.easeOutCubic,
    window_open: { style: "popin", scale: 0.88, fade: true },
    window_move: { duration: 200, easing: ura.animation.easings.spring() },
    window_close: { style: "slide", direction: "bottom", distance: 32 },
  });

  ura.on("compositor.ready", () => {
    ura.spawn(["kanshi"]);
    ura.spawn(["wl-paste", "--watch", "cliphist", "store"]);
    ura.spawn(["dms", "run"]);
  });

  ura.registerRule({ app_id: "mpv", floating: true });
  ura.registerRule({ app_id: "pavucontrol", floating: true, tags: ["scratch"] });
  ura.registerRule({ title: "Picture-in-Picture", floating: true });

  const output = () => ura.output.focused();
  const focused = () => ura.window.focused();

  // Applications.
  ura.registerKeybind("super+t", () => ura.spawn(["foot"]));
  ura.registerKeybind("super+q", () => focused()?.close());
  ura.registerKeybind("super+f", () => {
    const window = focused();
    if (window) window.setFullscreen(!window.fullscreen);
  });
  ura.registerKeybind("alt+space", () => {
    const window = focused();
    if (window) window.setFloating(!window.floating);
  });
  ura.registerKeybind("super+shift+r", () => ura.reload());
  ura.registerKeybind("super+shift+e", () => ura.quit());

  // Layouts and focus.
  ura.registerKeybind("super+space", () => ura.runCommand("layout.next"));
  ura.registerKeybind("super+m", () =>
    ura.runCommand("layout.toggle", { name: "monocle" })
  );
  ura.registerKeybind("super+left", () => ura.runCommand("layout.shrink"));
  ura.registerKeybind("super+right", () => ura.runCommand("layout.expand"));
  for (const [key, direction] of [
    ["h", "left"],
    ["j", "down"],
    ["k", "up"],
    ["l", "right"],
  ]) {
    ura.registerKeybind(`super+${key}`, () =>
      ura.runCommand(`layout.focus_${direction}`)
    );
  }

  // Tags: view, toggle view, move, mark, step, namespaces, previous.
  for (let index = 1; index <= 5; index++) {
    ura.registerKeybind(`super+${index}`, () =>
      output()?.setTags([String(index)])
    );
    ura.registerKeybind(`super+ctrl+${index}`, () =>
      output()?.toggleTag(String(index))
    );
    ura.registerKeybind(`super+shift+${index}`, () =>
      focused()?.setTags([String(index)])
    );
    ura.registerKeybind(`super+alt+${index}`, () =>
      focused()?.toggleTag(String(index))
    );
  }
  ura.registerKeybind("super+tab", () => output()?.restoreTags());
  ura.registerKeybind("super+bracketleft", () => output()?.prevIndex());
  ura.registerKeybind("super+bracketright", () => output()?.nextIndex());
  ura.registerKeybind("super+ctrl+left", () => output()?.prevNamespace());
  ura.registerKeybind("super+ctrl+right", () => output()?.nextNamespace());
}
```
