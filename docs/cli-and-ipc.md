# CLI and IPC

Reference for the `ura` binary and the compositor's control socket. Read it when you are scripting a session, building a status bar, or debugging IPC traffic.

## Global options and environment

```text
ura [--socket <path>] <command> [args...]
```

| Option | Effect |
| --- | --- |
| `-v`, `--version` | Print the compositor version |
| `-h`, `--help` | Print the command synopsis |
| `--socket <path>` | Connect control subcommands to a specific IPC socket |

With no subcommand, `ura` starts the compositor. Subcommands are control clients; they never start a session.

| Variable | Read or set | Purpose |
| --- | --- | --- |
| `URA_SOCKET` | Set by the compositor, read by clients | Absolute path of the IPC socket |
| `XDG_RUNTIME_DIR` | Read | Directory for the default IPC socket and systemd environment sync |
| `WAYLAND_DISPLAY` | Set by the compositor, read when resolving the socket | Display name used in the default socket path |
| `XDG_CONFIG_HOME` | Read | Configuration root (`$XDG_CONFIG_HOME/ura`) |
| `XDG_DATA_HOME` | Read | Package root (`$XDG_DATA_HOME/ura/packages`) |
| `HOME` | Read | Fallback for the two paths above |
| `URA_LOG` | Read | Log level: `trace`, `debug`, `info` (default), `warn`, `error`, `silent` |
| `WLR_RENDER_DRM_DEVICE` | Read | Overrides the DRM device opened by the renderer |
| `URA_RAYLIB_EFFECT_TINT` | Read | Disables direct scanout, forcing composition (debug aid) |

## CLI subcommands

### `ura init [config_dir] [--force]`

Writes `init.js`, `ura.d.ts`, and `jsconfig.json` to `config_dir`, defaulting to the configuration directory. An existing `init.js` is kept unless `--force` is passed; `plugins.json` is left untouched.

```sh
ura init
ura init --force
ura init ~/scratch/ura
```

### `ura types [output_path]`

Writes `ura.d.ts` and the matching `jsconfig.json`. The default output is `<config>/ura.d.ts`. The path mapping covers `"ura"` plus every plugin declared in `plugins.json`.

```sh
ura types
ura types ./ura.d.ts
```

### `ura status`

Prints the socket path, compositor version, script state, active extension count, registered command count, and script memory usage.

```sh
ura status
```

### `ura cmd [--json] [--list] <name> [args...]`

Pure dispatcher: every invocation forwards `<name>` and its arguments to the `command.run` IPC method, which runs a JavaScript handler. Handlers come from `init.js` (`ura.registerCommand` / `ura.registerCommands`) plus a default set registered by the runtime itself, so window/output queries and common actions work out of the box. Any default can be overridden by registering the same name in `init.js`.

Default runtime commands:

| Name | Arguments | Result |
| --- | --- | --- |
| `window.list` | none | Array of window summaries (`id`, `app_id`, `title`, `output`, `x`, `y`, `width`, `height`, `focused`, `fullscreen`, `maximized`, `floating`, `tags`, `opacity`, `z_index`, `corner_radius`, `border_color`) |
| `window.focused` | none | Focused window summary, or `null` |
| `window.focus` | `<id>` or `{id}` | `{ok:true, id}` |
| `window.close` | `[<id>]` or `{id}`, defaults to the focused window | `{ok:true, id}` |
| `window.toggle_fullscreen` | `[<id>]` or `{id}`, defaults to the focused window | `{ok:true, id, fullscreen}` |
| `window.toggle_floating` | `[<id>]` or `{id}`, defaults to the focused window | `{ok:true, id, floating}` |
| `window.set_tags` | `<id> <tag>...` or `{id, tags}` | `{ok:true, id, tags}` |
| `output.list` | none | Array of output summaries (`id`, `name`, `x`, `y`, `width`, `height`, `usable_x`, `usable_y`, `usable_width`, `usable_height`, `scale`, `focused`, `dpms`, `tags`) |
| `output.focused` | none | Focused output summary, or `null` |
| `output.set_tags` | `<tag>...` or `{tags}` | `{ok:true, tags}` |
| `output.restore_tags` | none | `{ok:true}` |
| `compositor.quit` | none | `{ok:true}` |
| `compositor.reload` | none | `{ok:true}` |
| `compositor.keybinds` | none | Registered keybinding list |

