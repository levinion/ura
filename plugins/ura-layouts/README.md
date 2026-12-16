# ura/layouts

Window layout manager for Ura: tiling strategies, per-scope window ordering, directional focus, and drag-free rearrangement, all driven from `init.js` through a typed controller handle (and the matching `layout.*` commands for IPC and external tools).

## Install

```sh
ura plugin install "https://github.com/levinion/ura#main:plugins/ura-layouts"
```

Plain ES module JavaScript with no build step: `ura plugin install` clones it as-is into `$XDG_DATA_HOME/ura/packages`, and `ura plugin upgrade` pulls new versions. Type declarations live in `index.d.ts`.

## Usage

```js
import layouts from "ura/layouts";

export default function (ura) {
  const layout = ura.use(layouts, {
    default: "columns",
    inner: 10,
    outer: 10,
    keybinds: {
      next: "super+space",
      focus_left: ["super+h", "super+left"],
      promote: "super+enter",
    },
  });

  ura.registerKeybind("super+m", () => layout.toggle("monocle"));
  ura.registerKeybind("super+h", () => layout.focus("left"));
  ura.registerKeybind("super+shift+h", () => layout.swap("left"));
  ura.registerKeybind("super+return", () => layout.dispatch("promote"));
}
```

This pack is a pure strategy collection: `ura.use()` registers every built-in layout with the runtime layout engine and returns `ura.layout` (`register`, `configure`, `list`, `set`, `next`, `prev`, `shift`, `toggle`, `current`, `retile`, `focus`, `swap`, `dispatch`, `define`). The universal operations are registered as `layout.*` commands (`layout.set`, `layout.list`, `layout.next`, `layout.prev`, `layout.toggle`, `layout.current`, `layout.focus_{left,right,up,down}`, `layout.swap_{left,right,up,down,next,prev}`, `layout.dispatch`) for `ura cmd`, bars, and other plugins; strategy-specific actions (`layout.expand`, `layout.shrink`, `layout.promote`, `layout.cycle_column_width`, `layout.center_column`) are registered dynamically by the engine only while a strategy that supports them is active. `dispatch(action, args?)` invokes a named action on the active layout's strategy; `register(strategy, config?)` adds or replaces a strategy at runtime and returns a disposable.

Declarative keybinds: the global `options.keybinds` maps a `LayoutAction` (`next`, `prev`, `expand`, `shrink`, `promote`, `focus_left`, ..., `swap_*`, `cycle_column_width`, `center_column`) to one chord or an array of chords. Each layout's own config block may also carry `keybinds` mapping action names (a strategy action such as scrolling's `cycle_column_width`, or a global action such as `promote`) to chords; those fire only while that layout is active on the focused output, so different layouts can reuse the same chord. One registration per unique chord covers every layout binding it, with all mappings listed in its `ura.keybinds()` description. All keybinds register with descriptions, appear in `ura.keybinds()`, and unregister with the plugin scope.

## Built-in strategies

| Name | Behavior |
| --- | --- |
| `columns` | Weighted vertical columns; expand/shrink transfer width fractions |
| `rows` | Horizontal rows; expand/shrink transfer height fractions |
| `master_stack` | First window is the left master; the rest stack right. Expand/shrink adjust the master ratio |
| `halves` | One window full-width; otherwise left half plus a right stack |
| `grid` | Balanced 2D grid, last row stretches |
| `spiral` | Dwindle spiral alternating vertical/horizontal half splits |
| `monocle` | Every tiled window fills the area; directional focus steps through the order list |
| `scrolling` | Niri-style horizontal strip; viewport pans to the focused column, clamped at both edges |

Windows tile in a per-scope order list. `swap` exchanges the focused window with a neighbor (directional or next/previous with wraparound); `promote` moves it to the master slot (again swaps with the second window, dwm `zoom` style). Floating and fullscreen windows are orthogonal built-in states and are skipped by every strategy.

## Options

| Option | Default | Meaning |
| --- | --- | --- |
| `default` | `"columns"` | Layout used before any explicit switch |
| `order` | `["columns", "master_stack", "monocle"]` | Cycle order for next/prev |
| `scope` | `"tag"` | Track the active layout per output tag (`"tag"`) or per output (`"output"`) |
| `inner` | `10` | Gap between windows |
| `outer` | `10` | Gap between the tiling area and the usable area (number or per-edge object) |
| `master_stack` | `{ ratio: 0.55, keybinds? }` | Per-layout block: master width fraction (clamped to `[0.2, 0.8]`) and its keybinds |
| `resize_step` | `0.05` | Fraction transferred per expand/shrink |
| `min_fraction` | `0.1` | Smallest allowed column fraction |
| `focus_commands` | `true` | Register the `layout.focus_*` commands |
| `scrolling` | `{ column_width: 0.5, column_widths: [1/3, 0.5, 2/3, 1], center_focused: false, keybinds? }` | Per-layout block for scrolling |
| `columns` / `layouts.<name>` | `{ keybinds?, ... }` | Per-layout blocks for other built-in or custom layouts |
| `custom` | — | Additional or replacement strategies by name |
| `keybinds` | — | Declarative `LayoutAction` → chord(s) map |

## Custom strategies

Register your own geometry policy without forking:

```js
import layouts from "ura/layouts";

export default function (ura) {
  ura.use(layouts, {
    custom: {
      diagonal: {
        name: "diagonal",
        arrange(ctx) {
          const rects = new Map();
          ctx.windows.forEach((window, index) => {
            rects.set(window.id, {
              x: ctx.area.x + index * 40,
              y: ctx.area.y + index * 40,
              width: 320,
              height: 240,
            });
          });
          return rects;
        },
      },
    },
  });
}
```

Arrange entries may also be `{ rect, animation }` to control that window's transition individually, and the `apply(window, rect, ctx, animation)` option intercepts every geometry application instead of calling `window.setGeometry(...)` directly (`ctx.layout` names the active layout) — for example to route tiles through your own animation system:

```js
ura.use(layouts, {
  apply(window, rect, ctx, animation) {
    window.setGeometry(rect, animation ?? { duration: 120 });
  },
});
```

Strategies receive a `LayoutContext` (`ura`, `output`, `area`, `usable`, `inner`, ordered `windows`, `focused`, `key`, merged per-layout `config`, per-instance `state`, global `options`, plus `swap(idA, idB)` / `moveBefore(id, targetId)` order helpers) and return a `Map<windowId, Rect>`. Optional hooks: `focus(ctx, direction)`, `focus_tracks_viewport`, and an `actions` map of named handlers (with optional `action_descriptions`) invoked through `layout.dispatch` / `ura.layout.dispatch(action, args?)` and auto-registered as `layout.<action>` commands while the strategy is active. Wrap a strategy in the typed `defineLayout` helper for config inference, and register it at runtime with `ura.layout.register(strategy, config?)`. See the `ura` module types (`LayoutStrategy`, `LayoutContext`) for the full contract.
