# Quickstart

Install Ura, create a configuration, start a session, and connect the external tools that make a desktop. Aimed at first-time users on a Linux machine with a TTY or a display manager.

## 1. Install Ura

### Arch Linux (AUR)

```sh
paru -S ura-git
```

`yay -S ura-git` is equivalent.

### Build from source

Runtime dependencies:

| Dependency | Purpose |
| --- | --- |
| wlroots 0.20 | Backend, protocols, seat, and output management |
| wayland-server | Wayland server library |
| libxkbcommon | Keymap handling and keybind parsing |
| libinput | Input devices |
| GBM, libdrm, pixman | Buffer allocation, DRM, and region math |
| Vulkan | Hierro renderer |

Build dependencies:

| Dependency | Notes |
| --- | --- |
| CMake 3.25 or newer | Configure and install |
| Ninja | Generator used by the Makefile wrapper |
| pkgconf | `pkg-config` lookups for wlroots and friends |
| `wayland-scanner` | Generates protocol glue |
| `wayland-protocols`, `wlr-protocols` | Protocol XML |

Hierro, QuickJS-NG, Lyra, and EnTT are obtained through [CPM.cmake](https://github.com/cpm-cmake/CPM.cmake). Set `CPM_SOURCE_CACHE` to reuse downloaded sources across build trees. Precompiled SPIR-V shaders are checked in; `slangc` is only needed with `-DURA_COMPILE_SHADERS=ON`.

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
| `ura.d.ts` | TypeScript declarations for the full script API |
| `jsconfig.json` | Maps `"ura"`, `"ura/layouts"`, `"ura/animations"`, and installed packages to their declarations |

`ura init --force` overwrites an existing `init.js`. `ura types` refreshes only the declarations and the path mapping, which is useful after installing plugins.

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
| `super+shift+r` | Reload configuration |
| `super+shift+e` | Quit Ura |
| `super+f` | Toggle fullscreen |
| `alt+space` | Toggle floating |
| `super+h` | Focus the window left |
| `super+j` | Focus the window below |
| `super+k` | Focus the window above |
| `super+l` | Focus the window right |
| `super+left` | Shrink the focused window |
| `super+right` | Expand the focused window |
| `super+shift+f` | Toggle monocle for the focused window |

The default layout is a weighted horizontal tiling layout with `inner: 10`, `outer: 10`, and 200 ms open and close fades.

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

Use `ura.once("output.add", ...)` when a tool needs an output to exist before it starts. Commands spawned from the configuration run inside the compositor's session, so `WAYLAND_DISPLAY`, `XDG_RUNTIME_DIR`, and `URA_SOCKET` are already set.

## Choose how to customize

| If you want to... | Use |
| --- | --- |
| Change shortcuts, autostart commands, or window rules | `init.js`; see [`configuration.md`](configuration.md) |
| Adjust gaps, tiling and monocle behavior, or open and close fades | Built-in `"ura/layouts"` and `"ura/animations"`; see [`configuration.md`](configuration.md) |
| Bundle reusable behavior with clean teardown | Scoped extensions with `ura.use()` or `ura plugin`; see [`configuration.md`](configuration.md) and [`api.md`](api.md) |
| Script or query a running session from a shell or a bar | `ura cmd`, `ura eval`, `ura watch`, or the socket protocol; see [`cli-and-ipc.md`](cli-and-ipc.md) |
