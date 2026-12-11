import type { ExtensionAPI, OutputHandle, WindowHandle } from "ura";
import { findNeighbor, focusDirection } from "./focus.js";
import { areaFor } from "./layouts/shared.js";
import { builtinLayouts, resolveLayout } from "./layouts/index.js";
import type {
  FocusDirection,
  LayoutAction,
  LayoutContext,
  LayoutStrategy,
  LayoutsController,
  LayoutsOptions,
  ResolvedLayoutOptions,
} from "./types.js";

export { directionalFocus, findNeighbor, focusDirection } from "./focus.js";
export type {
  BuiltinLayoutName,
  DirectionalFocusOptions,
  FocusDirection,
  LayoutAction,
  LayoutActionHandler,
  LayoutBlockOptions,
  LayoutContext,
  LayoutName,
  LayoutScope,
  LayoutStrategy,
  LayoutsController,
  LayoutsOptions,
  MasterStackBlock,
  MasterStackConfig,
  OuterEdges,
  Rect,
  ScrollingBlock,
  ScrollingConfig,
} from "./types.js";

declare module "ura" {
  interface UraEventMap {
    "layout.change": {
      layout: string;
      previous: string;
      scope: string;
    };
  }
}

const RETILE_EVENTS = [
  "window.map",
  "window.unmap",
  "window.close",
  "window.tags",
  "window.floating",
  "window.fullscreen",
  "output.tags",
  "output.usable_geometry",
  "output.add",
  "output.resume",
  "window.focus",
] as const;

const DEFAULT_ORDER = ["tiling", "master_stack", "monocle"];

function nameArg(args: unknown): string | undefined {
  if (typeof args === "string") return args;
  if (Array.isArray(args) && typeof args[0] === "string") return args[0];
  if (
    args !== null &&
    typeof args === "object" &&
    "name" in args &&
    typeof (args as { name: unknown }).name === "string"
  )
    return (args as { name: string }).name;
  return undefined;
}

function stepArg(args: unknown, fallback: number): number {
  if (Array.isArray(args) && typeof args[0] === "number") return args[0];
  if (
    args !== null &&
    typeof args === "object" &&
    "step" in args &&
    typeof (args as { step: unknown }).step === "number"
  )
    return (args as { step: number }).step;
  return fallback;
}

/** Identity helper giving custom layouts precise config typing. */
export function defineLayout<Opts>(
  strategy: LayoutStrategy<Opts>,
): LayoutStrategy<Opts> {
  return strategy;
}

function dispatchArg(
  args: unknown,
): { action: string; args?: unknown } | undefined {
  if (Array.isArray(args) && typeof args[0] === "string")
    return { action: args[0], args: args[1] };
  if (
    args !== null &&
    typeof args === "object" &&
    "action" in args &&
    typeof (args as { action: unknown }).action === "string"
  )
    return {
      action: (args as { action: string }).action,
      args: (args as { args?: unknown }).args,
    };
  return undefined;
}

