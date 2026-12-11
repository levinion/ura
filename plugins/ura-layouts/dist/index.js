import { focusDirection } from "./focus.js";
import { areaFor } from "./layouts/shared.js";
import { builtinLayouts, resolveLayout } from "./layouts/index.js";
export { directionalFocus, focusDirection } from "./focus.js";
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
const DEFAULT_ORDER = ["tiling", "master_stack", "monocle", "floating"];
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
export default function layouts(ura, options = {}) {
    const registry = {
        ...builtinLayouts,
        ...options.custom,
    };
    const known = (name) => name !== undefined && registry[name] !== undefined;
    const config = {
        default: known(options.default) ? options.default : "tiling",
        order: options.order?.filter((name) => registry[name] !== undefined).length
            ? options.order.filter((name) => registry[name] !== undefined)
            : [...DEFAULT_ORDER],
        scope: options.scope === "output" ? "output" : "tag",
        inner: Math.max(0, options.inner ?? 10),
        outer: options.outer ?? 10,
        master_ratio: options.master_ratio ?? 0.55,
        resize_step: options.resize_step ?? 0.05,
        min_fraction: options.min_fraction ?? 0.1,
        column_width: options.column_width ?? 0.5,
        focus_commands: options.focus_commands ?? true,
    };
    const active = new Map();
    const previous = new Map();
    const strategyStateBag = new Map();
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
        return ura.window
            .all()
            .filter((window) => window.mapped &&
            !window.floating &&
            !window.fullscreen &&
            window.tags.some((tag) => output.tags.includes(tag)));
    }
    function buildCtx(output, event) {
        return {
            ura,
            output,
            event,
            area: areaFor(output.usable, config.outer),
            usable: output.usable,
            inner: config.inner,
            windows: visibleWindows(output),
            focused: ura.window.focused(),
            key: scopeKey(output),
            state: strategyStateBag,
            options: config,
        };
    }
    function retile(output, event) {
        if (!output)
            return;
        const strategy = resolveLayout(layoutFor(output), registry);
        const ctx = buildCtx(output, event);
        for (const [id, rect] of strategy.arrange(ctx)) {
            const window = ctx.windows.find((item) => item.id === id);
            if (!window)
                continue;
            const current = window.rect;
            if (current.x === rect.x &&
                current.y === rect.y &&
                current.width === rect.width &&
                current.height === rect.height)
                continue;
            window.setGeometry(rect);
        }
    }
    function retileAll(event) {
        for (const output of ura.output.all())
            retile(output, event);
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
    ura.on([...RETILE_EVENTS], (data, eventName) => {
        const id = data?.id;
        if (eventName === "window.focus") {
            if (typeof id !== "number")
                return;
            const window = ura.window.get(id);
            const output = window ? outputForWindow(window) : null;
            if (output &&
                resolveLayout(layoutFor(output), registry).focus_tracks_viewport)
                retile(output, eventName);
            return;
        }
        if (typeof id === "number") {
            if (eventName.startsWith("output.")) {
                const output = ura.output.get(id);
                if (output) {
                    retile(output, eventName);
                    return;
                }
            }
            else {
                const window = ura.window.get(id);
                const output = window ? outputForWindow(window) : null;
                if (output) {
                    retile(output, eventName);
                    return;
                }
            }
        }
        retileAll(eventName);
    });
    ura.registerCommand("layout.set", {
        description: "Switch the active layout",
        handler: (args) => {
            const name = nameArg(args);
            if (name)
                switchLayout(focusedOutput(), name, true);
        },
    });
    ura.registerCommand("layout.next", {
        description: "Cycle to the next layout",
        handler: () => cycleLayout(focusedOutput(), 1),
    });
    ura.registerCommand("layout.prev", {
        description: "Cycle to the previous layout",
        handler: () => cycleLayout(focusedOutput(), -1),
    });
    ura.registerCommand("layout.toggle", {
        description: "Toggle a layout and restore the previous one",
        handler: (args) => {
            const name = nameArg(args);
            const output = focusedOutput();
            if (!name || !output)
                return;
            const key = scopeKey(output);
            if (layoutFor(output) === name) {
                switchLayout(output, previous.get(key) ?? config.default, false);
            }
            else {
                switchLayout(output, name, true);
            }
        },
    });
    ura.registerCommand("layout.current", {
        description: "Report the active layout for the focused output",
        handler: () => {
            const output = focusedOutput();
            if (!output)
                return { layout: config.default, scope: "tag:0" };
            return { layout: layoutFor(output), scope: scopeKey(output) };
        },
    });
    ura.registerCommand("layout.expand", {
        description: "Give the focused window more space",
        handler: (args) => resizeFocused("expand", args),
    });
    ura.registerCommand("layout.shrink", {
        description: "Give the focused window less space",
        handler: (args) => resizeFocused("shrink", args),
    });
    if (config.focus_commands) {
        for (const direction of ["left", "right", "up", "down"]) {
            ura.registerCommand(`layout.focus_${direction}`, {
                description: `Focus the nearest window to the ${direction}`,
                handler: () => focusDirection(ura, direction),
            });
        }
    }
    ura.onDispose(() => {
        active.clear();
        previous.clear();
        strategyStateBag.clear();
    });
    retileAll();
}
