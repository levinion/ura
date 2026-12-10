# Configuration

Reference for `init.js`: where Ura looks for it, how the entry point is invoked, and how keybindings, rules, built-in layouts, animations, commands, and plugins behave. Read it when you are writing or reviewing a configuration.

## Configuration lookup and editor setup

Ura resolves the configuration directory once at startup:

| Order | Path |
| --- | --- |
| 1 | `$XDG_CONFIG_HOME/ura/init.js` |
| 2 | `$HOME/.config/ura/init.js` |
| 3 | `/etc/ura/init.js` (installed default) |

`ura init` writes `init.js`, `ura.d.ts`, and `jsconfig.json` to the resolved user configuration directory:

```sh
ura init            # keep an existing init.js
ura init --force    # overwrite init.js, refresh declarations
ura init ~/src/ura  # initialize another directory
```

`ura types` writes fresh declarations without touching `init.js`:

```sh
ura types                       # $XDG_CONFIG_HOME/ura/ura.d.ts
ura types ./ura.d.ts            # explicit path
```

`jsconfig.json` maps the built-in module specifiers `"ura"`, `"ura/layouts"`, and `"ura/animations"` to `./ura.d.ts`, and maps every installed package in the package directory to its absolute path. Editors with a TypeScript server then resolve imports and offer completion. `init.js` begins with `// @ts-check`, which enables checking without a build step.

## Entry point

`init.js` is an ES module. Its default export receives an `ExtensionAPI`:

```js
// @ts-check

export default function (ura) {
  ura.registerKeybind("super+Return", () => ura.spawn(["foot"]));
}
```

The function runs once when the session starts and again after a reload. `ura.reload()` and `ura reload` tear down the QuickJS realm, reload discovered extensions, and evaluate `init.js` from disk. Errors thrown at module scope abort the reload and are reported with the message and stack, including the `init.js` line and column.

## Autostart and spawning processes

`ura.spawn(argv)` starts a program detached from the compositor:

```js
// Single argument is treated as a program name.
ura.spawn("foot");

// Arrays express the exact argv.
ura.spawn(["foot", "-a", "scratch", "-e", "sh", "-c", "echo ready"]);
```

Arguments are converted to strings. The child inherits the compositor's environment, including `WAYLAND_DISPLAY`, `XDG_RUNTIME_DIR`, and `URA_SOCKET`.

When a user systemd manager is reachable (`$XDG_RUNTIME_DIR/systemd/private` accepts connections), Ura runs the command through `systemd-run --user --scope` so it lands in the user's session. Otherwise it falls back to a direct detached spawn. If `systemd-run` exits early with a failure, Ura logs a warning and retries the direct spawn.

## Keybindings

`ura.registerKeybind(combo, handler)` accepts a single chord or an array of chords that share one handler:

```js
ura.registerKeybind(["super+q", "super+shift+q"], () => {
  ura.window.focused()?.close();
});
```

Chords are `modifier+...+key`. The last token is the key; every preceding token is a modifier. Leading and trailing whitespace is ignored, and modifiers are case-insensitive.

| Modifier | Token |
| --- | --- |
| Super / Logo | `super` |
| Alt | `alt` |
| Control | `ctrl` |
| Shift | `shift` |
| Caps Lock | `caps` |
| Mod2, Mod3, Mod5 | `mod2`, `mod3`, `mod5` |

Keys are XKB keysym names (`Return`, `space`, `left`, `XF86AudioRaiseVolume`, and so on). Pointer and wheel chords are also supported with the keys `mouseleft`, `mouseright`, `mousemiddle`, `mouseside`, `mouseextra`, `wheelup`, `wheeldown`, `wheelleft`, and `wheelright`:

```js
ura.registerKeybind("super+wheelup", () =>
  ura.output.focused()?.select(["1"])
);
```

Empty chords, missing keys, and non-function handlers throw a `TypeError` at registration time. `registerKeybind` returns a `Disposable`; disposing it removes every chord of that registration:

```js
const binding = ura.registerKeybind("super+space", () => ura.spawn(["fuzzel"]));
binding.dispose();
```

## Window rules

`ura.registerRule(rule)` applies a rule when a window is mapped. Rules are evaluated before JavaScript event handlers for the same window, so handlers observe the final state.

| Field | Type | Meaning |
| --- | --- | --- |
| `app_id` | `string` | Exact match against the window `app_id` |
| `title` | `string` | Exact match against the window title |
| `output` | `string` | Exact match against the output name |
| `tags` | `string[]` | Replaces the window's tags |
| `floating` | `boolean` | Marks the window floating or tiled |
| `fullscreen` | `boolean` | Sets the fullscreen state |

Every provided field must match for the rule to apply; absent fields are ignored. All matching rules are applied in registration order.

```js
ura.registerRule({ app_id: "mpv", floating: true });
ura.registerRule({ app_id: "pavucontrol", tags: ["scratch"] });
ura.registerRule({ title: "Picture-in-Picture", floating: true });
```

Tags are plain strings. A tag without a numeric suffix is normalized to `:1`; namespaced tags use `namespace:index`:

