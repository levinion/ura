// @ts-check

import { EXPAND_DESCRIPTION, LAYOUT_DEFAULTS, SHRINK_DESCRIPTION, minFractionFor, stepArg } from "./shared.js";

/**
 * Per-window column widths keyed by window id, shared across layout scopes:
 * a window keeps its chosen width when it moves between tags, and entries
 * are pruned on window.close or once a window is no longer mapped anywhere.
 */
const windowWidths = new Map();

function presetsFor(ctx) {
    const widths = (ctx.config.column_widths ?? []).filter(
        (width) =>
            typeof width === "number" && Number.isFinite(width) && width > 0,
    );
    return widths.length > 0 ? widths : [1 / 3, 0.5, 2 / 3, 1];
}

/**
 * Niri-style horizontal scrolling strip: windows lay out in a row wider
 * than the viewport, which pans to keep the focused window visible.
 */
export const scrolling = {
    name: "scrolling",
    defaults: {
        column_width: 0.5,
        column_widths: [1 / 3, 0.5, 2 / 3, 1],
        center_focused: false,
        ...LAYOUT_DEFAULTS,
    },
    create() {
        let pan = 0;
        const columnWidthFor = (ctx, id) =>
            (windowWidths.get(id) ?? ctx.config.column_width) * ctx.area.width;
        const contentLayout = (ctx) => {
            const gap = Math.max(0, ctx.inner);
            const positions = new Map();
            let contentX = 0;
            for (const window of ctx.windows) {
                positions.set(window.id, contentX);
                contentX += columnWidthFor(ctx, window.id) + gap;
            }
            return {
                positions,
                columnWidth: (id) => columnWidthFor(ctx, id),
                total: ctx.windows.length > 0 ? contentX - gap : 0,
            };
        };
        const resize = (ctx, delta) => {
            if (!ctx.focused)
                return false;
            const current =
                windowWidths.get(ctx.focused.id) ?? ctx.config.column_width;
            const min = Math.max(0.01, minFractionFor(ctx));
            const next = Math.min(2, Math.max(min, current + delta));
            if (next === current)
                return false;
            windowWidths.set(ctx.focused.id, next);
            return true;
        };
        return {
            arrange(ctx) {
                const rects = new Map();
                const alive = new Set(
                    ctx.ura.window
                        .all()
                        .filter((window) => window.mapped)
                        .map((window) => window.id),
                );
                for (const id of [...windowWidths.keys()])
                    if (!alive.has(id))
                        windowWidths.delete(id);
                const { positions, columnWidth, total } = contentLayout(ctx);
                if (ctx.focused) {
                    const focusedX = positions.get(ctx.focused.id) ?? 0;
                    const focusedWidth = columnWidth(ctx.focused.id);
                    if (ctx.config.center_focused) {
                        pan = focusedX + focusedWidth / 2 - ctx.area.width / 2;
                    } else if (focusedX < pan) {
                        pan = focusedX;
                    } else if (focusedX + focusedWidth > pan + ctx.area.width) {
                        pan = focusedX + focusedWidth - ctx.area.width;
                    }
                }
                // Never pan past the right edge: closing trailing windows
                // pulls the viewport back instead of leaving empty space.
                pan = Math.min(
                    Math.max(0, pan),
                    Math.max(0, total - ctx.area.width),
                );
                for (const window of ctx.windows) {
                    rects.set(window.id, {
                        x: Math.round(
                            ctx.area.x + (positions.get(window.id) ?? 0) - pan,
                        ),
                        y: Math.round(ctx.area.y),
                        width: Math.round(columnWidth(window.id)),
                        height: Math.round(ctx.area.height),
                    });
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
                cycle_column_width: {
                    description:
                        "Cycle the focused column width through the presets",
                    run(ctx) {
                        if (!ctx.focused)
                            return false;
                        const presets = presetsFor(ctx);
                        if (presets.length === 0)
                            return false;
                        const current = windowWidths.get(ctx.focused.id)
                            ?? ctx.config.column_width;
                        const next = presets.find(
                            (preset) => preset > current + 1e-9,
                        ) ?? presets[0];
                        if (next === current)
                            return false;
                        windowWidths.set(ctx.focused.id, next);
                        return true;
                    },
                },
                center_column: {
                    description:
                        "Center the focused column in the viewport",
                    run(ctx) {
                        if (!ctx.focused)
                            return false;
                        const { positions, columnWidth, total } =
                            contentLayout(ctx);
                        const focusedX = positions.get(ctx.focused.id) ?? 0;
                        const centered = focusedX
                            + columnWidth(ctx.focused.id) / 2
                            - ctx.area.width / 2;
                        pan = Math.min(
                            Math.max(0, centered),
                            Math.max(0, total - ctx.area.width),
                        );
                        return true;
                    },
                },
            },
            onEvent(eventName, data) {
                if (
                    eventName === "window.close" && data
                    && typeof data.id === "number"
                )
                    windowWidths.delete(data.id);
                return eventName === "window.focus";
            },
        };
    },
};
