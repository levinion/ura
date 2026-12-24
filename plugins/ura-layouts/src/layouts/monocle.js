// @ts-check

import { LAYOUT_DEFAULTS } from "./shared.js";

/** Every tiled window fills the whole area. */
export const monocle = {
    name: "monocle",
    defaults: { ...LAYOUT_DEFAULTS },
    create() {
        return {
            arrange(ctx) {
                const rects = new Map();
                for (const window of ctx.windows) {
                    rects.set(window.id, {
                        x: Math.round(ctx.area.x),
                        y: Math.round(ctx.area.y),
                        width: Math.round(ctx.area.width),
                        height: Math.round(ctx.area.height),
                    });
                }
                return rects;
            },
            // All windows share one rect, so geometric focus dead-ends; step
            // through the ordered window list instead (wrapping around).
            focus(ctx, direction) {
                if (ctx.windows.length === 0)
                    return null;
                const index = ctx.focused
                    ? ctx.windows.findIndex(
                        (window) => window.id === ctx.focused?.id,
                    )
                    : -1;
                const step =
                    direction === "left" || direction === "up" ? -1 : 1;
                const next = index < 0
                    ? step > 0
                        ? 0
                        : ctx.windows.length - 1
                    : (index + step + ctx.windows.length)
                        % ctx.windows.length;
                return ctx.windows[next] ?? null;
            },
        };
    },
};
