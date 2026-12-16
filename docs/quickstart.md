# Quickstart

Install Ura, create a configuration, add the official plugins, start a session, and connect the external tools that make a desktop. Aimed at first-time users on a Linux machine with a TTY or a display manager.

## 1. Install Ura

### Arch Linux (AUR)

```sh
paru -S ura        # build from source (stable release)
paru -S ura-bin    # prebuilt binary (stable release)
paru -S ura-git    # build from the latest main
```

`yay` accepts the same package names.

### Build from source

Runtime dependencies:

| Dependency | Purpose |
| --- | --- |
| wlroots 0.20 | Backend, protocols, seat, and output management |
| wayland-server | Wayland server library |
| libxkbcommon | Keymap handling and keybind parsing |
| libinput | Input devices |
| GBM, libdrm, pixman | Buffer allocation, DRM, and region math |
| Vulkan, spdlog | Hierro renderer |

Build dependencies:

| Dependency | Notes |
| --- | --- |
| CMake 3.25 or newer | Configure and install |
| Ninja | Generator used by the Makefile wrapper |
| pkgconf | `pkg-config` lookups for wlroots and friends |
| glm | Hierro renderer math library (header-only) |
| `glaze` | Header-only JSON library (`glaze/glaze.hpp`) |
| `wayland-scanner` | Generates protocol glue |
| `wayland-protocols` | Protocol XML |
| `wlr-protocols` | Protocol XML; fetched automatically via CPM if not installed on the system |

Hierro, QuickJS-NG, Lyra, and EnTT are obtained through [CPM.cmake](https://github.com/cpm-cmake/CPM.cmake). Set `CPM_SOURCE_CACHE` to reuse downloaded sources across build trees.

```sh
git clone https://github.com/levinion/ura.git
cd ura
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
sudo cmake --install build
```

Verify the build with the test suite:

```sh
ctest --test-dir build --output-on-failure
```

The `Makefile` provides the same flow: `make build`, `make test`, `make install`.

### Nix

The flake provides every dependency, including clang and lld:

```sh
nix develop
cmake -B build -G Ninja
cmake --build build
```

## 2. Initialize configuration

```sh
ura init
```

This writes three files to `$XDG_CONFIG_HOME/ura` (or `~/.config/ura`):

| File | Purpose |
| --- | --- |
| `init.js` | Configuration entry point |
| `ura.d.ts` | TypeScript declarations for the core `"ura"` module |
| `jsconfig.json` | Maps `"ura"` and every declared plugin to its declarations |

The default `init.js` runs without any plugin. Install the official plugins to get tiling and transitions:

```sh
ura plugin install "https://github.com/levinion/ura#main:plugins/ura-layouts"
ura plugin install "https://github.com/levinion/ura#main:plugins/ura-animations"
```

Both commands share one repository cache. The first clone lands in `$XDG_DATA_HOME/ura/packages/repos/ura`; the second reuses it. Both plugins are declared in `<config>/ura/plugins.json`, which is the single source of truth for installed plugins. On a new machine, `ura plugin install` with no argument clones every declared plugin again. Both official plugins are plain ES modules, so installing them needs no build step or extra toolchain. After installing, uncomment the plugin section in `init.js` (the commented imports at the top and the `ura.use(...)` block inside the configuration function) and reload with `super+shift+r` to enable tiling and transitions.

`ura init --force` overwrites an existing `init.js`. `ura types` refreshes the declarations and the path mapping, which is useful after installing or removing plugins.

`init.js` starts with `// @ts-check`, so editors with a TypeScript language server complete the API and flag type errors. Use any editor that understands `jsconfig.json`; no extra setup is required.

## 3. Start a session

From a TTY:

```sh
ura
```

From a display manager, select the **Ura** session. The desktop entry `ura.desktop` is installed to `/usr/share/wayland-sessions`.

The default configuration uses [foot](https://codeberg.org/dnkl/foot) as the terminal and binds it to `super+t`. Install `foot` or change that binding before starting a session.

### Default keybindings

| Chord | Action |
| --- | --- |
| `super+t` | Spawn `foot` |
| `super+q` | Close the focused window |
| `super+f` | Toggle fullscreen |
| `alt+space` | Toggle floating |
| `super+mouse_left` | Drag-move the window under the cursor |
| `super+mouse_right` | Drag-resize the window under the cursor |
| `super+shift+r` | Reload configuration |
| `super+shift+e` | Quit Ura |
| `super+1` | Select tag 1 |
| `super+2` | Select tag 2 |
| `super+3` | Select tag 3 |
| `super+4` | Select tag 4 |
| `super+5` | Select tag 5 |
| `super+tab` | Select the previous tag |

The default configuration does not include a layout plugin, so new windows keep the geometry requested by their clients. Uncomment the plugin block in `init.js` after `ura plugin install`—or install `ura/layouts` and follow [`configuration.md`](configuration.md) to wire `layout.next` to `super+space`, `layout.toggle` to `super+m`, and directional focus to `super+h/j/k/l`.

## 4. Pair with desktop tools

Ura is a compositor, not a desktop environment. Start bars, launchers, clipboards, notification daemons, and output managers from the configuration so they inherit the session environment:

```js
// @ts-check

export default function (ura) {
  ura.spawn(["kanshi"]);
  ura.spawn(["wl-paste", "--watch", "cliphist", "store"]);
  ura.spawn(["dms", "run"]);
}
```

Use `ura.on("compositor.ready", ...)` for tools that should start with the session; the event fires once, after the backend, script engine, and IPC socket are up. Commands spawned from the configuration run inside the compositor's session, so `WAYLAND_DISPLAY`, `XDG_RUNTIME_DIR`, and `URA_SOCKET` are already set.

## Choose how to customize

| If you want to... | Use |
| --- | --- |
| Change shortcuts, autostart commands, or window rules | `init.js`; see [`configuration.md`](configuration.md) |
| Adjust gaps, layout strategies, or open and close transitions | The official `ura/layouts` and `ura/animations` plugins; see [`configuration.md`](configuration.md) |
| Navigate tags, namespaces, and window marks | `ura.tag` and the tag methods on window and output handles; see [`api.md`](api.md) |
| Install or update external behavior | `plugins.json` through `ura plugin`; see [`cli-and-ipc.md`](cli-and-ipc.md) |
| Script or query a running session from a shell or a bar | `ura cmd`, `ura eval`, `ura watch`, or the socket protocol; see [`cli-and-ipc.md`](cli-and-ipc.md) |
