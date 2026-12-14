# Writing plugins

Ura plugins are plain ES modules. This page covers the recommended authoring workflow for published, multi-file plugins, the minimal single-file option for small local plugins, and how to extend the official `ura/layouts` and `ura/animations` plugins. For the API itself, see [`api.md`](api.md) and the declarations in [`../src/script/ura.d.ts`](../src/script/ura.d.ts).

## JavaScript plugins (the convention)

Ura plugins are plain ES modules: author them in JavaScript and `ura plugin install` clones them as-is — no build step, no Node.js, no `tsc` anywhere in the pipeline. Scaffold a new plugin with `ura plugin init ./my-plugin`, which writes `package.json`, `jsconfig.json`, `ura.d.ts`, and a minimal `index.js`.

Layout:

```text
my-plugin/
  package.json     # "main": "index.js" (or src/index.js), optional "types"
  index.js         # or src/index.js, plus any sibling modules
  index.d.ts       # optional: exported type declarations for consumers
  ura.d.ts         # written by `ura plugin init` / `ura types`
```

`package.json`:

```json
{
  "name": "ura/my-plugin",
  "version": "0.1.0",
  "main": "index.js",
  "types": "index.d.ts"
}
```

Notes:

- Ura resolves the entry point from `package.json` `"main"` (default `index.js`). Use explicit `.js` relative import specifiers in your modules (for example `import { helper } from "./helper.js"`); QuickJS runs the ESM directly with no bundler step.
- Start files with `// @ts-check` and annotate with JSDoc (`@param {import("ura").ExtensionAPI} ura`) so editors type-check against `ura.d.ts` through the generated `jsconfig.json` with zero build tooling.
- For precise consumer completion, ship an `index.d.ts` next to the entry and point `"types"` at it: `ura types` maps the plugin to `"types"` first, then a root `index.d.ts`, then the JavaScript entry itself. The official plugins demonstrate this (`src/*.js` runtime plus a root `index.d.ts`).
- Authors who prefer writing TypeScript compile to JavaScript themselves before publishing (and commit the generated `.js` plus declarations); end users never run a compiler.

Publish checklist: bump `version` in `package.json`, make sure `main` points at committed JavaScript, and tag the published repository with the `ura-plugin` GitHub topic so other Ura users can discover it.

## Returning a controller handle

A plugin may return an object of methods (a controller) from its default export. `ura.use()` merges that object with `Disposable` and returns it, so the caller gets typed, completion-friendly methods instead of stringly-typed `ura.runCommand(...)` calls; a `dispose()` method on the returned object runs when the scope is disposed. The official plugins demonstrate the pattern: `const layout = ura.use(layouts, ...)` exposes `layout.set/next/toggle/focus/swap/dispatch(...)`, and the matching `layout.*` commands remain registered for IPC and external tools. `ura.use(animations, ...)` likewise returns `ura.animation` with `easings`, `isEnabled/setEnabled/setSlowdown`, and `registerStyle`. Both engines also exist without the plugins: `ura.layout` / `ura.animation` are built into the runtime, so the packs only add strategies and styles.

## Plain-JavaScript plugins (zero-build)

For a small local plugin, a single JavaScript file is enough. Ura resolves the entry from `package.json` `"main"`, and `ura types` maps the plugin in `jsconfig.json` to its `"types"` declaration when present, otherwise to `index.d.ts` when present, otherwise to the JavaScript entry itself, so editors still get JSDoc inference with no declarations file:

```js
// @ts-check

/** @param {import("ura").ExtensionAPI} ura */
export default function (ura) {
  ura.onDispose(() => {
    // Runs when this scope is disposed (reload, quit, or manual dispose).
  });
}
```

## Fast iteration loop

1. Make the plugin visible to Ura. Published plugins are declared in `plugins.json` as git repository sources (a repository URL with an optional `#ref:subdir` fragment) and fetched with `ura plugin install` (see [`configuration.md`](configuration.md)). A plugin that lives in your configuration directory needs no declaration at all: import it directly from `init.js` by relative path, for example `import myPlugin from "./my-plugin/index.js"`.
2. Refresh editor metadata after changing declarations or the plugin list: `ura types`.
3. Edit the source (no build step).
4. Reload with `ura reload` (or the `super+shift+r` binding in the default configuration). A failed reload keeps the previous working configuration running and reports the error.
5. Probe behavior without restarting: `ura eval -c "<code>"`, `ura cmd <command>`, and `ura script status` (which reports `last_error`).

## Extending the official plugins

Both official plugins accept strategy registries, so most customization needs no fork.

Custom layouts for `ura/layouts` via `options.custom`:

```ts
import layouts from "ura/layouts";

export default function (ura) {
  ura.use(layouts, {
    custom: {
      diagonal: {
        name: "diagonal",
        arrange(ctx) {
          const rects = new Map();
          ctx.windows.forEach((window, index) => {
            rects.set(window.id, {
              x: ctx.area.x + index * 40,
              y: ctx.area.y + index * 40,
              width: 320,
              height: 240,
            });
          });
          return rects;
        },
      },
    },
  });
}
```

Custom transition styles for `ura/animations` via `options.styles`, or by passing a strategy object directly as `window_open.style` / `window_close.style`:

```ts
import animations from "ura/animations";

export default function (ura) {
  ura.use(animations, {
    styles: {
      zip: {
        open(to, settings, base) {
          return {
            ...base,
            from: { ...to, width: 10 },
          };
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

Typed helpers keep custom strategies and styles boilerplate-free: wrap a layout strategy in `defineLayout` (from `ura/layouts`) to get merged per-layout config typing on `ctx.config`, expose named actions in its `actions` map for `layout.dispatch`, and register strategies at runtime with `ura.layout.register(strategy, config?)`. Transition styles get the same treatment via `defineStyle` (from `ura/animations`) and `ura.animation.registerStyle(name, style)`.

Layout strategies can also return `{ rect, animation }` entries for per-window animation control, receive the active layout name as `ctx.layout`, and intercept retile application through `options.apply(window, rect, ctx, animation)`. Animation categories accept function resolvers (`window_open`/`window_move`/`window_close` receiving typed contexts), style `move(ctx)` hooks via `window_move.style`, and the `window` handle as a fourth argument to style `open`/`close`.

For `close`, the returned options' `from` field carries the destination rect to animate to; `opacity` and `rotation` are animation targets. See [`../plugins/ura-layouts/README.md`](../plugins/ura-layouts/README.md) and [`../plugins/ura-animations/README.md`](../plugins/ura-animations/README.md) for the full strategy contracts.
