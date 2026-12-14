// @ts-check
import { PROMOTE_DESCRIPTION, promoteAction } from "./shared.js";

/** Dwindle spiral: alternating vertical/horizontal half splits. */
export const spiral = {
    name: "spiral",
    arrange(ctx) {
        const rects = new Map();
        const gap = Math.max(0, ctx.inner);
        let rest = { ...ctx.area };
        ctx.windows.forEach((window, index) => {
            if (index === ctx.windows.length - 1) {
                rects.set(window.id, {
                    x: Math.round(rest.x),
                    y: Math.round(rest.y),
                    width: Math.round(rest.width),
                    height: Math.round(rest.height),
                });
                return;
            }
            if (index % 2 === 0) {
                const width = Math.max(0, (rest.width - gap) / 2);
                rects.set(window.id, {
                    x: Math.round(rest.x),
                    y: Math.round(rest.y),
                    width: Math.round(width),
                    height: Math.round(rest.height),
                });
                rest = {
                    x: rest.x + width + gap,
                    y: rest.y,
                    width: Math.max(0, rest.width - width - gap),
                    height: rest.height,
                };
            }
            else {
                const height = Math.max(0, (rest.height - gap) / 2);
                rects.set(window.id, {
                    x: Math.round(rest.x),
                    y: Math.round(rest.y),
                    width: Math.round(rest.width),
                    height: Math.round(height),
                });
                rest = {
                    x: rest.x,
                    y: rest.y + height + gap,
                    width: rest.width,
                    height: Math.max(0, rest.height - height - gap),
                };
            }
        });
        return rects;
    },
    actions: {
        promote: promoteAction,
    },
    action_descriptions: {
        promote: PROMOTE_DESCRIPTION,
    },
};
