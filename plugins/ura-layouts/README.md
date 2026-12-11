# ura/layouts

Window layout manager for Ura: tiling strategies, per-scope window ordering, directional focus, and drag-free rearrangement, all driven from `init.js` through a typed controller handle (and the matching `layout.*` commands for IPC and external tools).

## Install

```sh
ura plugin install "https://github.com/levinion/ura#dev:plugins/ura-layouts"
```

This is a TypeScript plugin: `ura plugin install` compiles it with your `tsc` (install the `typescript` package if missing) and caches the output under `$XDG_DATA_HOME/ura/packages`. `ura plugin upgrade` pulls and recompiles.

## Usage

```ts
import layouts from "ura/layouts";

export default function (ura) {
  const layout = ura.use(layouts, {
    default: "tiling",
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
  ura.registerKeybind("super+return", () => layout.promote());
}
```

`ura.use()` returns the `LayoutsController` (`set`, `next`, `prev`, `toggle`, `current`, `expand`, `shrink`, `focus`, `swap`, `promote`, `cycleColumnWidth`, `centerColumn`). The same operations are registered as `layout.*` commands (`layout.set`, `layout.next`, `layout.prev`, `layout.toggle`, `layout.current`, `layout.expand`, `layout.shrink`, `layout.focus_{left,right,up,down}`, `layout.swap_{left,right,up,down,next,prev}`, `layout.promote`, `layout.cycle_column_width`, `layout.center_column`) for `ura cmd`, bars, and other plugins.

Declarative keybinds: `options.keybinds` maps a `LayoutAction` (`next`, `prev`, `expand`, `shrink`, `promote`, `focus_left`, ..., `swap_*`, `cycle_column_width`, `center_column`) to one chord or an array of chords. They are registered with descriptions, appear in `ura.keybinds()`, and unregister with the plugin scope.

## Built-in strategies

| Name | Behavior |
| --- | --- |
| `columns` (alias `tiling`) | Weighted vertical columns; expand/shrink transfer width fractions |
| `rows` | Horizontal rows; expand/shrink transfer height fractions |
| `master_stack` | First window is the left master; the rest stack right. Expand/shrink adjust the master ratio |
| `halves` | One window full-width; otherwise left half plus a right stack |
| `grid` | Balanced 2D grid, last row stretches |
| `spiral` | Dwindle spiral alternating vertical/horizontal half splits |
| `monocle` | Every tiled window fills the area; directional focus steps through the order list |
| `scrolling` | Niri-style horizontal strip; viewport pans to the focused column, clamped at both edges |
| `floating` | Leaves existing windows alone; newly mapped windows are centered once |

Windows tile in a per-scope order list. `swap` exchanges the focused window with a neighbor (directional or next/previous with wraparound); `promote` moves it to the master slot (again swaps with the second window, dwm `zoom` style). Floating and fullscreen windows are orthogonal built-in states and are skipped by every strategy.

## Options

| Option | Default | Meaning |
| --- | --- | --- |
| `default` | `"tiling"` | Layout used before any explicit switch |
| `order` | `["tiling", "master_stack", "monocle", "floating"]` | Cycle order for next/prev |
| `scope` | `"tag"` | Track the active layout per output tag (`"tag"`) or per output (`"output"`) |
| `inner` | `10` | Gap between windows |
| `outer` | `10` | Gap between the tiling area and the usable area (number or per-edge object) |
| `master_ratio` | `0.55` | Master width fraction, clamped to `[0.2, 0.8]` |
| `resize_step` | `0.05` | Fraction transferred per expand/shrink |
| `min_fraction` | `0.1` | Smallest allowed column fraction |
| `column_width` | `0.5` | Scrolling: fraction of the usable width per column |
| `column_widths` | `[1/3, 0.5, 2/3, 1]` | Scrolling: presets cycled by `cycleColumnWidth` |
| `center_focused` | `false` | Scrolling: keep the focused column centered instead of edge-panning |
| `focus_commands` | `true` | Register the `layout.focus_*` commands |
| `custom` | — | Additional or replacement strategies by name |
| `keybinds` | — | Declarative `LayoutAction` → chord(s) map |

## Custom strategies

Register your own geometry policy without forking:

```ts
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

Strategies receive a `LayoutContext` (`ura`, `output`, `area`, `usable`, `inner`, ordered `windows`, `focused`, `key`, `event`, per-instance `state`, `options`) and return a `Map<windowId, Rect>`. Optional hooks: `resize(ctx, delta)`, `focus(ctx, direction)`, `cycleColumnWidth(ctx)`, `centerColumn(ctx)`, and `focus_tracks_viewport`. See `src/types.ts` in this directory for the full contract.
