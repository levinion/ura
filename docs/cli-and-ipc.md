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

Writes `init.js`, `ura.d.ts`, and `jsconfig.json` to `config_dir`, defaulting to the configuration directory. An existing `init.js` is kept unless `--force` is passed.

```sh
ura init
ura init --force
ura init ~/scratch/ura
```

### `ura types [output_path]`

Writes `ura.d.ts` and the matching `jsconfig.json`. The default output is `<config>/ura.d.ts`.

```sh
ura types
ura types ./ura.d.ts
```

### `ura status`

Prints the socket path, compositor version, script state, active extension count, registered command count, and script memory usage.

```sh
ura status
```

### `ura cmd [--json] <name> [args...]`

Queries or controls a running compositor. Built-in names map to IPC methods; any other name is dispatched as a registered script command through `command.run`.

| Name | Arguments | Output |
| --- | --- | --- |
| `ping` | none | `Ura <version>` |
| `methods` | none | One IPC method name per line |
| `windows` | none | `id`, `app_id`, `title` per line |
| `outputs` | none | `id`, `name`, `widthxheight` per line |
| `focused` | none | Window JSON or `null` |
| `close` | `[id]` | `{"closed":true}`; defaults to the focused window |
| `focus` | `<id>` | `{"focused":<id>}` |
| `quit` | none | `{"quit":true}` |

`--json` prints the raw JSON result for every built-in and for script commands.

```sh
ura cmd windows
ura cmd --json windows | jq '.[].app_id'
ura cmd focus 12
ura cmd layout.expand
ura cmd --json layout.expand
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

Reloads extensions and re-evaluates `init.js` from disk. Prints `{"ok":true}`.

```sh
ura reload
```

### `ura plugin <list|install|update|remove> [arg]`

Manages packages in the user package directory.

| Action | Argument | Behavior |
| --- | --- | --- |
| `list` | none | Print package names from the user and system directories |
| `install` | Git URL | Clone into the user package directory and refresh `jsconfig.json` |
| `update` | optional name | Run `git pull --ff-only` for one package or all of them |
| `remove` | name | Delete the package directory and refresh `jsconfig.json` |

```sh
ura plugin list
ura plugin install https://github.com/example/ura-plugin
ura plugin update ura-plugin
ura plugin remove ura-plugin
```

### `ura completions <zsh|bash|fish>`

Writes a completion script to stdout.

```sh
ura completions zsh > ~/.zfunc/_ura
```

### `ura help`

Prints the same synopsis as `-h`. All subcommands accept `-h` as well.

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
| `window.list` | none | Array of window objects |
| `window.focused` | none | Window object or `null` |
| `window.close` | `{"id":<number>}` (optional) | `{"closed":true}`; defaults to the focused window |
| `window.focus` | `{"id":<number>}` | `{"focused":<id>}` |
| `output.list` | none | Array of output objects |
| `compositor.quit` | none | `{"quit":true}` |
| `script.status` | none | `{"running","active_extensions","commands","last_error","memory_usage"}` |
| `script.cancel` | none | `{"cancelled":true}` |
| `script.reload` | none | `{"ok":true}` |
| `script.eval` | `{"code":"<javascript>"}` | `{"output":"<string>"}` |
| `command.run` | `{"name":"<command>","args":<value>}` | `{"result":"<string>"}` |

Window objects contain `id`, `app_id`, `title`, `output`, `geometry` (`x`, `y`, `width`, `height`), `focused`, `fullscreen`, `maximized`, `floating`, `tags`, `opacity`, and `z_index`. Output objects contain `id`, `name`, `logical_geometry`, `usable_geometry`, `scale`, and `tags`.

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
