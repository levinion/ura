# Ura

<img src="assets/icon.png" style="width:30%">

Ura is a minimalist Wayland compositor built on [wlroots](https://gitlab.freedesktop.org/wlroots/wlroots) and the [Hierro](https://github.com/levinion/hierro) Vulkan renderer. Window-management policy lives in isolated QuickJS-NG JavaScript extensions, so the compositor stays small and every workflow is scriptable.

Ura provides composition, input handling, window management, IPC, and a scripting runtime. It deliberately does not bundle a desktop shell; bars, launchers, notification daemons, and display managers are external tools you start from the configuration.

The C++ core owns the event loop, renderer, scene graph, damage tracking, and protocols. An `init.js` file configures the session; `ura.d.ts` and `jsconfig.json` give editors completion and type checking for the same API.

<img src="assets/show.png" style="width:100%">

<img src="assets/show.webp" style="width:100%">

## Documentation

| Document | Contents |
| --- | --- |
| [`docs/index.md`](docs/index.md) | Documentation hub and reading paths |
| [`docs/quickstart.md`](docs/quickstart.md) | Install, initialize a configuration, start a session, pair with desktop tools |
| [`docs/configuration.md`](docs/configuration.md) | `init.js`, keybindings, window rules, built-in layouts and animations, commands, plugins |
| [`docs/api.md`](docs/api.md) | JavaScript runtime, `ExtensionAPI`, events, window and output handles, lifecycle |
| [`docs/cli-and-ipc.md`](docs/cli-and-ipc.md) | CLI subcommands, environment variables, Unix-socket IPC protocol |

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

Hierro, QuickJS-NG, Lyra, and EnTT are fetched through CPM; set `CPM_SOURCE_CACHE` to share them between build trees.

SPIR-V shaders are checked in, so `slangc` is only required when regenerating them with `-DURA_COMPILE_SHADERS=ON`.

```sh
git clone https://github.com/levinion/ura.git
cd ura
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
sudo cmake --install build
```

Ura needs a DRM device and a seat. The quickstart covers session startup and dependency details.

Run the test suite with `ctest --test-dir build --output-on-failure`.

### Nix

```sh
nix develop
cmake -B build -G Ninja
cmake --build build
```

## Quick Start

```sh
ura init   # writes init.js, ura.d.ts, and jsconfig.json to your config directory
ura        # start the compositor on the current TTY
```

`ura init` creates the default configuration, whose keybindings assume [foot](https://codeberg.org/dnkl/foot) is installed. See [`docs/quickstart.md`](docs/quickstart.md) for session startup, default shortcuts, and desktop-tool integration. A full configuration is available in [`levinion/dotfiles`](https://github.com/levinion/dotfiles/tree/main/linux/user/ura/.config/ura).

## License

Ura is distributed under the terms of the [GPLv3](LICENSE).