Handlers receive the arguments as an array (from `ura cmd`) or a plain object (from `ura.runCommand(name, {...})`). Return values are serialized as structured JSON: objects and arrays arrive as real JSON values, and a handler returning `undefined` produces `{"ok":true}`.

`--list` queries `script.status` and prints the registered command names, one per line; combined with `--json` it prints the raw commands array. Without `--list`, a command name is required.

`--json` prints the raw JSON result instead of the handler's formatted result.

```sh
ura cmd --list
ura cmd --json window.list | jq '.[].app_id'
ura cmd window.focus 12
ura cmd layout.expand
ura cmd --json layout.current
ura cmd window.close_focused
```

An unknown name or failing handler exits with status 1 and prints the error to stderr.

### `ura eval [-c|--code <code> | <file>]`

Evaluates JavaScript in the running script engine and prints the result. Without `-c` or a file, the snippet is read from stdin.

```sh
ura eval -c "1 + 1"
ura eval ./probe.js
printf 'globalThis.__ura_eval_result = "done"\n' | ura eval
```

Non-module snippets are evaluated inside a lexical block, so top-level `let` and `const` do not leak into later evaluations and large allocations are reclaimed. Module snippets (`import` or `export`) run with normal module semantics, and a top-level throw reports the message and stack:

```text
ura: boom
    at <anonymous> (<eval>:2:11)
```

### `ura watch [events...]`

Subscribes to compositor events and prints one JSON object per line. With no arguments it subscribes to every event.

```sh
ura watch window.map window.close
ura watch '*'
```

Events are printed as `{"event":"<name>","data":<payload>}`. See [`api.md`](api.md) for event names and payloads.

### `ura script <status|cancel|reload>`

Talks to the script engine directly and prints the raw JSON result.

```sh
ura script status
ura script cancel
ura script reload
```

`status` reports `running`, `active_extensions`, `commands`, `last_error`, and `memory_usage`. `cancel` interrupts the currently running snippet. `reload` is equivalent to `ura reload`.

### `ura reload`

Pre-validates every extension and its imports, then reloads extensions and re-evaluates `init.js` from disk. Prints `{"ok":true}`. On a validation failure it prints the error and keeps the running extensions and keybindings; `ura script status` reports the cause in `last_error`.

```sh
ura reload
```

### `ura plugin <list|install|upgrade|remove|init> [arg] [--force]`

Manages plugins declared in `<config>/ura/plugins.json`. Repositories are cached once under `$XDG_DATA_HOME/ura/packages/repos/<repo>`; multiple entries from the same repository share one clone.

| Action | Argument | Behavior |
| --- | --- | --- |
| `list` | none | Print each declared plugin as `name`, `source`, and `present` or `missing`, followed by system packages |
| `install` | optional source | Clone and declare one plugin, or sync every entry from `plugins.json` when the source is omitted |
| `upgrade` | optional name | Run `git pull --ff-only` once per unique repository |
| `remove` | name | Drop the declaration and delete the repository when no entry references it |
| `init` | optional directory | Scaffold a plain-JavaScript plugin (`package.json`, `jsconfig.json`, `ura.d.ts`, `index.js`) in the directory, default `.`; existing files are kept unless `--force` is passed |

Sources accept a plain URL or local path, `<url>#<ref>`, `<url>#<ref>:<subdir>`, `<url>#:<subdir>`, and GitHub `/tree/<ref>[/<subdir>]` URLs:

