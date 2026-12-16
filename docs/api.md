# JavaScript API

Runtime semantics for the JavaScript API: module resolution, scope ownership, events, handles, timers, and lifecycle. Read it when you need more than the signatures.

Exact TypeScript signatures live in [`../src/script/ura.d.ts`](../src/script/ura.d.ts); `ura types` exports the same file into your configuration directory. This page documents behavior that the declarations cannot express.

## Runtime and modules

Configuration runs in an isolated [QuickJS-NG](https://github.com/quickjs-ng/quickjs) realm. Each realm evaluates `init.js` and the discovered extensions as ES modules. Only `"ura"` is built into the binary:

| Specifier | Source |
| --- | --- |
| `"ura"` | Built into the compositor: the root API and its named exports |
| `"ura/layouts"` | Official plugin, resolved through `plugins.json` |
| `"ura/animations"` | Official plugin, resolved through `plugins.json` |

External specifiers resolve through the declared plugins in `<config>/plugins.json`, followed by plain packages under `/usr/share/ura/packages/`. A bare directory in the user package cache is not importable until it is declared.

Relative imports resolve against the importing file, so a configuration can split helpers into local modules:

```js
import { scratchpad } from "./lib/scratchpad.js";
```

Module evaluation is asynchronous. A top-level throw rejects the module promise and is reported with the message and stack, including the failing file, line, and column. `ura reload` reports the same error and keeps the session running.

## UraApi and ExtensionAPI

The `"ura"` module exposes a `UraApi`. The default export of `init.js`, and of every function passed to `ura.use()`, receives an `ExtensionAPI`:

| Interface | Provides |
| --- | --- |
| `UraApi` | `window`, `output`, `tag`, `layer`, `layout`, `animation`, `input`, `cursor`, `env`, `idle`, `spawn`, `shell`, `notify`, `emit`, `quit`, `reload`, `runCommand`, `log`, `use`, `keybinds`, `registerKeybinds`, `registerCommand`, `registerCommands` |
| `ExtensionAPI` | Everything in `UraApi`, plus `on`, `onDispose`, `registerKeybind`, `registerRule`, `registerTransition`, `timer`, and `dispose` |

`ura.layer` is a frozen constants object mirroring the compositor's scene layers (`background`, `bottom`, `normal`, `top`, `floating`, `fullscreen`, `popup`, `overlay`, `lock_screen`), for use anywhere a layer/z-index value is needed — for example `ura.registerRule({ app_id: "menu", z_index: ura.layer.overlay })` or `window.setZIndex(ura.layer.top)`. `ura.shell(command)` spawns `sh -c` with the given command string.

Subscriptions, commands, keybindings, rules, and timers registered through an `ExtensionAPI` belong to that scope. The root `UraApi` has no scope of its own, so `ura.use()` is the way to create one.

```js
// @ts-check

export default function (ura) {
  const workspace = ura.use((child, options) => {
    child.registerKeybind("super+grave", () =>
      child.runCommand("layout.toggle", { name: "monocle" })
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

`ura.use(plugin, options)` creates a child scope, calls `plugin(childApi, options)`, and returns the plugin's return value merged with `Disposable` when the plugin returns an object, otherwise a plain `Disposable`. A plugin that returns a controller object (typed methods such as `layout.next()`) makes those methods directly available to the caller; a plugin-supplied `dispose()` method, if present, is invoked when the scope is disposed.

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
| 8 | Remove transition resolvers registered in the scope |
| 9 | Remove the scope from its parent |

`ura.reload()` and `ura reload` compile every extension and resolve its imports in a throwaway realm first. Only when the whole set is loadable is the live QuickJS realm destroyed: every scope is disposed, the realm is rebuilt from disk, and `init.js` plus discovered extensions are evaluated again. Validation failures leave the running realm untouched, so commands and keybindings keep working while `last_error` reports the cause. Anything held outside the API (files, sockets, child processes) must be released in the plugin's own `dispose()`.

## Tags

Tags are `namespace:index` pairs. `ura.tag` inspects the live tag set, and window and output handles edit it. Tags are always canonicalized: `"1"` becomes `":1"`, `"web"` becomes `"web:1"`, and `"web:2"` stays `"web:2"`.

| Method | Returns |
| --- | --- |
| `ura.tag.parse(value)` | `{ namespace, index, name }`, or `null` for an empty value |
| `ura.tag.format(namespace, index)` | Canonical name; `index` is clamped to at least `1` |
| `ura.tag.all()` | Sorted, deduplicated tags present on outputs and mapped windows |
| `ura.tag.namespaces()` | Sorted namespaces in use, `""` first |
| `ura.tag.byNamespace(namespace)` | Active tags within one namespace |
| `ura.tag.windows(tag)` | Mapped windows that carry the canonical tag |

```js
const tag = ura.tag.parse("web:2"); // { namespace: "web", index: 2, name: "web:2" }
ura.tag.format("web", 2);           // "web:2"
ura.tag.namespaces();               // [ "", "web" ]
ura.tag.windows("1");               // windows on the default tag 1
```

`WindowHandle` tag methods:

| Method | Effect |
| --- | --- |
| `setTags(tags)` | Replace the window tags |
| `addTag(tag)` | Add a canonical tag if it is not present |
| `removeTag(tag)` | Remove a canonical tag; a window is never left without tags |
| `toggleTag(tag)` | Add the tag, or remove it when it is the only remaining mark |

```js
const window = ura.window.focused();
window?.toggleTag("code:1");
window?.addTag("scratch");
window?.removeTag("scratch");
window?.setTags(["1"]);
```

`OutputHandle` tag navigation:

| Method | Effect |
| --- | --- |
| `setTags(tags)` | Replace the selected tag set |
| `toggleTag(tag)` | Add or remove one tag from the selected set |
| `restoreTags()` | Restore the tag set selected before the last change |
| `setNamespace(namespace, index?)` | Select a namespace at `index`, the last index seen, or the lowest active index |
| `setIndex(index)` | Select `index` in the current primary namespace |
| `shiftIndex(delta, options?)` | Shift the primary tag index by `delta`; `options.wrap` wraps into `1..wrap` |
| `nextIndex(options?)` | Step the primary tag index forward by one (sugar over `shiftIndex(1, ...)`) |
| `prevIndex(options?)` | Step the primary tag index backward by one (sugar over `shiftIndex(-1, ...)`) |
| `shiftNamespace(delta)` | Cycle namespaces by `delta` |
| `nextNamespace()` / `prevNamespace()` | Cycle through the namespaces in use |
| `windows()` | Mapped windows visible on the selected tags |

```js
const output = ura.output.focused();
output?.setTags(["1"]);
output?.toggleTag("scratch");
output?.nextIndex();
output?.prevIndex();
output?.restoreTags();
output?.nextNamespace();
```

## Windows

`ura.window` is a snapshot view. Every call reads the current compositor state, and every handle reflects the state at the time the handle was created; re-query `ura.window.get(id)` to refresh.

| Method | Returns |
| --- | --- |
| `all()` | `WindowHandle[]` for every known window |
| `focused()` | The focused `WindowHandle`, or `null` |
| `get(id)` | The handle for `id`, or `null` |
| `atCursor()` | The topmost mapped `WindowHandle` under the cursor, or `null` |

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
| `pid` | `number` | Client process id, or `0` when unavailable |
| `lru` | `number` | Focus-recency stamp (larger means more recently focused) |
| `rotation` | `number` | Current rotation in degrees |
| `border_color` | `string` | Border color, such as `#ff0000` |
| `corner_radius` | `number` | Corner radius in logical pixels (`0` = square corners) |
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
| `setGeometry(rect, options?)` | Move and resize from a `{ x, y, width, height }` rect |
| `rect` (getter) | Current `{ x, y, width, height }` |
| `setOpacity(value, options?)` | Set opacity, optionally animated |
| `setRotation(degrees, options?)` | Set rotation in degrees, optionally animated |
| `setZIndex(z)` | Set the stacking layer |
| `setTags(tags)` | Replace the window tags |
| `addTag(tag)` | Add a tag mark |
| `removeTag(tag)` | Remove a tag mark, never leaving the window untagged |
| `toggleTag(tag)` | Add or remove a tag mark |
| `setIndex(index, options?)` | Move the window to `index` in its primary tag's namespace; `options.follow` also selects it on the window's output |
| `shiftIndex(delta, options?)` | Shift the window's primary tag index by `delta` (`options.wrap`, `options.follow` as above) |
| `nextIndex(options?)` / `prevIndex(options?)` | Step the window's tag index by one (sugar over `shiftIndex`) |
| `setFloating(flag)` / `toggleFloating()` | Set floating state / toggle floating |
| `setFullscreen(flag)` / `toggleFullscreen()` | Set fullscreen state / toggle fullscreen |
| `setBorderColor(color)` | Set the border color |
| `setCornerRadius(radius)` | Set the corner radius in logical pixels; corners are anti-aliased by the renderer, and fullscreen windows always render square |
| `center(options?)` | Center in the output usable area |
| `beginMove()` | Start an interactive move grab with the held pointer button |
| `beginResize()` | Start an interactive resize grab with the held pointer button |

Handles are plain objects, not live references. A window closed by the client still yields a handle until the next snapshot, so guard with `mapped` when the distinction matters.

```js
for (const win of ura.window.all()) {
  if (!win.mapped || win.floating) continue;
  win.setOpacity(0.9);
}
```

Window rules (`ura.registerRule(rule)`, or an array of rules removed by one `Disposable`) apply at `window.pre_map` when `app_id`/`title`/`output` patterns match (strings or RegExps). Rules may set `tags`, `floating`, `fullscreen`, `opacity`, `border_color`, and `corner_radius`. Rules using `width`, `height`, `center`, `z_index`, or `focus` are applied by the JS runtime on `window.pre_map`: `width`/`height` are pixels when greater than 1, or fractions in `(0, 1]` of the output's usable dimension; `center` centers the result in the usable area (clamped inside it), `z_index` sets the stacking layer, and `focus: true` focuses the window. Rule geometry is re-asserted on `window.map` because clients can override it with their initial commit size.

## Outputs

`ura.output` mirrors the window API:

| Method | Returns |
| --- | --- |
| `all()` | `OutputHandle[]` |
| `focused()` | The focused `OutputHandle`, or `null` |
| `get(id)` | The handle for `id`, or `null` |
| `byName(name)` | The handle for the connector `name`, or `null` |
| `setDefaultTags(tags)` | Set default tags for newly created outputs (`string[]` or a single string) |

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
| `dpms` | `boolean` | Whether the output is powered on |
| `tags` | `string[]` | Selected tags |

`OutputHandle.usable` returns the usable area as a rect (`{ x, y, width, height }`), mirroring the `usable_x`/`usable_y`/`usable_width`/`usable_height` fields.

`OutputHandle.setDpms(enabled)` powers the output on or off. `OutputHandle.setTags(tags)` replaces the output's selected tags. The handle also exposes `toggleTag`, `restoreTags`, `setNamespace`, `setIndex`, `shiftIndex`, `nextIndex`, `prevIndex`, `shiftNamespace`, `nextNamespace`, `prevNamespace`, and `windows`; see [Tags](#tags).

A practical use of the usable area is centering a floating window without overlapping bars:

```js
ura.output.focused()?.setTags(["1"]);
ura.output.focused()?.setTags(["web:2"]);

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

## Layouts

`ura.layout` is the built-in layout engine. Strategy packs (such as the official `ura/layouts` plugin) only supply tiling algorithms; orchestration lives here, so the layout commands work before any plugin loads, and directional focus works geometrically even with no strategy registered.

| Method | Meaning |
| --- | --- |
| `register(strategy, cfg?)` | Register or replace a strategy; returns a `Disposable` |
| `configure(options)` | Engine options (`default`, `order`, `scope`, `inner`, `outer`, `resize_step`, `min_fraction`, `focus_commands`, `apply`, `custom`, `keybinds`, per-layout blocks) |
| `list()` | All registered layout names |
| `set(name)` / `next()` / `prev()` / `shift(delta)` / `toggle(name)` | Switch layouts (`next`/`prev`/`shift` cycle `order`) |
| `current()` | `{ layout, scope }` for the focused output |
| `retile(output?)` | Re-run the active strategy (no-op without one) |
| `focus(direction)` | Strategy focus hook, else geometric nearest neighbor |
| `swap(target)` | Swap with the next/prev or directional neighbor in the global window order |
| `dispatch(action, args?)` | Invoke a named action on the active strategy |
| `define(strategy)` | Identity helper for typed custom strategies |

Strategies receive a `LayoutContext` with the ordered visible windows plus `swap(idA, idB)` / `moveBefore(id, targetId)` order helpers, and implement `arrange(ctx)` plus optional `focus`, `focus_tracks_viewport`, and `actions` (with `action_descriptions`). Universal `layout.*` commands (`set`, `list`, `next`, `prev`, `toggle`, `current`, `focus_*`, `swap_*`, `dispatch`) are always registered; `layout.<action>` commands appear dynamically only while the active strategy provides that action. Window order is a single global list: hiding a window (floating, fullscreen, other tags) never loses its slot.

## Animations and transitions

`ura.animation` is the built-in animation engine: `easings` (curves and `cubicBezier`/`spring` constructors), `registerStyle(name, style)` returning a `Disposable`, `listStyles()`, `configure(options)` (`enabled`, `slowdown`, `duration`, `easing`, `window_open`, `window_move`, `window_close`, `styles`, `keybinds.toggle`), `isEnabled()` / `setEnabled(flag)` / `setSlowdown(factor)`, and `defineStyle(style)`. Animations are disabled until configured or enabled. The engine registers `animation.status` / `animation.toggle` / `animation.enable` / `animation.disable` / `animation.list_styles` commands. Tag switches never replay open/close animations.

`AnimationOptions` is accepted by `move`, `resize`, `setGeometry`, `setOpacity`, and plugins that drive geometry:

| Field | Type | Default | Meaning |
| --- | --- | --- | --- |
| `duration` | `number` | `0` | Animation length in milliseconds |
| `easing` | `EasingSpec` | `"linear"` | Curve applied over the duration |
| `from` | `Rect` | none | Start geometry; the transition begins from this rect |
| `from_opacity` | `number` | none | Snap the starting opacity before the transition |
| `opacity` | `number` | none | Target opacity |
| `rotation` | `number` | none | Target rotation in degrees around the window center |

`Rect` is `{ x, y, width, height }` in logical pixels.

`EasingSpec` accepts four forms:

| Form | Example | Behavior |
| --- | --- | --- |
| `"linear"` | `"linear"` | No easing |
| Cubic Bézier tuple | `[0.33, 1, 0.68, 1]` | Evaluated as a cubic Bézier |
| Sample array | `[0, 0.4, 0.8, 1]` | Resampled to the animation timeline |
| Function | `(t) => t * t` | Sampled at 65 points over `[0, 1]` |

Function and array inputs are normalized in JavaScript to finite numbers. If a curve produces `NaN`, `Infinity`, or a non-numeric value, the compositor falls back to linear instead of failing, and the window operation still completes. The same applies to `from` and the opacity and rotation fields: non-finite values are ignored.

### Scoped transition resolvers

`ExtensionAPI.registerTransition(resolver)` supplies default options for calls that omit them:

```js
const transition = ura.registerTransition((context) => {
  if (context.kind === "geometry")
    return { duration: 200, easing: "linear", from: context.to };
  return null;
});

ura.window.focused()?.setGeometry(100, 80, 1200, 800);
transition.dispose();
```

`TransitionContext` is `{ window, to, kind }`, where `kind` is `"geometry"`, `"move"`, or `"resize"`. The resolver returns `AnimationOptions`, `null`, or `undefined`. Resolvers are scoped and evaluated last-registered first; `null` or `undefined` passes the request to the next resolver. Options passed explicitly to `move`, `resize`, or `setGeometry` always win over resolvers.

Disposing the returned handle, or disposing the scope that registered it, removes the resolver. The `ura/animations` plugin uses this hook for `window_open`, `window_move`, and `window_close`, so layout plugins never duplicate animation configuration.

## Events

`ura.on(event, handler, options?)` subscribes and returns a `Disposable`. With `{ once: true }` the subscription is removed before the handler runs. Event names accept an exact name or `"*"` to receive every event. Passing an array of event names subscribes to all of them with a single `Disposable`. Handlers are called as `handler(data, eventName)`.

`window.*` event payloads carry the affected handle as `data.window`, and `output.*` payloads as `data.output` (`null` when the window/output is already gone); the original `id` and other fields are unchanged.

`ura.onDispose(fn)` registers a cleanup callback on the current scope. It runs when the scope is disposed (including `ura.reload()`), throwing callbacks are caught and logged like other disposables, and the returned `Disposable` unregisters the callback early. Plugins returned from `ura.use()` may return a controller object, a `Disposable`, or nothing.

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
| `window.request_maximize` | `{ id, maximized? }` | A client or foreign-toplevel client requests maximize |
| `window.floating` | `{ id, floating }` | The window floating state changed |
| `window.fullscreen` | `{ id, fullscreen }` | The window committed fullscreen state changed |
| `window.request_minimize` | `{ id, minimized }` | A foreign-toplevel client requests minimize |
| `output.add` | `{ id }` | An output is created and enabled |
| `output.resume` | `{ id }` | A stored output configuration is restored |
| `output.tags` | `{ id, from, to }` | The output tags changed |
| `output.usable_geometry` | `{ id }` | The usable area changed |
| `seat.input_add` | `{ name }` | An input device is added |
| `seat.key` | `{ id, state }` | A key is pressed or released |
| `seat.mouse_button` | `{ id, state }` | A pointer button is pressed or released |
| `seat.mouse_axis` | `{ id }` | A pointer axis event occurs |
| `seat.swipe_begin` | `{ fingers }` | A pointer swipe gesture begins on the touchpad |
| `seat.swipe_update` | `{ fingers, dx, dy }` | A pointer swipe gesture moves |
| `seat.swipe_end` | `{ cancelled }` | A pointer swipe gesture ends or is cancelled |
| `window.drag_start` | `{ id, kind, x, y }` | An interactive move/resize grab starts (`kind` is `"move"` or `"resize"`) |
| `window.drag_end` | `{ id, kind, x, y }` | The grab ends (button release, or the window unmapped/closed mid-drag) |
| `session.lock` | `null` | The session is locked |
| `session.unlock` | `null` | The session is unlocked |
| `idle.timeout` | `{ name, timeout }` | A named idle timeout fires |
| `idle.resume` | `{ idle }` | Idle state ends |
| `cursor.move` | `{ x, y, dx, dy }` | The cursor moved |
| `compositor.notify` | `{ summary, body }` | `ura.notify()` was called |
| `compositor.ready` | `null` | Startup is complete: backend, script engine, and IPC socket are live |
| `compositor.shutdown` | `null` | The compositor is shutting down, before the script engine is destroyed |

Handler exceptions are caught and logged; they do not interrupt the compositor or the remaining handlers.

```js
const subscription = ura.on("window.map", (event) => {
  ura.log(`mapped ${event.id}`);
});

ura.on("compositor.ready", () => {
  ura.spawn(["kanshi"]);
});

ura.on("output.add", (event) => {
  ura.log(`output ${event.id} added`);
}, { once: true });

subscription.dispose();
```

### Custom events

`ura.emit(event, data?)` dispatches an event to the listeners of the current realm. The payload is passed through unchanged; an omitted payload arrives as `null`. Exact-name and `"*"` listeners both receive it, and handler exceptions are caught and logged exactly like compositor events.

```js
ura.emit("scratchpad.toggled", { visible: true });

ura.on("scratchpad.toggled", ({ visible }) => {
  ura.log(`scratchpad ${visible ? "shown" : "hidden"}`);
});
```

Custom events stay inside the JavaScript realm: they are not sent over IPC and do not appear in `ura watch`.

## Keybindings

`ura.registerKeybind(combo, handler, options?)` registers one chord or several. Chords are `modifier+...+key`; modifiers accept `super` / `mod4` / `logo`, `alt` / `mod1`, `ctrl` / `control`, `shift`, `caps`, `mod2`, `mod3`, and `mod5`. Keys are XKB keysym names with the aliases `enter`, `esc`, `bs` / `backspace`, `del`, `pgup` / `pageup`, and `pgdn` / `pagedown`. Pointer and wheel keys are `mouse_left`, `mouse_right`, `mouse_middle`, `mouse_side`, `mouse_extra`, `wheel_up`, `wheel_down`, `wheel_left`, and `wheel_right`.

`ura.registerKeybinds(bindings, options?)` registers a whole map of chords to handlers in one call; keys may list several chords separated by commas (whitespace trimmed, empties skipped). It returns one `Disposable` covering the batch.

`ura.registerCommand(name, handler)` registers a command directly from a handler function, or `ura.registerCommand(name, { description?, handler })` with a description. `ura.registerCommands(map)` registers a whole map of names to handlers or specs in one call and returns a single `Disposable` that unregisters every entry. Commands registered this way are invoked with `ura cmd <name>` and listed with `ura cmd --list`.

Invalid chords throw at registration time with the chord name in the message.

| Option | Effect |
| --- | --- |
| `repeat` | Re-triggers while held at the keyboard repeat rate and delay |
| `locked` | Fires while the session is locked |
| `release` | Fires on release instead of press |
| `description` | Human-readable label shown by `ura.keybinds()` in hotkey listings |

`ura.keybinds()` (also the named `keybinds` export, and available on every `ExtensionAPI`) returns a fresh array of `{ combo, description, repeat, locked, release }` for all currently registered keybinds across every scope, so launchers and bars can build cheat sheets from it. Array registrations produce one entry per chord. Entries disappear when their registration `Disposable` or owning scope is disposed.

## Input, cursor, environment, and idle

| API | Effect |
| --- | --- |
| `input.setKeyboard(config)` | Keyboard repeat rate/delay and XKB layout/variant/options, applied live and to new keyboards |
| `input.setPointer(config)` | Pointer accel speed/profile and natural scroll |
| `input.setTouchpad(config)` | Touchpad tap-to-click, natural scroll, disable-while-typing, and accel speed |
| `input.setFocus(config)` | Pointer focus: `follow_mouse`, `unfocus_on_leave`, and hover `delay` in milliseconds |
| `cursor.pos()` | Current cursor position `{ x, y }` |
| `cursor.setTheme(name, size)` | XCursor theme and size |
| `cursor.setVisible(visible)` | Show or hide the cursor |
| `cursor.isVisible()` | Whether the cursor is currently visible |
| `cursor.setShape(name)` | Cursor shape, such as `pointer` or `crosshair` |
| `env.get(name)` | Environment value or `null` |
| `env.set(name, value)` | Set one variable |
| `env.set(entries)` | Set several variables from an object |
| `env.unset(name)` | Remove a variable |
| `idle.setInhibitor(enabled)` | Inhibit or allow idle timeouts |
| `idle.notifyActivity()` | Reset the idle clock |
| `idle.isIdle()` | Whether the idle state is currently active |
| `idle.addTimeout(name, seconds, onIdle?, onResume?)` | Register a named idle stage; returns a `Disposable` that removes it |
| `idle.removeTimeout(name)` | Remove a named idle stage registered in this scope |
| `idle.clearTimeouts()` | Remove idle stages (all stages from the root API, this scope's stages from an `ExtensionAPI`) |

Named idle stages fire the `idle.timeout` event with `{ name, timeout }` after `seconds` of inactivity. The stage's `onIdle({ name, timeout })` runs then; when activity resumes, `onResume({ idle })` runs only for stages that actually fired. Re-adding an existing name replaces its callbacks. Disposing the returned `Disposable` or the owning scope removes the stage, so `ura reload` never leaks idle timeouts.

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
| `shell(command)` | Run a command through `sh -c` using the detached spawn path |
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
