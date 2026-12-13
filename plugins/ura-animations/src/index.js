// @ts-check

import { easings } from "./easings.js";
import { resolveStyle } from "./styles/index.js";
export { easings } from "./easings.js";
/** Identity helper for typed custom transition styles. */
export function defineStyle(strategy) {
    return strategy;
}
function resolveCategory(defaults, value, globalEnabled) {
    if (value === false)
        return { ...defaults, enabled: false };
    const overrides = value ?? {};
    return {
        ...defaults,
        ...overrides,
        enabled: globalEnabled && (overrides.enabled ?? defaults.enabled ?? globalEnabled),
    };
}
export default function animations(ura, options = {}) {
    const global = {
        enabled: options.enabled ?? true,
        slowdown: Math.max(0, options.slowdown ?? 1),
        duration: Math.max(0, options.duration ?? 200),
        easing: (options.easing ?? easings.easeOutCubic),
    };
    // A category may also be a resolver function called with a typed
    // context on every transition; config resolution then uses defaults.
    const openResolver = typeof options.window_open === "function" ? options.window_open : null;
    const moveResolver = typeof options.window_move === "function" ? options.window_move : null;
    const closeResolver = typeof options.window_close === "function" ? options.window_close : null;
    const open = resolveCategory({ enabled: true, style: "popin", scale: 0.88, fade: true }, openResolver ? undefined : options.window_open, global.enabled);
    const move = resolveCategory({ enabled: true }, moveResolver ? undefined : options.window_move, global.enabled);
    const close = resolveCategory({ enabled: true, style: "fade", fade: true }, closeResolver ? undefined : options.window_close, global.enabled);
    const styles = {
        ...options.styles,
    };
    // Windows that already opened before this scope registered (e.g. layouts
    // was used first) count as seen, so the open animation fires at most once
    // per new window regardless of registration order.
    const seen = new Set(ura.window
        .all()
        .filter((window) => window.mapped)
        .map((window) => window.id));
    function baseFor(settings) {
        return {
            duration: Math.max(0, Math.round((settings.duration ?? global.duration) * global.slowdown)),
            easing: settings.easing ?? global.easing,
        };
    }
    ura.registerTransition((context) => {
        if (!global.enabled)
            return undefined;
        const window = context.window;
        if (!seen.has(window.id)) {
            seen.add(window.id);
            if (openResolver) {
                const opened = openResolver({ window, to: context.to, base: baseFor(open) });
                if (opened)
                    return opened;
            }
            else if (open.enabled) {
                const opened = resolveStyle(open.style, styles).open(context.to, open, baseFor(open), window);
                if (opened)
                    return opened;
            }
        }
        if (moveResolver) {
            const moved = moveResolver({ window, from: window.rect, to: context.to, kind: context.kind, base: baseFor(move) });
            if (moved)
                return moved;
        }
        else if (move.enabled && move.style) {
            const moved = resolveStyle(move.style, styles).move?.({ window, from: window.rect, to: context.to, kind: context.kind, settings: move, base: baseFor(move) });
            if (moved)
                return moved;
        }
        if (!move.enabled)
            return undefined;
        return baseFor(move);
    });
    ura.on("window.map", (event) => {
        const id = event.id;
        // Re-maps after a tag switch are not fresh opens: mark seen
        // and skip the open animation.
        if (event.initial === false) {
            seen.add(id);
            return;
        }
        if (seen.has(id))
            return;
        seen.add(id);
        if (!global.enabled || (!openResolver && !open.enabled))
            return;
        const window = ura.window.get(id);
        if (!window)
            return;
        const to = window.rect;
        const opened = openResolver
            ? openResolver({ window, to, base: baseFor(open) })
            : resolveStyle(open.style, styles).open(to, open, baseFor(open), window);
        if (opened)
            window.setGeometry(to, opened);
    });
    ura.on("window.pre_unmap", (event) => {
        // Tag switches hide and re-show the window; that is neither a
        // close nor a fresh open, so keep it seen and stay silent.
        if (event.tag_switch === true)
            return;
        const id = event.id;
        seen.delete(id);
        if (!global.enabled || (!closeResolver && !close.enabled))
            return;
        const window = ura.window.get(id);
        if (!window)
            return;
        const from = window.rect;
        const base = baseFor(close);
        const closed = closeResolver
            ? closeResolver({ window, from, base })
            : resolveStyle(close.style, styles).close(from, close, base, window);
        if (!closed?.from)
            return;
        const dest = closed.from;
        window.setGeometry(dest, {
            duration: closed.duration ?? base.duration,
            easing: closed.easing ?? base.easing,
            ...(closed.opacity === undefined ? {} : { opacity: closed.opacity }),
            ...(closed.rotation === undefined
                ? {}
                : { rotation: closed.rotation }),
        });
    });
    ura.on("window.close", (data) => {
        seen.delete(data.id);
    });
    ura.on("window.unmap", (data) => {
        if (data.tag_switch !== true)
            seen.delete(data.id);
    });
    ura.onDispose(() => {
        seen.clear();
    });
    if (options.keybinds?.toggle) {
        const toggle = options.keybinds.toggle;
        for (const combo of Array.isArray(toggle) ? toggle : [toggle])
            ura.registerKeybind(combo, () => {
                global.enabled = !global.enabled;
            }, { description: "Toggle animations" });
    }
    return {
        isEnabled: () => global.enabled,
        setEnabled: (flag) => {
            global.enabled = Boolean(flag);
        },
        setSlowdown: (factor) => {
            global.slowdown = Math.max(0, factor);
        },
        registerStyle: (name, style) => {
            styles[name] = style;
        },
    };
}
