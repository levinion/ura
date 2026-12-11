# Ura documentation

Ura separates mechanism from policy. The compositor is C++23 on top of wlroots and the Vulkan-based Hierro renderer; window-management policy is written in JavaScript and evaluated by an isolated QuickJS-NG runtime. Official plugins under [`../plugins`](../plugins) provide layouts and transitions, and tags provide workspaces without a workspace model.

This hub groups the documentation by what you are trying to do. Each page is self-contained, but the pages below also build on one another in order.

## Start using Ura

| Page | Read it when |
| --- | --- |
| [`quickstart.md`](quickstart.md) | You want to install Ura, create a first configuration, add the official plugins, start a session, and learn the default keybindings. |

The quickstart also covers pairing the compositor with external desktop tools: bars and shells, launchers, clipboard managers, notification daemons, and output managers.

## Configure and extend Ura

| Page | Read it when |
| --- | --- |
| [`configuration.md`](configuration.md) | You want to change shortcuts, autostart commands, tag navigation, window rules, or layout and animation behavior through `ura/layouts`, `ura/animations`, and `plugins.json`. |
| [`api.md`](api.md) | You need the semantics behind the API: scopes, `Disposable`, tags, events, animation curves, window and output handles, timers, and lifecycle. |
| [`plugins.md`](plugins.md) | You are writing a plugin: TypeScript authoring with committed `dist/` output, zero-build JavaScript plugins, and extending the official plugins with custom strategies. |

Configuration is loaded from `init.js` in the Ura configuration directory. Declared plugins live in `plugins.json`, and the API page documents runtime behavior while the TypeScript declarations describe exact signatures.

## Automate and inspect Ura

| Page | Read it when |
| --- | --- |
| [`cli-and-ipc.md`](cli-and-ipc.md) | You want to query or control a running session with `ura cmd`, `ura eval`, `ura watch`, or `ura status`, manage plugins, or speak the JSON-over-Unix-socket protocol from another program. |

Every CLI control command is a thin wrapper over an IPC method, so anything the CLI can do is available to scripts, bars, and status displays.

## Reference files

| File | Contents |
| --- | --- |
| [`../src/script/ura.d.ts`](../src/script/ura.d.ts) | Authoritative TypeScript declarations for the core `"ura"` module. |
| [`../plugins/ura-layouts/dist/index.d.ts`](../plugins/ura-layouts/dist/index.d.ts) | Layout manager options, strategies, commands, and directional focus helpers. |
| [`../plugins/ura-animations/dist/index.d.ts`](../plugins/ura-animations/dist/index.d.ts) | Animation options, transition styles, custom styles, and easings. |
| [`../assets/init.js`](../assets/init.js) | Default configuration template written by `ura init`. |
| [`../CMakeLists.txt`](../CMakeLists.txt) | Build options, dependency detection, and install layout. |

## Reading paths

Three common starting points:

| You are | Read in this order |
| --- | --- |
| Installing Ura for the first time | [`quickstart.md`](quickstart.md), then [`configuration.md`](configuration.md) |
| Replacing an existing compositor workflow | [`configuration.md`](configuration.md), then [`api.md`](api.md) for tags, scopes, and events |
| Building a bar, launcher, or automation | [`cli-and-ipc.md`](cli-and-ipc.md), then [`api.md`](api.md) when the CLI is not enough |

## Quick reference

| Task | Command |
| --- | --- |
| Create `init.js` and declarations | `ura init` |
| Install an official plugin | `ura plugin install "https://github.com/levinion/ura#dev:plugins/ura-layouts"` |
| Restore declared plugins on a new machine | `ura plugin install` |
| Refresh declarations only | `ura types` |
| Inspect a running session | `ura status` |
| List windows or outputs | `ura cmd windows`, `ura cmd outputs` |
| Evaluate JavaScript in the session | `ura eval -c "<code>"` |
| Stream events | `ura watch '*'` |
| Reload configuration | `ura reload` |

## Conventions

Code blocks marked `js` are evaluated by the QuickJS runtime and run against the API described in [`api.md`](api.md). Code blocks marked `sh` run outside the compositor and talk to it through the CLI or the IPC socket.

Paths in this documentation follow the XDG base directory specification. `$XDG_CONFIG_HOME` defaults to `~/.config`, and `$XDG_DATA_HOME` defaults to `~/.local/share`.
