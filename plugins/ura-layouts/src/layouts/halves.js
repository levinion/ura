// @ts-check

import { LAYOUT_DEFAULTS, PROMOTE_DESCRIPTION, promoteAction } from "./shared.js";

/** One window fills the area; with 2+, first left half, rest stacked right. */
export const halves = {
    name: "halves",
    defaults: { ...LAYOUT_DEFAULTS },
    create() {
        return {
            arrange(ctx) {
                const rects = new Map();
                const area = ctx.area;
                if (ctx.windows.length === 0)
                    return rects;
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
                const leftWidth = available / 2;
                rects.set(ctx.windows[0].id, {
                    x: Math.round(area.x),
                    y: Math.round(area.y),
                    width: Math.round(leftWidth),
                    height: Math.round(area.height),
                });
                const stack = ctx.windows.slice(1);
                const stackX = area.x + leftWidth + gap;
                const stackWidth = Math.max(0, available - leftWidth);
                const stackHeight = Math.max(
                    0,
                    area.height - gap * (stack.length - 1),
                );
                const each = stackHeight / stack.length;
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
                promote: {
                    description: PROMOTE_DESCRIPTION,
                    run: promoteAction,
                },
            },
        };
    },
};
