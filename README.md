# Ura

<img src="assets/icon.png" style="width:30%">

**Ura** is a brand-new Wayland compositor built on **wlroots**, written in **C++**, and uses an isolated **QuickJS-NG (JavaScript)** runtime as its configuration system.

The strength of Ura lies in its high customizability. Through a **hook mechanism**, it exposes part of the window manager’s functionality, allowing you to inject code into specific workflows.

Lua is a general-purpose language supported by many editors and LSPs (like `lua_ls`). This enables features such as error checking, syntax highlighting, and auto-completion for configuration files, allowing you to configure the compositor as if you're writing actual code.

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

To profile the frame stages, run with `URA_FRAME_PROFILE=1`. Ura logs a summary
every five seconds with plan/merge/render timings, full-redraw counts, damage
boxes and per-frame task/surface counts.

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

Define keybindings using the following format: one or more modifier keys (or none) followed by a single key, connected by `"+"`:

```lua
ura.keymap.set({ "super+t" }, function()
  ura.api.spawn("foot")
end)

ura.keymap.set({ "super+q" }, function()
  ura.class.UraWindow:current():close()
end)

ura.keymap.set({ "alt+space" }, function()
  ura.class.UraWindow:current():toggle_layout("floating")
end)
```

### Hooks

Hooks are Ura’s most powerful feature. They allow arbitrary operations to be performed using public APIs during the compositor’s runtime, enabling features that other compositors typically can’t support. Hooks also offer a cleaner way to implement advanced features such as window rules.

Here are some examples:

The `prepare` hook runs after the Lua module is initialized, but before compositor resources are created. You can use this hook to set global environment variables:

```lua
ura.hook.add("prepare", function(_)
  ura.api.set_env("WLR_RENDER_DRM_DEVICE", "/dev/dri/renderD128")
  ura.api.set_env("WLR_NO_HARDWARE_CURSORS", "0")
  ura.api.set_env("LIBVA_DRIVER_NAME", "nvidia")
  ura.api.set_env("__GLX_VENDOR_LIBRARY_NAME", "nvidia")
end)
```

Use the `ready` hook to start applications after the compositor backend is running:

```lua
ura.hook.add("ready", function(_)
  ura.api.set_env("DISPLAY", ":0")
  ura.api.spawn("xwayland-satellite")
end)
```

The `window-new` hook runs when a new top-level window is prepared, before its first map. You can use it to apply window-specific styling:

```lua
ura.hook.add("window-new", function(e)
	local win = ura.class.UraWindow:new(e.id)
	local app_id = win:app_id()
	assert(app_id)
	if app_id == "fzfmenu" then
		win:set_layout("floating")
		win:resize(1000, 600)
		win:center()
	end
end)
```

For the complete Lua-side API, see the [Lua API reference](docs/lua-api.md), including the [hook names and event payloads](docs/lua-api/hooks.md).

More configuration examples are available at: [my dotfiles](https://github.com/levinion/dotfiles/tree/main/linux/user/ura/.config/ura)

## Dev

```shell
nix develop
cmake -B build -G Ninja
cmake --build build
```

## License

This project is licensed under the terms of the [GPLv3](/LICENSE).
