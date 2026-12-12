// @ts-check

/**
 * Lazily create and return the named per-instance state slot for a
 * strategy. The slot lives on `ctx.state`, which the orchestrator owns
 * per `layouts()` mount and clears on dispose.
 */
export function strategyState(ctx, name, create) {
    if (ctx.state.has(name))
        return ctx.state.get(name);
    const created = create();
    ctx.state.set(name, created);
    return created;
}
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
