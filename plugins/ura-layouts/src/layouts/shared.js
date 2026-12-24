// @ts-check

export const DEFAULT_RESIZE_STEP = 0.05;
export const DEFAULT_MIN_FRACTION = 0.1;
export const LAYOUT_DEFAULTS = Object.freeze({
    resize_step: DEFAULT_RESIZE_STEP,
    min_fraction: DEFAULT_MIN_FRACTION,
});

export function outerEdges(outer) {
    if (typeof outer === "number")
        return { top: outer, right: outer, bottom: outer, left: outer };
    return {
        top: outer?.top ?? 0,
        right: outer?.right ?? 0,
        bottom: outer?.bottom ?? 0,
        left: outer?.left ?? 0,
    };
}

export function areaFor(usable, outer) {
    const edges = outerEdges(outer);
    return {
        x: usable.x + edges.left,
        y: usable.y + edges.top,
        width: Math.max(0, usable.width - edges.left - edges.right),
        height: Math.max(0, usable.height - edges.top - edges.bottom),
    };
}

/** Per-scope normalized fraction assignments with even rebalancing. */
export class FractionStore {
    scopes = new Map();

    mapFor(key) {
        let map = this.scopes.get(key);
        if (!map) {
            map = new Map();
            this.scopes.set(key, map);
        }
        return map;
    }

    fractions(key, ids) {
        const map = this.mapFor(key);
        for (const id of [...map.keys()])
            if (!ids.includes(id))
                map.delete(id);
        for (const id of ids) {
            if (map.has(id))
                continue;
            const count = map.size;
            const scale = count / (count + 1);
            for (const [existing, value] of map)
                map.set(existing, value * scale);
            map.set(id, 1 / (count + 1));
        }
        let total = 0;
        for (const value of map.values())
            total += value;
        if (total > 0)
            for (const [id, value] of map)
                map.set(id, value / total);
        return map;
    }

    /** Transfer fraction between the focused entry and its next neighbor. */
    transfer(key, ids, focusedId, delta, minFraction) {
        const count = ids.length;
        if (count <= 1)
            return false;
        const index = ids.indexOf(focusedId);
        if (index < 0)
            return false;
        const neighborId = ids[index + 1 < count ? index + 1 : index - 1];
        const map = this.fractions(key, ids);
        const focused = map.get(focusedId) ?? 0;
        const neighbor = map.get(neighborId) ?? 0;
        const pair = focused + neighbor;
        const min = Math.max(0.01, Math.min(0.49, minFraction));
        const lower = Math.max(min, pair - (1 - min * (count - 2)));
        const upper = Math.min(1 - min * (count - 1), pair - min);
        if (lower >= upper)
            return false;
        const target = Math.min(upper, Math.max(lower, focused + delta));
        map.set(focusedId, target);
        map.set(neighborId, pair - target);
        return true;
    }
}

export const PROMOTE_DESCRIPTION = "Move the focused window to the master slot";
export const EXPAND_DESCRIPTION = "Give the focused window more space";
export const SHRINK_DESCRIPTION = "Give the focused window less space";

/** Resolve an action step argument (number, [number], or { step }). */
export function stepArg(ctx, args) {
    if (typeof args === "number")
        return args;
    if (Array.isArray(args) && typeof args[0] === "number")
        return args[0];
    if (args !== null &&
        typeof args === "object" &&
        typeof args.step === "number")
        return args.step;
    const fallback = ctx.config?.resize_step;
    return typeof fallback === "number" && Number.isFinite(fallback)
        ? fallback
        : DEFAULT_RESIZE_STEP;
}

export function minFractionFor(ctx) {
    const value = ctx.config?.min_fraction;
    return typeof value === "number" && Number.isFinite(value)
        ? value
        : DEFAULT_MIN_FRACTION;
}

/**
 * dwm-zoom promote: move the focused window before the first
 * visible tiled window, or swap slots 0/1 when already first.
 */
export function promoteAction(ctx) {
    if (!ctx.focused || ctx.windows.length < 2)
        return false;
    const ids = ctx.windows.map((window) => window.id);
    const index = ids.indexOf(ctx.focused.id);
    if (index < 0)
        return false;
    if (index === 0)
        ctx.swap(ids[0], ids[1]);
    else
        ctx.moveBefore(ctx.focused.id, ids[0]);
    return true;
}
