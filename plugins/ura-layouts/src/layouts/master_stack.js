// @ts-check

import { EXPAND_DESCRIPTION, LAYOUT_DEFAULTS, PROMOTE_DESCRIPTION, SHRINK_DESCRIPTION, promoteAction, stepArg } from "./shared.js";

/** First window in a left master column, the rest stacked on the right. */
export const masterStack = {
    name: "master_stack",
    defaults: { ratio: 0.55, ...LAYOUT_DEFAULTS },
    create() {
        const ratios = new Map();
        const resize = (ctx, delta) => {
            const current = ratios.get(ctx.key) ?? ctx.config.ratio;
            const next = Math.min(0.8, Math.max(0.2, current + delta));
            ratios.set(ctx.key, next);
            return next !== current;
        };
        return {
            arrange(ctx) {
                const rects = new Map();
                if (ctx.windows.length === 0)
                    return rects;
                const area = ctx.area;
                if (ctx.windows.length === 1) {
                    rects.set(ctx.windows[0].id, {
                        x: Math.round(area.x),
                        y: Math.round(area.y),
                        width: Math.round(area.width),
                        height: Math.round(area.height),
                    });
                    return rects;
                }
                const gap = Math.max(0, ctx.inner);
                const available = Math.max(0, area.width - gap);
                const ratio = ratios.get(ctx.key) ?? ctx.config.ratio;
                const masterWidth = available * ratio;
                rects.set(ctx.windows[0].id, {
                    x: Math.round(area.x),
                    y: Math.round(area.y),
                    width: Math.round(masterWidth),
                    height: Math.round(area.height),
                });
                const stack = ctx.windows.slice(1);
                const stackX = area.x + masterWidth + gap;
                const stackWidth = Math.max(0, available - masterWidth);
                const stackHeight = Math.max(
                    0,
                    area.height - gap * (stack.length - 1),
                );
                const each = stack.length > 0
                    ? stackHeight / stack.length
                    : 0;
                let y = area.y;
                for (const window of stack) {
                    rects.set(window.id, {
                        x: Math.round(stackX),
                        y: Math.round(y),
                        width: Math.round(stackWidth),
                        height: Math.round(each),
                    });
                    y += each + gap;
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
