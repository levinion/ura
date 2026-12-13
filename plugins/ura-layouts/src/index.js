// @ts-check

import { findNeighbor, focusDirection } from "./focus.js";
import { areaFor } from "./layouts/shared.js";
import { builtinLayouts, resolveLayout } from "./layouts/index.js";
export { directionalFocus, findNeighbor, focusDirection } from "./focus.js";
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
];
const DEFAULT_ORDER = ["columns", "master_stack", "monocle"];
function nameArg(args) {
    if (typeof args === "string")
        return args;
    if (Array.isArray(args) && typeof args[0] === "string")
        return args[0];
    if (args !== null &&
        typeof args === "object" &&
        "name" in args &&
        typeof args.name === "string")
        return args.name;
    return undefined;
}
function stepArg(args, fallback) {
    if (Array.isArray(args) && typeof args[0] === "number")
        return args[0];
    if (args !== null &&
        typeof args === "object" &&
        "step" in args &&
        typeof args.step === "number")
        return args.step;
    return fallback;
}
/** Identity helper giving custom layouts precise config typing. */
export function defineLayout(strategy) {
    return strategy;
}
function dispatchArg(args) {
    if (Array.isArray(args) && typeof args[0] === "string")
        return { action: args[0], args: args[1] };
    if (args !== null &&
        typeof args === "object" &&
        "action" in args &&
        typeof args.action === "string")
        return {
            action: args.action,
            args: args.args,
        };
    return undefined;
}
export default function layouts(ura, options = {}) {
    const registry = {
        ...builtinLayouts,
        ...options.custom,
    };
    const known = (name) => name !== undefined && registry[name] !== undefined;
    const config = {
        default: known(options.default) ? options.default : "columns",
        order: options.order?.filter((name) => registry[name] !== undefined).length
            ? options.order.filter((name) => registry[name] !== undefined)
            : [...DEFAULT_ORDER],
        scope: options.scope === "output" ? "output" : "tag",
        inner: Math.max(0, options.inner ?? 10),
        outer: options.outer ?? 10,
        resize_step: options.resize_step ?? 0.05,
        min_fraction: options.min_fraction ?? 0.1,
        focus_commands: options.focus_commands ?? true,
    };
    const active = new Map();
    const previous = new Map();
    const order = new Map();
    const strategyStateBag = new Map();
    const layoutConfigs = new Map();
    function layoutBlock(name) {
        const candidate = options[name] ?? options.layouts?.[name];
        return candidate !== null && typeof candidate === "object"
            ? candidate
            : {};
    }
    // Merged per-layout config: strategy defaults, then the layout's
    // own block (keybinds excluded: they are routing, not strategy
    // config). Cached per layout name.
    function layoutConfigFor(name, strategy) {
        const cached = layoutConfigs.get(name);
        if (cached)
            return cached;
        const merged = { ...(strategy.defaults ?? {}) };
        for (const [key, value] of Object.entries(layoutBlock(name)))
            if (key !== "keybinds")
                merged[key] = value;
        layoutConfigs.set(name, merged);
        return merged;
    }
    function scopeKey(output) {
        if (!output)
            return config.scope === "output" ? "output:0" : "tag:0";
        if (config.scope === "output")
            return `output:${output.id}`;
        return `tag:${output.id}:${output.tags[0] ?? ":1"}`;
    }
    function layoutFor(output) {
        return active.get(scopeKey(output)) ?? config.default;
    }
    function visibleWindows(output) {
        const visible = ura.window
            .all()
            .filter((window) => window.mapped &&
            !window.floating &&
            !window.fullscreen &&
            window.tags.some((tag) => output.tags.includes(tag)));
        // Reconcile the per-scope order list against the visible set:
        // keep user-reordered positions, append newcomers, prune gone
        // windows. Every strategy then arranges in this order.
        const key = scopeKey(output);
        const visibleIds = new Set(visible.map((window) => window.id));
        const reconciled = (order.get(key) ?? []).filter((id) => visibleIds.has(id));
        for (const window of visible)
            if (!reconciled.includes(window.id))
                reconciled.push(window.id);
        order.set(key, reconciled);
        const byId = new Map(visible.map((window) => [window.id, window]));
        return reconciled
            .map((id) => byId.get(id))
            .filter((window) => window !== undefined);
    }
    function buildCtx(output) {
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
            layout: name,
            config: layoutConfigFor(name, strategy),
            state: strategyStateBag,
            options: config,
        };
    }
    function retile(output) {
        if (!output)
            return;
        const strategy = resolveLayout(layoutFor(output), registry);
        const ctx = buildCtx(output);
        for (const [id, entry] of strategy.arrange(ctx)) {
            // Entries are either a plain Rect or { rect, animation } for
            // per-window animation control.
            const wrapped = entry !== null && typeof entry === "object" && "rect" in entry;
            const rect = wrapped ? entry.rect : entry;
            const animation = wrapped ? entry.animation : undefined;
            const window = ctx.windows.find((item) => item.id === id);
            if (!window)
                continue;
            const current = window.rect;
            if (current.x === rect.x &&
                current.y === rect.y &&
                current.width === rect.width &&
                current.height === rect.height)
                continue;
            if (options.apply)
                options.apply(window, rect, ctx, animation);
            else if (animation)
                window.setGeometry(rect, animation);
            else
                window.setGeometry(rect);
        }
    }
    function retileAll() {
        for (const output of ura.output.all())
            retile(output);
    }
    function outputForWindow(window) {
        return ura.output.get(window.output) ?? ura.output.focused();
    }
    function focusedOutput() {
        const window = ura.window.focused();
        if (window) {
            const output = outputForWindow(window);
            if (output)
                return output;
        }
        return ura.output.focused();
    }
    function switchLayout(output, name, remember) {
        if (!output || !registry[name])
            return;
        const key = scopeKey(output);
        const current = layoutFor(output);
        if (remember && current !== name)
            previous.set(key, current);
        active.set(key, name);
        if (current !== name)
            ura.emit("layout.change", { layout: name, previous: current, scope: key });
        retile(output);
    }
    function cycleLayout(output, step) {
        if (!output)
            return;
        const current = layoutFor(output);
        const index = config.order.indexOf(current);
        const nextIndex = ((index < 0 ? 0 : index) + step + config.order.length) %
            config.order.length;
        switchLayout(output, config.order[nextIndex], true);
    }
    function resizeFocused(direction, args) {
        const output = focusedOutput();
        if (!output)
            return;
        const strategy = resolveLayout(layoutFor(output), registry);
        if (!strategy.resize)
            return;
        const step = stepArg(args, config.resize_step);
        const ctx = buildCtx(output);
        if (strategy.resize(ctx, direction === "expand" ? step : -step))
            retile(output);
    }
    function currentFor(output) {
        if (!output)
            return { layout: config.default, scope: "tag:0" };
        return { layout: layoutFor(output), scope: scopeKey(output) };
    }
    function toggleLayout(name) {
        const output = focusedOutput();
        if (!output)
            return;
        const key = scopeKey(output);
        if (layoutFor(output) === name)
            switchLayout(output, previous.get(key) ?? config.default, false);
        else
            switchLayout(output, name, true);
    }
    function focusInDirection(direction) {
        const output = focusedOutput();
        if (!output)
            return;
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
    function swapSlots(key, a, b) {
        const ids = order.get(key);
        if (!ids || a < 0 || b < 0 || a >= ids.length || b >= ids.length)
            return;
        const held = ids[a];
        ids[a] = ids[b];
        ids[b] = held;
    }
    function swapWindow(target) {
        const output = focusedOutput();
        if (!output)
            return;
        const ctx = buildCtx(output);
        if (ctx.windows.length < 2 || !ctx.focused)
            return;
        const ids = ctx.windows.map((window) => window.id);
        const index = ids.indexOf(ctx.focused.id);
        if (index < 0)
            return;
        let other = -1;
        if (target === "next") {
            other = (index + 1) % ids.length;
        }
        else if (target === "prev") {
            other = (index - 1 + ids.length) % ids.length;
        }
        else {
            const neighbor = findNeighbor(ctx.windows, ctx.focused, target);
            if (neighbor)
                other = ids.indexOf(neighbor.id);
            // Overlapping windows (monocle) have no geometric neighbor;
            // fall back to the previous/next slot in the order list.
            if (other < 0)
                other =
                    target === "left" || target === "up"
                        ? (index - 1 + ids.length) % ids.length
                        : (index + 1) % ids.length;
        }
        if (other === index)
            return;
        swapSlots(ctx.key, index, other);
        retile(output);
    }
    function promoteWindow() {
        const output = focusedOutput();
        if (!output)
            return;
        const ctx = buildCtx(output);
        if (ctx.windows.length < 2 || !ctx.focused)
            return;
        const ids = ctx.windows.map((window) => window.id);
        const index = ids.indexOf(ctx.focused.id);
        if (index < 0)
            return;
        if (index === 0) {
            // Already in the master slot: swap with the second window
            // (classic dwm zoom toggle).
            swapSlots(ctx.key, 0, 1);
        }
        else {
            ids.splice(index, 1);
            ids.unshift(ctx.focused.id);
            order.set(ctx.key, ids);
        }
        retile(output);
    }
    function dispatchAction(action, args) {
        const output = focusedOutput();
        if (!output)
            return false;
        const strategy = resolveLayout(layoutFor(output), registry);
        const handler = strategy.actions?.[action];
        if (!handler)
            return false;
        if (handler(buildCtx(output), args) === true)
            retile(output);
        return true;
    }
    function registerStrategy(strategy, cfg) {
        registry[strategy.name] = strategy;
        layoutConfigs.delete(strategy.name);
        if (cfg)
            layoutConfigs.set(strategy.name, {
                ...(strategy.defaults ?? {}),
                ...cfg,
            });
        retileAll();
    }
    const controller = {
        setLayout: (name) => switchLayout(focusedOutput(), name, true),
        shiftLayout: (delta) => cycleLayout(focusedOutput(), delta),
        nextLayout: () => cycleLayout(focusedOutput(), 1),
        prevLayout: () => cycleLayout(focusedOutput(), -1),
        toggleLayout: toggleLayout,
        currentLayout: () => currentFor(focusedOutput()),
        listLayouts: () => [...config.order],
        expand: (step) => resizeFocused("expand", step === undefined ? undefined : { step }),
        shrink: (step) => resizeFocused("shrink", step === undefined ? undefined : { step }),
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
    ura.on([...RETILE_EVENTS], (data, eventName) => {
        const id = data?.id;
        if (eventName === "window.focus") {
            if (typeof id !== "number")
                return;
            const window = ura.window.get(id);
            const output = window ? outputForWindow(window) : null;
            if (output &&
                resolveLayout(layoutFor(output), registry).focus_tracks_viewport)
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
            }
            else {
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
    // Single declarative table behind the layout.* commands and the
    // global-action keybinds: one entry per action with its command
    // name, description, and controller invocation. Entries without an
    // `action` are command-only (set/toggle/current/dispatch); entries
    // with `focusCommand` are only registered when focus_commands is on.
    const actionTable = [
        { command: "layout.set", description: "Switch the active layout",
          run: (ctl, args) => { const name = nameArg(args); if (name) ctl.setLayout(name); } },
        { action: "next", command: "layout.next", description: "Cycle to the next layout",
          run: (ctl) => ctl.nextLayout() },
        { action: "prev", command: "layout.prev", description: "Cycle to the previous layout",
          run: (ctl) => ctl.prevLayout() },
        { command: "layout.toggle", description: "Toggle a layout and restore the previous one",
          run: (ctl, args) => { const name = nameArg(args); if (name) ctl.toggleLayout(name); } },
        { command: "layout.current", description: "Report the active layout for the focused output",
          run: (ctl) => ctl.currentLayout() },
        { command: "layout.list", description: "List available layouts",
          run: (ctl) => ctl.listLayouts() },
        { action: "expand", command: "layout.expand", description: "Give the focused window more space",
          run: (_ctl, args) => resizeFocused("expand", args) },
        { action: "shrink", command: "layout.shrink", description: "Give the focused window less space",
          run: (_ctl, args) => resizeFocused("shrink", args) },
        { action: "promote", command: "layout.promote", description: "Move the focused window to the master slot",
          run: (ctl) => ctl.promote() },
        { action: "focus_left", command: "layout.focus_left", description: "Focus the nearest window to the left",
          run: (ctl) => ctl.focus("left"), focusCommand: true },
        { action: "focus_right", command: "layout.focus_right", description: "Focus the nearest window to the right",
          run: (ctl) => ctl.focus("right"), focusCommand: true },
        { action: "focus_up", command: "layout.focus_up", description: "Focus the nearest window above",
          run: (ctl) => ctl.focus("up"), focusCommand: true },
        { action: "focus_down", command: "layout.focus_down", description: "Focus the nearest window below",
          run: (ctl) => ctl.focus("down"), focusCommand: true },
        { action: "swap_left", command: "layout.swap_left", description: "Swap the focused window with the window to its left",
          run: (ctl) => ctl.swap("left") },
        { action: "swap_right", command: "layout.swap_right", description: "Swap the focused window with the window to its right",
          run: (ctl) => ctl.swap("right") },
        { action: "swap_up", command: "layout.swap_up", description: "Swap the focused window with the window above it",
          run: (ctl) => ctl.swap("up") },
        { action: "swap_down", command: "layout.swap_down", description: "Swap the focused window with the window below it",
          run: (ctl) => ctl.swap("down") },
        { action: "swap_next", command: "layout.swap_next", description: "Swap the focused window with the next window in order",
          run: (ctl) => ctl.swap("next") },
        { action: "swap_prev", command: "layout.swap_prev", description: "Swap the focused window with the previous window in order",
          run: (ctl) => ctl.swap("prev") },
        { action: "cycle_column_width", command: "layout.cycle_column_width", description: "Cycle the focused column width through the presets",
          run: (ctl) => ctl.dispatch("cycle_column_width") },
        { action: "center_column", command: "layout.center_column", description: "Center the focused column in the viewport",
          run: (ctl) => ctl.dispatch("center_column") },
        { command: "layout.dispatch", description: "Invoke a named action on the active layout strategy",
          run: (ctl, args) => { const parsed = dispatchArg(args); return parsed ? ctl.dispatch(parsed.action, parsed.args) : false; } },
    ];
    for (const entry of actionTable) {
        if (entry.focusCommand && !config.focus_commands)
            continue;
        ura.registerCommand(entry.command, {
            description: entry.description,
            handler: (args) => entry.run(controller, args),
        });
    }
    const globalActions = actionTable
        .filter((entry) => entry.action)
        .map((entry) => ({
            action: entry.action,
            run: () => entry.run(controller),
            description: entry.description,
        }));
    if (options.keybinds) {
        for (const { action, run, description } of globalActions) {
            const combos = options.keybinds[action];
            if (!combos)
                continue;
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
        const byChord = new Map();
        for (const name of Object.keys(registry)) {
            const kb = layoutBlock(name).keybinds;
            if (kb === null || typeof kb !== "object")
                continue;
            for (const [action, combos] of Object.entries(kb))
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
            ura.registerKeybind(combo, () => {
                const output = focusedOutput();
                if (!output)
                    return;
                const action = perLayout.get(layoutFor(output));
                if (!action)
                    return;
                if (dispatchAction(action))
                    return;
                globalActions.find((binding) => binding.action === action)?.run();
            }, { description });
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
