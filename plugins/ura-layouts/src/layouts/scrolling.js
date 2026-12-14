// @ts-check

import { EXPAND_DESCRIPTION, SHRINK_DESCRIPTION, stepArg, strategyState } from "./shared.js";
/**
 * Per-window column widths keyed by window id, shared across scopes:
 * a window keeps its chosen width when it moves between tags, and
 * entries are pruned once a window stops being mapped anywhere.
 */
function presetsFor(ctx) {
    const widths = (ctx.config.column_widths ?? []).filter((width) => typeof width === "number" && Number.isFinite(width) && width > 0);
    return widths.length > 0 ? widths : [1 / 3, 0.5, 2 / 3, 1];
}

function widthsFor(ctx) {
    return strategyState(ctx, "scrolling-widths", () => new Map());
}
function contentLayout(ctx, widths) {
    const gap = Math.max(0, ctx.inner);
    const columnWidth = (id) => (widths.get(id) ?? ctx.config.column_width) * ctx.area.width;
    const positions = new Map();
    let contentX = 0;
    for (const window of ctx.windows) {
        positions.set(window.id, contentX);
        contentX += columnWidth(window.id) + gap;
    }
    return {
        positions,
        columnWidth,
        total: ctx.windows.length > 0 ? contentX - gap : 0,
    };
}
function stateFor(ctx) {
    const scopes = strategyState(ctx, "scrolling", () => new Map());
    let state = scopes.get(ctx.key);
    if (!state) {
        state = { pan: 0 };
        scopes.set(ctx.key, state);
    }
    return state;
}
function resizeScrolling(ctx, delta) {
    if (!ctx.focused)
        return false;
    const widths = widthsFor(ctx);
    const current = widths.get(ctx.focused.id) ?? ctx.config.column_width;
    const min = Math.max(0.01, ctx.options.min_fraction);
    const next = Math.min(2, Math.max(min, current + delta));
    if (next === current)
        return false;
    widths.set(ctx.focused.id, next);
    return true;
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
    },
    focus_tracks_viewport: true,
    arrange(ctx) {
        const rects = new Map();
        const state = stateFor(ctx);
        const widths = widthsFor(ctx);
        const alive = new Set(ctx.ura.window
            .all()
            .filter((window) => window.mapped)
            .map((window) => window.id));
        for (const id of [...widths.keys()])
            if (!alive.has(id))
                widths.delete(id);
        const { positions, columnWidth, total } = contentLayout(ctx, widths);
        if (ctx.focused) {
            const focusedX = positions.get(ctx.focused.id) ?? 0;
            const focusedWidth = columnWidth(ctx.focused.id);
            if (ctx.config.center_focused) {
                state.pan = focusedX + focusedWidth / 2 - ctx.area.width / 2;
            }
            else if (focusedX < state.pan) {
                state.pan = focusedX;
            }
            else if (focusedX + focusedWidth > state.pan + ctx.area.width) {
                state.pan = focusedX + focusedWidth - ctx.area.width;
            }
        }
        // Never pan past the right edge: closing trailing windows pulls the
        // viewport back instead of leaving empty space on the right.
        state.pan = Math.min(Math.max(0, state.pan), Math.max(0, total - ctx.area.width));
        for (const window of ctx.windows) {
            rects.set(window.id, {
                x: Math.round(ctx.area.x + (positions.get(window.id) ?? 0) - state.pan),
                y: Math.round(ctx.area.y),
                width: Math.round(columnWidth(window.id)),
                height: Math.round(ctx.area.height),
            });
        }
        return rects;
    },
    actions: {
        expand(ctx, args) {
            return resizeScrolling(ctx, stepArg(ctx, args));
        },
        shrink(ctx, args) {
            return resizeScrolling(ctx, -stepArg(ctx, args));
        },
        cycle_column_width(ctx) {
            if (!ctx.focused)
                return false;
            const presets = presetsFor(ctx);
            if (presets.length === 0)
                return false;
            const widths = widthsFor(ctx);
            const current = widths.get(ctx.focused.id) ?? ctx.config.column_width;
            const next = presets.find((preset) => preset > current + 1e-9) ?? presets[0];
            if (next === current)
                return false;
            widths.set(ctx.focused.id, next);
            return true;
        },
        center_column(ctx) {
            if (!ctx.focused)
                return false;
            const state = stateFor(ctx);
            const widths = widthsFor(ctx);
            const { positions, columnWidth, total } = contentLayout(ctx, widths);
            const focusedX = positions.get(ctx.focused.id) ?? 0;
            const centered = focusedX + columnWidth(ctx.focused.id) / 2 - ctx.area.width / 2;
            state.pan = Math.min(Math.max(0, centered), Math.max(0, total - ctx.area.width));
            return true;
        },
    },
    action_descriptions: {
        expand: EXPAND_DESCRIPTION,
        shrink: SHRINK_DESCRIPTION,
        cycle_column_width: "Cycle the focused column width through the presets",
        center_column: "Center the focused column in the viewport",
    },
};
