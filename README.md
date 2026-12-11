# Ura

<img src="assets/logo.svg" style="width:30%">

Ura is a minimalist Wayland compositor built on [wlroots](https://gitlab.freedesktop.org/wlroots/wlroots) and the [Hierro](https://github.com/levinion/hierro) Vulkan renderer. Window-management policy lives in isolated QuickJS-NG JavaScript extensions, and the official `ura/layouts` and `ura/animations` plugins cover tiling and transitions without living inside the compositor.

Ura provides composition, input handling, window management, an IPC and scripting runtime, and a workspace-free tag model. Tags are `namespace:index` pairs with dwm-style marks, so workspaces, scratchpads, and session layouts are all expressible through the same API.

Ura deliberately does not bundle a desktop shell; bars, launchers, notification daemons, and display managers are external tools you start from the configuration.

The C++ core owns the event loop, renderer, scene graph, damage tracking, and protocols. An `init.js` file configures the session; `ura.d.ts`, `plugins.json`, and `jsconfig.json` give editors completion and type checking for the core API and every installed plugin.

<img src="assets/show.png" style="width:100%">

<img src="assets/show.webp" style="width:100%">

## Documentation

| Document | Contents |
| --- | --- |
| [`docs/index.md`](docs/index.md) | Documentation hub and reading paths |
| [`docs/quickstart.md`](docs/quickstart.md) | Install, initialize a configuration, add the official plugins, start a session |
| [`docs/configuration.md`](docs/configuration.md) | `init.js`, tags, keybindings, window rules, `plugins.json`, `ura/layouts`, `ura/animations` |
| [`docs/api.md`](docs/api.md) | JavaScript runtime, `ExtensionAPI`, tags, windows and outputs, transitions, events |
| [`docs/cli-and-ipc.md`](docs/cli-and-ipc.md) | CLI subcommands, environment variables, Unix-socket IPC protocol |
| [`docs/plugins.md`](docs/plugins.md) | Write plugins: TypeScript authoring compiled on `ura plugin install`, zero-build JavaScript plugins, custom layout and animation strategies |

Each page is self-contained; start with the quickstart and follow the links when a task needs more depth.

## Quick Install

### Arch Linux (AUR)

```sh
paru -S ura-git
```

`yay -S ura-git` works the same way.

### Build from source

| Requirement | Notes |
| --- | --- |
| wlroots 0.20, wayland-server, libxkbcommon, libinput | Runtime |
| GBM, libdrm, pixman, Vulkan | Runtime, buffer allocation and rendering |
| CMake 3.25 or newer, Ninja, pkgconf | Build |
| `wayland-scanner`, `wayland-protocols` | Build, protocol generation |
| `typescript` (`tsc`) | Compiling TypeScript plugins in `ura plugin install` and running the plugin tests; not needed to build Ura itself |

Hierro, QuickJS-NG, Lyra, and EnTT are fetched through CPM; set `CPM_SOURCE_CACHE` to share them between build trees.

SPIR-V shaders are checked in, so `slangc` is only required when regenerating them with `-DURA_COMPILE_SHADERS=ON`.

```sh
git clone https://github.com/levinion/ura.git
cd ura
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
sudo cmake --install build
```

Run the test suite with `ctest --test-dir build --output-on-failure`.

### Nix

```sh
nix develop
cmake -B build -G Ninja
cmake --build build
```

## Quick Start

```sh
ura init
ura plugin install "https://github.com/levinion/ura#dev:plugins/ura-layouts"
ura plugin install "https://github.com/levinion/ura#dev:plugins/ura-animations"
ura
```

`ura init` writes `init.js`, `ura.d.ts`, and `jsconfig.json`. The two `plugin install` commands clone the plugins repository once into `$XDG_DATA_HOME/ura/packages/repos/ura`, declare both plugins in `<config>/ura/plugins.json`, and refresh the editor path mapping. On a new machine, `ura plugin install` with no argument restores every declared plugin from `plugins.json`.

The default keybindings use [foot](https://codeberg.org/dnkl/foot) as the terminal (`super+t`). See [`docs/quickstart.md`](docs/quickstart.md) for session startup, default shortcuts, and desktop-tool integration. A full configuration is available in [`levinion/dotfiles`](https://github.com/levinion/dotfiles/tree/main/linux/user/ura/.config/ura).

## License

Ura is distributed under the terms of the [GPLv3](LICENSE).