```sh
ura plugin list
ura plugin install "https://github.com/levinion/ura#main:plugins/ura-layouts"
ura plugin install "https://github.com/levinion/ura#main:plugins/ura-animations"
ura plugin install            # restore every declared plugin on a new machine
ura plugin upgrade            # pull each repository once
ura plugin remove ura/layouts
ura plugin init ./my-plugin   # scaffold a new JavaScript plugin
```

`install` writes the source string into `plugins.json` and refreshes `jsconfig.json` when the configuration directory already exists. `remove` accepts the plugin name or the exact source string.

Plugins are installed as plain ES modules with no build step: `install` and `upgrade` only clone/pull and refresh `jsconfig.json` afterwards. Authors who prefer TypeScript compile to JavaScript themselves before publishing.

### `ura completions <zsh|bash|fish>`

Writes a completion script to stdout.

```sh
ura completions zsh > ~/.zfunc/_ura
```

### `ura help [subcommand]`

Prints the top-level synopsis, or the help block for one subcommand. Every subcommand also has its own `-h` / `--help` synopsis with examples.

```sh
ura help
ura help plugin
ura plugin --help
ura eval --help
```

`ura help missing` exits with status 1.

## IPC protocol

### Transport

The compositor listens on a Unix-domain stream socket. The path is resolved in this order:

| Order | Source |
| --- | --- |
| 1 | `URA_SOCKET` |
| 2 | `$XDG_RUNTIME_DIR/ura-<display>.sock` |
| 3 | `/tmp/ura-<uid>-<display>.sock` |

`<display>` is the compositor's Wayland socket name; clients fall back to `WAYLAND_DISPLAY`, then to `wayland-0`. Control subcommands use the path from `--socket` when given, otherwise the same resolution. The compositor exports the final path as `URA_SOCKET`, so child processes inherit it.

### Framing

The protocol is newline-delimited JSON: one JSON object per line, terminated by `\n`. Requests larger than 1 MiB are rejected with `request line too large`. Invalid JSON receives `invalid JSON request` and the connection stays open.

| Message | Shape |
| --- | --- |
| Request | `{"id":1,"method":"ping","params":{}}` |
| Success | `{"id":1,"ok":true,"result":{...}}` |
| Failure | `{"id":1,"ok":false,"error":"message"}` |
| Event | `{"event":"window.map","data":{...}}` |

`id` and `params` are optional; responses use `0` when the request carried no numeric id. `ok:false` always includes a human-readable `error`.

### Methods

| Method | Params | Result |
| --- | --- | --- |
| `ping` | none | `{"pong":true,"version":"<version>"}` |
| `methods` | none | Array of method names |
| `subscribe` | `{"events":["window.map","*"]}` | `{"subscribed":[...]}` |
| `compositor.quit` | none | `{"quit":true}` |
| `script.status` | none | `{"running","active_extensions","commands","last_error","memory_usage"}` |
| `script.cancel` | none | `{"cancelled":true}` |
| `script.reload` | none | `{"ok":true}` |
| `script.eval` | `{"code":"<javascript>"}` | `{"output":"<string>"}` |
| `command.run` | `{"name":"<command>","args":<value>}` | `{"result":<value>}` with the handler's structured return value; `{"ok":true}` when the handler returns `undefined` |

Window and output data is exposed through the script API instead: snapshots (`ura.window.all()`, `ura.output.all()`) via `ura eval`, and actions via commands registered with `ura.registerCommand` and invoked through `command.run` (see [configuration.md](configuration.md)).

### Example

Query status and stream events with `python3`:

```python
import json
import os
import socket

path = os.environ["URA_SOCKET"]
sock = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
sock.connect(path)

def send(request):
    sock.sendall((json.dumps(request) + "\n").encode())

send({"id": 1, "method": "ping"})
print(json.loads(sock.makefile().readline()))

send({"id": 2, "method": "subscribe", "params": {"events": ["window.map"]}})
print(json.loads(sock.makefile().readline()))

stream = sock.makefile()
for line in stream:
    print(json.loads(line))
```

`ura status` and `ura cmd` are thin wrappers over these methods, so any behavior available from the CLI can be reproduced from another process.
