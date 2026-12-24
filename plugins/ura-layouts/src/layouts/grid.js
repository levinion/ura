// @ts-check

import { LAYOUT_DEFAULTS, PROMOTE_DESCRIPTION, promoteAction } from "./shared.js";

/** Balanced 2D grid; the last row stretches to fill the full width. */
export const grid = {
    name: "grid",
    defaults: { ...LAYOUT_DEFAULTS },
    create() {
        return {
            arrange(ctx) {
                const rects = new Map();
                const count = ctx.windows.length;
                if (count === 0)
                    return rects;
                const area = ctx.area;
                const gap = Math.max(0, ctx.inner);
                const cols = Math.ceil(Math.sqrt(count));
                const rows = Math.ceil(count / cols);
                const cellWidth = Math.max(
                    0,
                    (area.width - gap * (cols - 1)) / cols,
                );
                const cellHeight = Math.max(
                    0,
                    (area.height - gap * (rows - 1)) / rows,
                );
                const lastRowCount = count - (rows - 1) * cols;
                const lastRowWidth = Math.max(
                    0,
                    (area.width - gap * (lastRowCount - 1)) / lastRowCount,
                );
                ctx.windows.forEach((window, index) => {
                    const row = Math.floor(index / cols);
                    const col = index % cols;
                    const inLastRow = row === rows - 1
                        && lastRowCount < cols;
                    const width = inLastRow ? lastRowWidth : cellWidth;
                    rects.set(window.id, {
                        x: Math.round(area.x + col * (width + gap)),
                        y: Math.round(area.y + row * (cellHeight + gap)),
                        width: Math.round(width),
                        height: Math.round(cellHeight),
                    });
                });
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