```js
ura.registerKeybind("super+1", () => ura.output.focused()?.select(["1"]));
ura.registerKeybind("super+2", () => ura.output.focused()?.select(["web:1"]));
```

`registerRule` returns a `Disposable`.

## Built-in modules

Both modules are embedded in the compositor binary and need no installation.

### ura/layouts

`tiling` is the default export. It arranges visible, non-floating, non-fullscreen windows on each output as weighted horizontal columns:

```js
import tiling from "ura/layouts";

export default function (ura) {
  ura.use(tiling, {
    inner: 10,
    outer: 10,
    animation: { duration: 200, easing: "linear" },
  });
}
```

| Option | Type | Default | Meaning |
| --- | --- | --- | --- |
| `inner` | `number` | `10` | Gap between columns, in logical pixels |
| `outer` | `number \| { top, right, bottom, left }` | `10` | Gap between the tiling area and the output's usable area |
| `animation` | `AnimationOptions` | none | Applied to every geometry change; omit for instant retiling |

Each window has a weight, initially `1`. `layout.expand` and `layout.shrink` add or subtract `ratio` (default `0.1`); weights never drop below `0.1`. Retiling runs on window map, unmap, close, tag changes, output tag changes, usable-geometry changes, output add, and output resume.

Registered commands:

| Command | Arguments | Effect |
| --- | --- | --- |
| `layout.focus-left` | none | Focus the nearest window to the left |
| `layout.focus-right` | none | Focus the nearest window to the right |
| `layout.focus-up` | none | Focus the nearest window above |
| `layout.focus-down` | none | Focus the nearest window below |
| `layout.expand` | `{ ratio?: number }` | Increase the focused window's weight |
| `layout.shrink` | `{ ratio?: number }` | Decrease the focused window's weight |
| `layout.toggle-monocle` | none | Raise the focused window over the tiling area, or restore it |

`monocle` gives every window the full usable area; its only option is `animation`. `floating` registers the focus commands and leaves window placement to rules and animation calls:

```js
import { floating, monocle } from "ura/layouts";

export default function (ura) {
  ura.use(monocle, { animation: { duration: 160 } });
}
```

### ura/animations

The default export animates window open and close fades:

```js
import animations, { easings } from "ura/animations";

export default function (ura) {
  ura.use(animations, {
    duration: 200,
    easing: easings.easeOutCubic,
    open: true,
    close: true,
  });
}
```

| Option | Type | Default | Meaning |
| --- | --- | --- | --- |
| `duration` | `number` | `200` | Fade duration in milliseconds |
| `easing` | `EasingSpec` | `easings.easeOutCubic` | Curve used for the fade |
| `open` | `boolean` | `true` | Animate `window.map` from opacity 0 to 1 |
| `close` | `boolean` | `true` | Animate `window.pre_unmap` from the current opacity to 0 |

The `easings` export contains preset curves and two constructors:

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
const curve = easings.cubicBezier(0.2, 0, 0.2, 1);
const bounce = easings.spring({ stiffness: 300, damping: 26 });
```

`cubicBezier(x1, y1, x2, y2)` returns a four-element tuple. `spring(options)` returns a function of `t` in `[0, 1]`, normalized so `f(1) === 1`; defaults are `stiffness: 300` and `damping: 26`.

## Custom commands

Register commands to expose operations to keybindings, `ura.runCommand()`, and `ura cmd`:

```js
ura.registerCommand("window.close-focused", {
  description: "Close the focused window",
  handler: () => ura.window.focused()?.close(),
});

ura.registerKeybind("super+q", () => ura.runCommand("window.close-focused"));
```

```sh
ura cmd window.close-focused
ura cmd --json layout.expand
```

The handler receives the parsed argument object. `runCommand` returns the handler's return value; `ura cmd` prints the JSON `result` field. Registered commands are listed by `ura script status` and can be invoked through `ura cmd <name>`.

## Scoped extensions and plugins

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

Disposing a scope removes its listeners, commands, keybindings, rules, and timers, recursively disposes child scopes, and calls the `dispose()` returned by the plugin.

Plugins installed as packages are discovered from the package directories and loaded at startup:

| Directory | Scope |
| --- | --- |
| `$XDG_DATA_HOME/ura/packages` (or `~/.local/share/ura/packages`) | User packages |
| `/usr/share/ura/packages` | System packages |

```sh
ura plugin list
ura plugin install https://github.com/example/ura-plugin
ura plugin update [name]
ura plugin remove name
```

`install` clones the repository into the user package directory; the package name is the last path segment with any `.git` suffix removed. `update` runs `git pull --ff-only` for one package or all of them. Installing and removing packages refreshes `jsconfig.json` when the configuration directory already exists.

A package declares the files to load in `package.json`:

```json
{
  "name": "example-plugin",
  "ura": {
    "extensions": ["index.js"]
  }
}
```

Each listed file is evaluated as an ES module. Extension files placed directly in `<config>/extensions/*.js` (or the equivalent directory under the data and system roots) are also discovered. Extension errors appear in the log at startup and after `ura reload`.
