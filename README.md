# Ura

<img src="assets/icon.png" style="width:30%">

**Ura** is a brand-new Wayland compositor built on **wlroots**, written in **C++**, and uses an isolated **QuickJS-NG (JavaScript)** runtime as its configuration system.

The strength of Ura lies in its high customizability. A scoped event and command
API exposes the window manager’s workflows to JavaScript extensions.

JavaScript and TypeScript are supported by most editors and language servers. `ura init` writes `ura.d.ts` and `jsconfig.json` next to `init.js`, enabling completion, type checking, and inline documentation for the full configuration API.

<img src="assets/show.png" style="width:100%">

<img src="assets/show.webp" style="width:100%">

## Installation

### Build

Runtime dependencies include:

- wlroots 0.20
- libinput, GBM, libdrm and pixman
- [Vulkan](https://www.vulkan.org/)
- [EnTT](https://github.com/skypjack/entt)
- [Glaze](https://github.com/stephenberry/glaze)
- [Lyra](https://github.com/bfgroup/Lyra)
- [QuickJS-NG](https://github.com/quickjs-ng/quickjs)

Build dependencies include:

- [CMake](https://cmake.org/) 3.25 or newer
- Ninja
- pkgconf
- `wayland-scanner` and `wayland-protocols`
- make (optional wrapper)

Hierro, QuickJS-NG, and Lyra are managed with
[CPM.cmake](https://github.com/cpm-cmake/CPM.cmake) and fetched automatically.
Set `CPM_SOURCE_CACHE` to share downloaded sources between build trees, or use
`nix develop` with the provided `flake.nix` for a complete toolchain.

Precompiled SPIR-V shaders are checked in, so `slangc` is only required when
regenerating them with `-DURA_COMPILE_SHADERS=ON`.

```shell
git clone https://github.com/levinion/ura.git
cd ura
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
```

Or use the Makefile wrapper:

```shell
make build
```

CMake automatically tracks source files through `CONFIGURE_DEPENDS`, so a
normal rebuild is enough after adding or removing a `.cpp` file.

Run the C++ and tool tests with:

```shell
ctest --test-dir build --output-on-failure
```

or:

```shell
make test
```

Install with:

```shell
sudo cmake --install build
```

or:

```shell
sudo make install
```

### Nix

```shell
nix develop
cmake -B build -G Ninja
cmake --build build
```

### AUR

```shell
paru/yay -S ura-git
```

## Renderer backend

Ura uses the [Hierro](https://github.com/levinion/hierro) Vulkan renderer
through a native `wlr_renderer` implementation in
[`src/render`](src/render). The compositor owns output frame planning and damage tracking; Hierro handles Vulkan resources,
render passes, buffer import and explicit timeline synchronization.

The renderer integration and frame planner tests can be run directly:

```shell
ctest --test-dir build -R 'ura-(hierro|frame)-renderer' --output-on-failure
```

Direct scanout is enabled for eligible fullscreen, full-output layer and lock
surfaces. If a frame does not satisfy the scanout constraints, it falls back to
GPU composition automatically.

## Configuration

Ura loads JavaScript configuration from `$XDG_CONFIG_HOME/ura/init.js` (or
`$HOME/.config/ura/init.js`), falling back to `/etc/ura/init.js`. Run
`ura init` to create `init.js`, `ura.d.ts`, and `jsconfig.json` in one step.
`ura types` refreshes the embedded type declarations.

Compositor control and inspection are built into the `ura` binary: `ura status`,
`ura cmd`, `ura eval`, `ura watch`, `ura plugin ...`, and shell completions
through `ura completions <zsh|bash|fish>`. IPC uses a Unix-domain socket with
newline-delimited JSON and is configured through `--socket` or `URA_SOCKET`.

The default terminal is [foot](https://codeberg.org/dnkl/foot), which can be launched using the `super+t` shortcut. However, make sure that `foot` is installed before starting Ura, or change it to another terminal of your choice.

### Keybindings

Pass a single chord or an array of chords. Modifiers and the key are joined by
`+`; the last token is the key and all preceding tokens are modifiers:

```js
export default function (ura) {
  ura.registerKeybind("super+t", () => ura.spawn(["foot"]));
  ura.registerKeybind(["super+q", "super+shift+q"], () => {
    ura.window.focused()?.close();
  });
  ura.registerKeybind("super+shift+r", () => ura.reload());
}
```

Every registration returns a `Disposable`:

```js
const keybind = ura.registerKeybind("super+space", () => {
  const window = ura.window.focused();
  if (window) window.setFloating(!window.floating);
});

keybind.dispose();
```

### Built-in modules

Ura embeds two dependency-free modules in the compositor binary:

```js
import animations, { easings } from "ura/animations";
import tiling from "ura/layouts";

export default function (ura) {
  ura.use(tiling, {
    inner: 10,
    outer: 10,
    animation: { duration: 200, easing: easings.easeOutCubic },
  });
  ura.use(animations, {
    duration: 200,
    easing: easings.easeOutCubic,
  });
}
```

`ura/layouts` also exports `monocle` and `floating` alternatives. The generated
`jsconfig.json` maps both built-in modules and installed packages so editors can
resolve every import.

### Window rules and commands

Rules are matched before JavaScript event handlers run:

```js
ura.registerRule({ app_id: "mpv", floating: true });
ura.registerRule({ app_id: "pavucontrol", tags: ["scratch"] });

ura.registerCommand("window.close-focused", {
  description: "Close the focused window",
  handler: () => ura.window.focused()?.close(),
});
```

Run commands from a shell with `ura cmd window.close-focused`.

### Events

Subscribe to compositor events with `on` or `once`. Both return a `Disposable`:

```js
const subscription = ura.on("window.open", (event) => {
  ura.log(`window opened: ${event.id}`);
});

subscription.dispose();
```

Event names and payloads are documented in `ura.d.ts`, including
`window.open`, `window.focus`, `window.tags`, `output.add`, `seat.key`,
`session.lock`, `idle.timeout`, and `cursor.move`.

### Window animation

`move`, `resize`, `setGeometry`, and `setOpacity` accept an optional duration
and easing. Easing can be `"linear"`, a cubic Bézier tuple, a sampled array, or
a function sampled to 65 points:

```js
const window = ura.window.focused();
window?.setGeometry(100, 80, 1200, 800, {
  duration: 220,
  easing: (t) => t * t * (3 - 2 * t),
});
window?.setZIndex(10);
```

### Scoped extensions

`ura.use` attaches a child scope to the current extension and returns a
`Disposable`. Disposing the handle removes its listeners, commands,
keybindings, rules, timers, nested scopes, and any `Disposable` returned by the
plugin:

```js
const scratchpad = ura.use((child) => {
  child.registerKeybind("super+s", () => {
    child.spawn(["foot", "--app-id=scratch"]);
  });
  child.registerRule({
    app_id: "scratch",
    floating: true,
    tags: ["scratch"],
  });
});

scratchpad.dispose();
```

More configuration examples are available at: [my dotfiles](https://github.com/levinion/dotfiles/tree/main/linux/user/ura/.config/ura)

## Dev

```shell
nix develop
cmake -B build -G Ninja
cmake --build build
```

## License

This project is licensed under the terms of the [GPLv3](/LICENSE).
