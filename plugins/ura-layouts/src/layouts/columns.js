// @ts-check

import { FractionStore, strategyState } from "./shared.js";
/** Vertical columns with per-window resizable width fractions. */
export const columns = {
    name: "columns",
    arrange(ctx) {
        const rects = new Map();
        if (ctx.windows.length === 0)
            return rects;
        const fractions = strategyState(ctx, "columns", () => new FractionStore());
        const map = fractions.fractions(ctx.key, ctx.windows.map((window) => window.id));
        const gap = Math.max(0, ctx.inner);
        const available = Math.max(0, ctx.area.width - gap * (ctx.windows.length - 1));
        let x = ctx.area.x;
        for (const window of ctx.windows) {
            const width = available * (map.get(window.id) ?? 0);
            rects.set(window.id, {
                x: Math.round(x),
                y: Math.round(ctx.area.y),
                width: Math.round(width),
                height: Math.round(ctx.area.height),
            });
            x += width + gap;
        }
        return rects;
    },
    resize(ctx, delta) {
        if (!ctx.focused)
            return false;
        const fractions = strategyState(ctx, "columns", () => new FractionStore());
        return fractions.transfer(ctx.key, ctx.windows.map((window) => window.id), ctx.focused.id, delta, ctx.options.min_fraction);
    },
};
