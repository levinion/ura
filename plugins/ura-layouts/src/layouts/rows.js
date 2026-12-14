// @ts-check

import { EXPAND_DESCRIPTION, FractionStore, PROMOTE_DESCRIPTION, SHRINK_DESCRIPTION, promoteAction, stepArg, strategyState } from "./shared.js";
function resizeRows(ctx, delta) {
    if (!ctx.focused)
        return false;
    const fractions = strategyState(ctx, "rows", () => new FractionStore());
    return fractions.transfer(ctx.key, ctx.windows.map((window) => window.id), ctx.focused.id, delta, ctx.options.min_fraction);
}
/** Horizontal rows with per-window resizable height fractions. */
export const rows = {
    name: "rows",
    arrange(ctx) {
        const rects = new Map();
        if (ctx.windows.length === 0)
            return rects;
        const fractions = strategyState(ctx, "rows", () => new FractionStore());
        const map = fractions.fractions(ctx.key, ctx.windows.map((window) => window.id));
        const gap = Math.max(0, ctx.inner);
        const available = Math.max(0, ctx.area.height - gap * (ctx.windows.length - 1));
        let y = ctx.area.y;
        for (const window of ctx.windows) {
            const height = available * (map.get(window.id) ?? 0);
            rects.set(window.id, {
                x: Math.round(ctx.area.x),
                y: Math.round(y),
                width: Math.round(ctx.area.width),
                height: Math.round(height),
            });
            y += height + gap;
        }
        return rects;
    },
    actions: {
        expand(ctx, args) {
            return resizeRows(ctx, stepArg(ctx, args));
        },
        shrink(ctx, args) {
            return resizeRows(ctx, -stepArg(ctx, args));
        },
        promote: promoteAction,
    },
    action_descriptions: {
        expand: EXPAND_DESCRIPTION,
        shrink: SHRINK_DESCRIPTION,
        promote: PROMOTE_DESCRIPTION,
    },
};
