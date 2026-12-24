// @ts-check

import { EXPAND_DESCRIPTION, FractionStore, LAYOUT_DEFAULTS, PROMOTE_DESCRIPTION, SHRINK_DESCRIPTION, minFractionFor, promoteAction, stepArg } from "./shared.js";

/** Horizontal rows with per-window resizable height fractions. */
export const rows = {
    name: "rows",
    defaults: { ...LAYOUT_DEFAULTS },
    create() {
        const fractions = new FractionStore();
        const resize = (ctx, delta) => {
            if (!ctx.focused)
                return false;
            return fractions.transfer(
                ctx.key,
                ctx.windows.map((window) => window.id),
                ctx.focused.id,
                delta,
                minFractionFor(ctx),
            );
        };
        return {
            arrange(ctx) {
                const rects = new Map();
                if (ctx.windows.length === 0)
                    return rects;
                const map = fractions.fractions(
                    ctx.key,
                    ctx.windows.map((window) => window.id),
                );
                const gap = Math.max(0, ctx.inner);
                const available = Math.max(
                    0,
                    ctx.area.height - gap * (ctx.windows.length - 1),
                );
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
                expand: {
                    description: EXPAND_DESCRIPTION,
                    run: (ctx, args) => resize(ctx, stepArg(ctx, args)),
                },
                shrink: {
                    description: SHRINK_DESCRIPTION,
                    run: (ctx, args) => resize(ctx, -stepArg(ctx, args)),
                },
                promote: {
                    description: PROMOTE_DESCRIPTION,
                    run: promoteAction,
                },
            },
        };
    },
};