export default function layouts(
  ura: ExtensionAPI,
  options: LayoutsOptions = {},
): LayoutsController {
  const registry: Record<string, LayoutStrategy<any>> = {
    ...builtinLayouts,
    ...options.custom,
  };
  const known = (name: string | undefined): name is string =>
    name !== undefined && registry[name] !== undefined;

  const config: ResolvedLayoutOptions & { default: string; order: string[] } =
    {
      default: known(options.default) ? options.default : "tiling",
      order:
        options.order?.filter((name) => registry[name] !== undefined).length
          ? (options.order as string[]).filter(
              (name) => registry[name] !== undefined,
            )
          : [...DEFAULT_ORDER],
      scope: options.scope === "output" ? "output" : "tag",
      inner: Math.max(0, options.inner ?? 10),
      outer: options.outer ?? 10,
      resize_step: options.resize_step ?? 0.05,
      min_fraction: options.min_fraction ?? 0.1,
      focus_commands: options.focus_commands ?? true,
    };

  const active = new Map<string, string>();
  const previous = new Map<string, string>();
  const order = new Map<string, number[]>();
  const strategyStateBag = new Map<string, unknown>();
  const layoutConfigs = new Map<string, Record<string, unknown>>();

  function layoutBlock(name: string): Record<string, unknown> {
    const candidate =
      (options as Record<string, unknown>)[name] ?? options.layouts?.[name];
    return candidate !== null && typeof candidate === "object"
      ? (candidate as Record<string, unknown>)
      : {};
  }

  // Merged per-layout config: strategy defaults, then legacy top-level
  // fallbacks, then the layout's own block (keybinds excluded: they are
  // routing, not strategy config). Cached per layout name.
  function layoutConfigFor(
    name: string,
    strategy: LayoutStrategy<any>,
  ): Record<string, unknown> {
    const cached = layoutConfigs.get(name);
    if (cached) return cached;
    const merged: Record<string, unknown> = { ...(strategy.defaults ?? {}) };
    if (name === "master_stack" && options.master_ratio !== undefined)
      merged.ratio = options.master_ratio;
    if (name === "scrolling") {
      if (options.column_width !== undefined)
        merged.column_width = options.column_width;
      if (options.column_widths !== undefined)
        merged.column_widths = options.column_widths;
      if (options.center_focused !== undefined)
        merged.center_focused = options.center_focused;
    }
    for (const [key, value] of Object.entries(layoutBlock(name)))
      if (key !== "keybinds") merged[key] = value;
    if (Array.isArray(merged.column_widths)) {
      const widths = merged.column_widths.filter(
        (width) =>
          typeof width === "number" && Number.isFinite(width) && width > 0,
      );
      merged.column_widths =
        widths.length > 0 ? widths : [1 / 3, 0.5, 2 / 3, 1];
    }
    layoutConfigs.set(name, merged);
    return merged;
  }

  function scopeKey(output: OutputHandle | null): string {
    if (!output) return config.scope === "output" ? "output:0" : "tag:0";
    if (config.scope === "output") return `output:${output.id}`;
    return `tag:${output.id}:${output.tags[0] ?? ":1"}`;
  }

  function layoutFor(output: OutputHandle | null): string {
    return active.get(scopeKey(output)) ?? config.default;
  }

  function visibleWindows(output: OutputHandle): WindowHandle[] {
    const visible = ura.window
      .all()
      .filter(
        (window) =>
          window.mapped &&
          !window.floating &&
          !window.fullscreen &&
          window.tags.some((tag) => output.tags.includes(tag)),
      );
    // Reconcile the per-scope order list against the visible set:
    // keep user-reordered positions, append newcomers, prune gone
    // windows. Every strategy then arranges in this order.
    const key = scopeKey(output);
    const visibleIds = new Set(visible.map((window) => window.id));
    const reconciled = (order.get(key) ?? []).filter((id) =>
      visibleIds.has(id),
    );
    for (const window of visible)
      if (!reconciled.includes(window.id)) reconciled.push(window.id);
    order.set(key, reconciled);
    const byId = new Map(visible.map((window) => [window.id, window]));
    return reconciled
      .map((id) => byId.get(id))
      .filter((window): window is WindowHandle => window !== undefined);
  }

  function buildCtx(output: OutputHandle): LayoutContext {
    const name = layoutFor(output);
    const strategy = resolveLayout(name, registry);
    return {
      ura,
      output,
      area: areaFor(output.usable, config.outer),
      usable: output.usable,
      inner: config.inner,
      windows: visibleWindows(output),
      focused: ura.window.focused(),
      key: scopeKey(output),
      config: layoutConfigFor(name, strategy),
      state: strategyStateBag,
      options: config,
    };
  }

  function retile(output: OutputHandle | null): void {
    if (!output) return;
    const strategy = resolveLayout(layoutFor(output), registry);
    const ctx = buildCtx(output);
    for (const [id, rect] of strategy.arrange(ctx)) {
      const window = ctx.windows.find((item) => item.id === id);
      if (!window) continue;
      const current = window.rect;
      if (
        current.x === rect.x &&
        current.y === rect.y &&
        current.width === rect.width &&
        current.height === rect.height
      )
        continue;
      window.setGeometry(rect);
    }
  }

  function retileAll(): void {
    for (const output of ura.output.all()) retile(output);
  }

  function outputForWindow(window: WindowHandle): OutputHandle | null {
    return ura.output.get(window.output) ?? ura.output.focused();
  }

  function focusedOutput(): OutputHandle | null {
    const window = ura.window.focused();
    if (window) {
      const output = outputForWindow(window);
      if (output) return output;
    }
    return ura.output.focused();
  }

  function switchLayout(
    output: OutputHandle | null,
    name: string,
    remember: boolean,
  ): void {
    if (!output || !registry[name]) return;
    const key = scopeKey(output);
    const current = layoutFor(output);
    if (remember && current !== name) previous.set(key, current);
    active.set(key, name);
    if (current !== name)
      ura.emit("layout.change", { layout: name, previous: current, scope: key });
    retile(output);
  }

  function cycleLayout(output: OutputHandle | null, step: number): void {
    if (!output) return;
    const current = layoutFor(output);
    const index = config.order.indexOf(current);
    const nextIndex =
      ((index < 0 ? 0 : index) + step + config.order.length) %
      config.order.length;
    switchLayout(output, config.order[nextIndex], true);
  }

  function resizeFocused(direction: "expand" | "shrink", args: unknown): void {
    const output = focusedOutput();
    if (!output) return;
    const strategy = resolveLayout(layoutFor(output), registry);
    if (!strategy.resize) return;
    const step = stepArg(args, config.resize_step);
    const ctx = buildCtx(output);
    if (strategy.resize(ctx, direction === "expand" ? step : -step))
      retile(output);
  }

  function currentFor(output: OutputHandle | null): {
    layout: string;
    scope: string;
  } {
    if (!output) return { layout: config.default, scope: "tag:0" };
    return { layout: layoutFor(output), scope: scopeKey(output) };
  }

  function toggleLayout(name: string): void {
    const output = focusedOutput();
    if (!output) return;
    const key = scopeKey(output);
    if (layoutFor(output) === name)
      switchLayout(output, previous.get(key) ?? config.default, false);
    else switchLayout(output, name, true);
  }

  function focusInDirection(direction: FocusDirection): void {
    const output = focusedOutput();
    if (!output) return;
    const strategy = resolveLayout(layoutFor(output), registry);
    if (strategy.focus) {
      const target = strategy.focus(buildCtx(output), direction);
      if (target) {
        target.focus();
        return;
      }
    }
    focusDirection(ura, direction);
  }

  function swapSlots(key: string, a: number, b: number): void {
    const ids = order.get(key);
    if (!ids || a < 0 || b < 0 || a >= ids.length || b >= ids.length) return;
    const held = ids[a];
    ids[a] = ids[b];
    ids[b] = held;
  }

  function swapWindow(target: FocusDirection | "next" | "prev"): void {
    const output = focusedOutput();
    if (!output) return;
    const ctx = buildCtx(output);
    if (ctx.windows.length < 2 || !ctx.focused) return;
    const ids = ctx.windows.map((window) => window.id);
    const index = ids.indexOf(ctx.focused.id);
    if (index < 0) return;
    let other = -1;
    if (target === "next") {
      other = (index + 1) % ids.length;
    } else if (target === "prev") {
      other = (index - 1 + ids.length) % ids.length;
    } else {
      const neighbor = findNeighbor(ctx.windows, ctx.focused, target);
      if (neighbor) other = ids.indexOf(neighbor.id);
      // Overlapping windows (monocle) have no geometric neighbor;
      // fall back to the previous/next slot in the order list.
      if (other < 0)
        other =
          target === "left" || target === "up"
            ? (index - 1 + ids.length) % ids.length
            : (index + 1) % ids.length;
    }
    if (other === index) return;
    swapSlots(ctx.key, index, other);
    retile(output);
  }

  function promoteWindow(): void {
    const output = focusedOutput();
    if (!output) return;
    const ctx = buildCtx(output);
    if (ctx.windows.length < 2 || !ctx.focused) return;
    const ids = ctx.windows.map((window) => window.id);
    const index = ids.indexOf(ctx.focused.id);
    if (index < 0) return;
    if (index === 0) {
      // Already in the master slot: swap with the second window
      // (classic dwm zoom toggle).
      swapSlots(ctx.key, 0, 1);
    } else {
      ids.splice(index, 1);
      ids.unshift(ctx.focused.id);
      order.set(ctx.key, ids);
    }
    retile(output);
  }

  function dispatchAction(action: string, args?: unknown): boolean {
    const output = focusedOutput();
    if (!output) return false;
    const strategy = resolveLayout(layoutFor(output), registry);
    const handler = strategy.actions?.[action];
    if (!handler) return false;
    if (handler(buildCtx(output), args) === true) retile(output);
    return true;
  }

  function registerStrategy(
    strategy: LayoutStrategy<any>,
    cfg?: Record<string, unknown>,
  ): void {
    registry[strategy.name] = strategy;
    layoutConfigs.delete(strategy.name);
    if (cfg)
      layoutConfigs.set(strategy.name, {
        ...(strategy.defaults ?? {}),
        ...cfg,
      });
    retileAll();
  }

  const controller: LayoutsController = {
    set: (name) => switchLayout(focusedOutput(), name, true),
    next: () => cycleLayout(focusedOutput(), 1),
    prev: () => cycleLayout(focusedOutput(), -1),
    toggle: toggleLayout,
    current: () => currentFor(focusedOutput()),
    expand: (step) =>
      resizeFocused("expand", step === undefined ? undefined : { step }),
    shrink: (step) =>
      resizeFocused("shrink", step === undefined ? undefined : { step }),
    focus: focusInDirection,
    swap: swapWindow,
    promote: promoteWindow,
    cycleColumnWidth: () => {
      dispatchAction("cycle_column_width");
    },
    centerColumn: () => {
      dispatchAction("center_column");
    },
    dispatch: (action, args) => dispatchAction(action, args),
    register: registerStrategy,
  };

  ura.on([...RETILE_EVENTS], (data: unknown, eventName: string) => {
    const id = (data as { id?: unknown } | null)?.id;
    if (eventName === "window.focus") {
      if (typeof id !== "number") return;
      const window = ura.window.get(id);
      const output = window ? outputForWindow(window) : null;
      if (
        output &&
        resolveLayout(layoutFor(output), registry).focus_tracks_viewport
      )
        retile(output);
      return;
    }
    if (typeof id === "number") {
      if (eventName.startsWith("output.")) {
        const output = ura.output.get(id);
        if (output) {
          retile(output);
          return;
        }
      } else {
        const window = ura.window.get(id);
        const output = window ? outputForWindow(window) : null;
        if (output) {
          retile(output);
          return;
        }
      }
    }
    retileAll();
  });

  ura.registerCommand("layout.set", {
    description: "Switch the active layout",
    handler: (args: unknown) => {
      const name = nameArg(args);
      if (name) controller.set(name);
    },
  });
  ura.registerCommand("layout.next", {
    description: "Cycle to the next layout",
    handler: () => controller.next(),
  });
  ura.registerCommand("layout.prev", {
    description: "Cycle to the previous layout",
    handler: () => controller.prev(),
  });
  ura.registerCommand("layout.toggle", {
    description: "Toggle a layout and restore the previous one",
    handler: (args: unknown) => {
      const name = nameArg(args);
      if (name) controller.toggle(name);
    },
  });
  ura.registerCommand("layout.current", {
    description: "Report the active layout for the focused output",
    handler: () => controller.current(),
  });
  ura.registerCommand("layout.expand", {
    description: "Give the focused window more space",
    handler: (args: unknown) => resizeFocused("expand", args),
  });
  ura.registerCommand("layout.shrink", {
    description: "Give the focused window less space",
    handler: (args: unknown) => resizeFocused("shrink", args),
  });
  ura.registerCommand("layout.swap_left", {
    description: "Swap the focused window with the window to its left",
    handler: () => controller.swap("left"),
  });
  ura.registerCommand("layout.swap_right", {
    description: "Swap the focused window with the window to its right",
    handler: () => controller.swap("right"),
  });
  ura.registerCommand("layout.swap_up", {
    description: "Swap the focused window with the window above it",
    handler: () => controller.swap("up"),
  });
  ura.registerCommand("layout.swap_down", {
    description: "Swap the focused window with the window below it",
    handler: () => controller.swap("down"),
  });
  ura.registerCommand("layout.swap_next", {
    description: "Swap the focused window with the next window in order",
    handler: () => controller.swap("next"),
  });
  ura.registerCommand("layout.swap_prev", {
    description: "Swap the focused window with the previous window in order",
    handler: () => controller.swap("prev"),
  });
  ura.registerCommand("layout.promote", {
    description: "Move the focused window to the master slot",
    handler: () => controller.promote(),
  });
  ura.registerCommand("layout.cycle_column_width", {
    description: "Cycle the focused column width through the presets",
    handler: () => controller.dispatch("cycle_column_width"),
  });
  ura.registerCommand("layout.center_column", {
    description: "Center the focused column in the viewport",
    handler: () => controller.dispatch("center_column"),
  });
  ura.registerCommand("layout.dispatch", {
    description: "Invoke a named action on the active layout strategy",
    handler: (args: unknown) => {
      const parsed = dispatchArg(args);
      return parsed ? controller.dispatch(parsed.action, parsed.args) : false;
    },
  });

  if (config.focus_commands) {
    for (const direction of ["left", "right", "up", "down"] as const) {
      ura.registerCommand(`layout.focus_${direction}`, {
        description: `Focus the nearest window to the ${direction}`,
        handler: () => controller.focus(direction),
      });
    }
  }

  const globalActions: {
    action: LayoutAction;
    run: () => void;
    description: string;
  }[] = [
    { action: "next", run: () => controller.next(), description: "Cycle to the next layout" },
    { action: "prev", run: () => controller.prev(), description: "Cycle to the previous layout" },
    { action: "expand", run: () => controller.expand(), description: "Give the focused window more space" },
    { action: "shrink", run: () => controller.shrink(), description: "Give the focused window less space" },
    { action: "promote", run: () => controller.promote(), description: "Move the focused window to the master slot" },
    { action: "focus_left", run: () => controller.focus("left"), description: "Focus the nearest window to the left" },
    { action: "focus_right", run: () => controller.focus("right"), description: "Focus the nearest window to the right" },
    { action: "focus_up", run: () => controller.focus("up"), description: "Focus the nearest window above" },
    { action: "focus_down", run: () => controller.focus("down"), description: "Focus the nearest window below" },
    { action: "swap_left", run: () => controller.swap("left"), description: "Swap the focused window with the window to its left" },
    { action: "swap_right", run: () => controller.swap("right"), description: "Swap the focused window with the window to its right" },
    { action: "swap_up", run: () => controller.swap("up"), description: "Swap the focused window with the window above it" },
    { action: "swap_down", run: () => controller.swap("down"), description: "Swap the focused window with the window below it" },
    { action: "swap_next", run: () => controller.swap("next"), description: "Swap the focused window with the next window in order" },
    { action: "swap_prev", run: () => controller.swap("prev"), description: "Swap the focused window with the previous window in order" },
    { action: "cycle_column_width", run: () => controller.dispatch("cycle_column_width"), description: "Cycle the focused column width through the presets" },
    { action: "center_column", run: () => controller.dispatch("center_column"), description: "Center the focused column in the viewport" },
  ];

  if (options.keybinds) {
    for (const { action, run, description } of globalActions) {
      const combos = options.keybinds[action];
      if (!combos) continue;
      for (const combo of Array.isArray(combos) ? combos : [combos])
        ura.registerKeybind(combo, run, { description });
    }
  }

  // Per-layout keybinds: one underlying registration per unique chord,
  // dispatched at trigger time by the focused output's active layout.
  // An action name resolves to the active strategy's actions first,
  // then to a built-in global action (promote, next, ...); chords the
  // active layout did not bind do nothing.
  {
    const byChord = new Map<string, Map<string, string>>();
    for (const name of Object.keys(registry)) {
      const kb = layoutBlock(name).keybinds;
      if (kb === null || typeof kb !== "object") continue;
      for (const [action, combos] of Object.entries(
        kb as Record<string, string | string[]>,
      ))
        for (const combo of Array.isArray(combos) ? combos : [combos]) {
          let perLayout = byChord.get(combo);
          if (!perLayout) {
            perLayout = new Map();
            byChord.set(combo, perLayout);
          }
          perLayout.set(name, action);
        }
    }
    for (const [combo, perLayout] of byChord) {
      const description = [...perLayout.entries()]
        .map(([layout, action]) => `${layout}:${action}`)
        .join(", ");
      ura.registerKeybind(
        combo,
        () => {
          const output = focusedOutput();
          if (!output) return;
          const action = perLayout.get(layoutFor(output));
          if (!action) return;
          if (dispatchAction(action)) return;
          globalActions.find((binding) => binding.action === action)?.run();
        },
        { description },
      );
    }
  }

  ura.onDispose(() => {
    active.clear();
    previous.clear();
    order.clear();
    strategyStateBag.clear();
  });

  retileAll();
  return controller;
}

