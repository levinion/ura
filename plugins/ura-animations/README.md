# ura/animations

Transition animations for Ura: open/move/close window animations driven through `ura.registerTransition()`, so any layout (including custom ones) gets consistent motion without duplicating animation configuration.

## Install

```sh
ura plugin install "https://github.com/levinion/ura#main:plugins/ura-animations"
```

Plain ES module JavaScript with no build step: `ura plugin install` clones it as-is into `$XDG_DATA_HOME/ura/packages`, and `ura plugin upgrade` pulls new versions. Type declarations live in `index.d.ts`.

## Usage

```js
import animations from "ura/animations";

export default function (ura) {
  const anim = ura.use(animations, {
    duration: 200,
    easing: ura.animation.easings.easeOutCubic,
    window_open: { style: "popin", scale: 0.88 },
    window_close: { style: "fade" },
  });

  ura.registerKeybind("super+shift+a", () => anim.setEnabled(!anim.isEnabled()));
}
```

`ura.use()` returns `ura.animation` (`easings`, `registerStyle(name, style)`, `listStyles()`, `configure(options)`, `isEnabled()`, `setEnabled(flag)`, `setSlowdown(factor)`, `defineStyle(style)`), and the engine registers `animation.status` / `animation.toggle` / `animation.enable` / `animation.disable` / `animation.list_styles` commands. A declarative toggle chord can be bound with `keybinds: { toggle: "super+shift+a" }` (registered with the description "Toggle animations"). The first geometry of a new window receives the open transition, later geometry the move transition, and `window.pre_unmap` runs the close transition — regardless of whether `ura.use(animations)` runs before or after the layouts plugin. Open animations fire at most once per newly mapped window.

## Built-in styles

| Style | Behavior |
| --- | --- |
| `popin` | Starts scaled around the target center by `scale` (default `0.88`), optional `fade` and `rotation` |
| `slide` | Starts shifted from the target by `direction` (`bottom` default, `top`, `left`, `right`) and `distance` pixels (default `48`), optional `fade` |
| `fade` | Starts at the target geometry with opacity 0 |
| `none` | No animation; the window settles on its target immediately |

## Options

| Option | Default | Meaning |
| --- | --- | --- |
| `enabled` | `true` | Master switch |
| `duration` | `200` | Default transition duration in milliseconds |
| `slowdown` | `1` | Duration multiplier (values above 1 slow animations down) |
| `easing` | `ura.animation.easings.easeOutCubic` | Default easing curve |
| `window_open` | `{ style: "popin", scale: 0.88, fade: true }` | Open transition: `style`, `duration`, `easing`, `scale`, `fade`, `direction`, `distance`, `rotation` (or `false` to disable) |
| `window_move` | `{}` | Move/resize transition overrides (same fields) |
| `window_close` | `{ style: "fade", fade: true }` | Close transition (same fields) |
| `styles` | — | Custom transition styles by name |
| `keybinds` | — | `{ toggle?: chord \| chord[] }` — declarative toggle chord(s) |

## Easings

`ura.animation.easings` provides presets (`linear`, `easeInQuad`, `easeOutQuad`, `easeInOutQuad`, `easeInCubic`, `easeOutCubic`, `easeInOutCubic`, `easeOutExpo`, `easeInOutSine`) and two constructors: `cubicBezier(x1, y1, x2, y2)` and `spring({ stiffness, damping })`. Any 4-number array is also accepted as a cubic bezier.

## Custom styles

Register a style by name in `options.styles`, pass a strategy object directly as `window_open.style` / `window_close.style`, wrap it in the typed `defineStyle` helper, or register it at runtime with `ura.animation.registerStyle(name, style)`. A style implements `open(to, settings, base)` and `close(from, settings, base)` returning animation options; for `close`, the returned `from` field carries the destination rect:

```js
import animations from "ura/animations";

export default function (ura) {
  ura.use(animations, {
    styles: {
      zip: {
        open(to, settings, base) {
          return { ...base, from: { ...to, width: 10 } };
        },
        close(from, settings, base) {
          return { ...base, from: { ...from, width: 10 } };
        },
      },
    },
    window_open: { style: "zip" },
  });
}
```

Each of `window_open`, `window_move`, and `window_close` may also be a resolver function receiving a typed context (`{ window, to, base }`, `{ window, from, to, kind, base }`, and `{ window, from, base }` respectively) and returning animation options (or `null`/`undefined` to fall through to the default handling). Style strategies receive the `window` as a fourth argument to `open`/`close`, and may implement `move(ctx)` for move/resize transitions when selected via `window_move.style`.

See the `ura` module types (`AnimationStyle`, `WindowTransitionConfig`, `AnimationConfigureOptions`) for the full contracts.
