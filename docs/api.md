# JavaScript API

Runtime semantics for the JavaScript API: module resolution, scope ownership, events, handles, timers, and lifecycle. Read it when you need more than the signatures.

Exact TypeScript signatures live in [`../src/script/ura.d.ts`](../src/script/ura.d.ts); `ura types` exports the same file into your configuration directory. This page documents behavior that the declarations cannot express.

## Runtime and modules

Configuration runs in an isolated [QuickJS-NG](https://github.com/quickjs-ng/quickjs) realm. Each realm evaluates `init.js` and the discovered extensions as ES modules. Three specifiers are built into the binary:

| Specifier | Exports |
| --- | --- |
| `"ura"` | The root API object and its named exports (`window`, `output`, `spawn`, `notify`, `quit`, `reload`, `runCommand`, `log`, `use`) |
| `"ura/layouts"` | `tiling` (default), `monocle`, `floating` |
| `"ura/animations"` | `animations` (default), `easings` |

Relative imports resolve against the importing file, so a configuration can split helpers into local modules:

```js
import { scratchpad } from "./lib/scratchpad.js";
```

Module evaluation is asynchronous. A top-level throw rejects the module promise and is reported with the message and stack, including the failing file, line, and column. `ura reload` reports the same error and keeps the session running.

## UraApi and ExtensionAPI

The `"ura"` module exposes a `UraApi`. The default export of `init.js`, and of every function passed to `ura.use()`, receives an `ExtensionAPI`:

| Interface | Provides |
| --- | --- |
| `UraApi` | `window`, `output`, `spawn`, `notify`, `quit`, `reload`, `runCommand`, `log`, `use` |
| `ExtensionAPI` | Everything in `UraApi`, plus `on`, `once`, `registerCommand`, `registerKeybind`, `registerRule`, `timer`, and `dispose` |

Subscriptions, commands, keybindings, rules, and timers registered through an `ExtensionAPI` belong to that scope. The root `UraApi` has no scope of its own, so `ura.use()` is the way to create one.

```js
// @ts-check

export default function (ura) {
  const workspace = ura.use((child, options) => {
    child.registerKeybind("super+grave", () =>
      child.runCommand("layout.toggle-monocle")
    );

    return {
      dispose() {
        // Called when the scope is disposed or the configuration reloads.
      },
    };
  }, { name: "workspace" });

  workspace.dispose();
}
```

## Scope lifecycle and Disposable

`ura.use(plugin, options)` creates a child scope, calls `plugin(childApi, options)`, and returns a `Disposable`. A plugin may also return an object with a `dispose()` method; it is invoked when the scope is disposed.

Disposing a scope performs these steps in order:

| Step | Effect |
| --- | --- |
| 1 | Dispose child scopes, depth first |
| 2 | Call the `dispose()` returned by the plugin, if any |
| 3 | Remove event listeners registered in the scope |
| 4 | Unregister commands, including keybind command trampolines |
| 5 | Remove keybindings and sync the native keymap |
| 6 | Remove window rules |
| 7 | Cancel timers |
| 8 | Remove the scope from its parent |

`ura.reload()` and `ura reload` also destroy the whole QuickJS realm: every scope is disposed, the realm is rebuilt from disk, and `init.js` plus discovered extensions are evaluated again. Anything held outside the API (files, sockets, child processes) must be released in the plugin's own `dispose()`.

## Windows

`ura.window` is a snapshot view. Every call reads the current compositor state, and every handle reflects the state at the time the handle was created; re-query `ura.window.get(id)` to refresh.

| Method | Returns |
| --- | --- |
| `all()` | `WindowHandle[]` for every known window |
| `focused()` | The focused `WindowHandle`, or `null` |
| `get(id)` | The handle for `id`, or `null` |

`WindowData` fields:

| Field | Type | Meaning |
| --- | --- | --- |
| `id` | `number` | Stable window identifier |
| `app_id` | `string` | Wayland app id |
| `title` | `string` | Window title |
| `output` | `number` | Output entity id |
| `x`, `y` | `number` | Logical position |
| `width`, `height` | `number` | Logical size |
| `focused` | `boolean` | Focus state |
| `fullscreen` | `boolean` | Fullscreen state |
| `maximized` | `boolean` | Maximized state |
| `floating` | `boolean` | Floating state |
| `mapped` | `boolean` | Whether the window is mapped |
| `opacity` | `number` | Opacity in `[0, 1]` |
| `z_index` | `number` | Stacking layer |
| `tags` | `string[]` | Selected tags |

`WindowHandle` methods:

| Method | Effect |
| --- | --- |
| `close()` | Ask the client to close |
| `focus()` | Focus the window |
| `move(x, y, options?)` | Move with an optional animation |
| `resize(width, height, options?)` | Resize with an optional animation |
| `setGeometry(x, y, width, height, options?)` | Move and resize in one step |
| `setOpacity(value, options?)` | Set opacity, optionally animated |
| `setZIndex(z)` | Set the stacking layer |
| `setTags(tags)` | Replace the window tags |
| `setFloating(flag)` | Toggle floating |
| `setFullscreen(flag)` | Toggle fullscreen |

Handles are plain objects, not live references. A window closed by the client still yields a handle until the next snapshot, so guard with `mapped` when the distinction matters.

```js
for (const win of ura.window.all()) {
  if (!win.mapped || win.floating) continue;
  win.setOpacity(0.9);
}
```

## Outputs

`ura.output` mirrors the window API:

| Method | Returns |
| --- | --- |
| `all()` | `OutputHandle[]` |
| `focused()` | The focused `OutputHandle`, or `null` |
| `get(id)` | The handle for `id`, or `null` |

`OutputData` fields:

| Field | Type | Meaning |
| --- | --- | --- |
| `id` | `number` | Output entity id |
| `name` | `string` | Connector name, such as `DP-1` |
| `x`, `y` | `number` | Logical position in the layout |
| `width`, `height` | `number` | Logical size |
| `usable_x`, `usable_y` | `number` | Usable area origin, excluding layer-shell exclusive zones |
| `usable_width`, `usable_height` | `number` | Usable area size |
| `scale` | `number` | Output scale |
| `focused` | `boolean` | Focus state |
| `tags` | `string[]` | Selected tags |

`OutputHandle.select(tags)` replaces the output's selected tags. Tags without a numeric suffix are normalized to `:1`, and namespaced tags use `name:index`:

A practical use of the usable area is centering a floating window without overlapping bars:

```js
ura.output.focused()?.select(["1"]);
ura.output.focused()?.select(["web:2"]);

const output = ura.output.focused();
const win = ura.window.focused();
if (output && win) {
  win.setGeometry(
    Math.round(output.usable_x + (output.usable_width - win.width) / 2),
    Math.round(output.usable_y + (output.usable_height - win.height) / 2),
    win.width,
    win.height
  );
}
```

## Animations and easing

`AnimationOptions` is accepted by `move`, `resize`, `setGeometry`, `setOpacity`, and the built-in layout options:

| Field | Type | Default | Meaning |
| --- | --- | --- | --- |
| `duration` | `number` | `0` | Animation length in milliseconds |
| `easing` | `EasingSpec` | `"linear"` | Curve applied over the duration |

`EasingSpec` accepts four forms:

| Form | Example | Behavior |
| --- | --- | --- |
| `"linear"` | `"linear"` | No easing |
| Cubic Bézier tuple | `[0.33, 1, 0.68, 1]` | Evaluated as a cubic Bézier |
| Sample array | `[0, 0.4, 0.8, 1]` | Resampled to the animation timeline |
| Function | `(t) => t * t` | Sampled at 65 points over `[0, 1]` |

Function and array inputs are normalized in JavaScript to finite numbers. If a curve produces `NaN`, `Infinity`, or a non-numeric value, the compositor falls back to linear instead of failing, and the window operation still completes.

## Events

`ura.on(event, handler)` subscribes and returns a `Disposable`. `ura.once(event, handler)` removes the subscription before the handler runs. Event names accept an exact name or `"*"` to receive every event.

| Event | Payload | Fires when |
| --- | --- | --- |
| `window.open` | `{ id, pid? }` | A toplevel is created |
| `window.close` | `{ id }` | A toplevel is destroyed |
| `window.focus` | `{ id }` | The window gains focus |
| `window.unfocus` | `{ id }` | The window loses focus |
| `window.pre_activate` | `{ id }` | Before a window becomes active |
| `window.activate` | `{ id }` | After a window becomes active |
| `window.pre_map` | `{ id, initial?, pid? }` | Before the first buffer is mapped |
| `window.map` | `{ id, initial?, pid? }` | The window is mapped |
| `window.pre_unmap` | `{ id }` | Before the window is unmapped |
| `window.unmap` | `{ id }` | The window is unmapped |
| `window.move` | `{ id }` | The position changed |
| `window.resize` | `{ id }` | The size changed |
| `window.title` | `{ id }` | The title changed |
| `window.app_id` | `{ id }` | The app id changed |
| `window.icon` | `{ id }` | The icon changed |
| `window.tags` | `{ id, from, to }` | The window tags changed |
| `window.request_fullscreen` | `{ id, requested_fullscreen?, fullscreen?, output_id? }` | A client requests fullscreen |
| `window.request_maximize` | `{ id }` | A client requests maximize |
| `output.add` | `{ id }` | An output is created and enabled |
| `output.resume` | `{ id }` | A stored output configuration is restored |
| `output.tags` | `{ id, from, to }` | The output tags changed |
| `output.usable_geometry` | `{ id }` | The usable area changed |
| `seat.input_add` | `{ name }` | An input device is added |
| `seat.key` | `{ id, state }` | A key is pressed or released |
| `seat.mouse_button` | `{ id, state }` | A pointer button is pressed or released |
| `seat.mouse_axis` | `{ id }` | A pointer axis event occurs |
| `session.lock` | `null` | The session is locked |
| `session.unlock` | `null` | The session is unlocked |
| `idle.timeout` | `{ name, timeout }` | A named idle timeout fires |
| `idle.resume` | `{ idle }` | Idle state ends |
| `cursor.move` | `{ x, y, dx, dy }` | The cursor moved |
| `compositor.notify` | `{ summary, body }` | `ura.notify()` was called |

Handler exceptions are caught and logged; they do not interrupt the compositor or the remaining handlers.

```js
const subscription = ura.on("window.map", (event) => {
  ura.log(`mapped ${event.id}`);
});

ura.once("output.add", (event) => {
  ura.spawn(["kanshi"]);
});

subscription.dispose();
```

## Timers

`ura.timer` schedules callbacks inside the current scope:

```js
const fade = ura.timer.after(250, () => ura.log("late"));
const tick = ura.timer.every(1000, () => ura.log("one second"));
```

| Method | Behavior |
| --- | --- |
| `after(ms, fn)` | Runs once after `ms` milliseconds |
| `every(ms, fn)` | Runs every `ms` milliseconds until disposed |

Both return a `Disposable` and are cancelled when their scope is disposed or the configuration is reloaded. Timer exceptions are logged and do not cancel the timer.

## Utilities

| Export | Behavior |
| --- | --- |
| `spawn(argv)` | Start a detached process; see [`configuration.md`](configuration.md) |
| `notify(summary, body)` | Emit a notification request and a `compositor.notify` event |
| `runCommand(name, args?)` | Invoke a registered command and return its result |
| `log(...values)` | Write to the compositor log; values are stringified |
| `reload()` | Rebuild the QuickJS realm and re-evaluate configuration from disk |
| `quit()` | Terminate the compositor |

`notify` does not draw a notification itself; it forwards the request to `compositor.notify` listeners, which typically hand it to a notification daemon.

```js
ura.use((child) => {
  child.on("compositor.notify", ({ summary, body }) => {
    child.spawn(["notify-send", summary, body]);
  });

  child.timer.after(1000, () => child.notify("Ura", "session ready"));
});
```
