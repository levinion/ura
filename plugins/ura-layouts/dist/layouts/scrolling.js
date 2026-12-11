import { strategyState } from "./shared.js";
function contentLayout(ctx, state) {
    const gap = Math.max(0, ctx.inner);
    const columnWidth = (id) => (state.widths.get(id) ?? ctx.options.column_width) * ctx.area.width;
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
        state = { pan: 0, widths: new Map() };
        scopes.set(ctx.key, state);
    }
    return state;
}
/**
 * Niri-style horizontal scrolling strip: windows lay out in a row wider
 * than the viewport, which pans to keep the focused window visible.
 */
export const scrolling = {
    name: "scrolling",
    focus_tracks_viewport: true,
    arrange(ctx) {
        const rects = new Map();
        const state = stateFor(ctx);
        const ids = new Set(ctx.windows.map((window) => window.id));
        for (const id of [...state.widths.keys()])
            if (!ids.has(id))
                state.widths.delete(id);
        const { positions, columnWidth, total } = contentLayout(ctx, state);
        if (ctx.focused) {
            const focusedX = positions.get(ctx.focused.id) ?? 0;
            const focusedWidth = columnWidth(ctx.focused.id);
            if (ctx.options.center_focused) {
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
    resize(ctx, delta) {
        if (!ctx.focused)
            return false;
        const state = stateFor(ctx);
        const current = state.widths.get(ctx.focused.id) ?? ctx.options.column_width;
        const min = Math.max(0.01, ctx.options.min_fraction);
        const next = Math.min(2, Math.max(min, current + delta));
        if (next === current)
            return false;
        state.widths.set(ctx.focused.id, next);
        return true;
    },
    cycleColumnWidth(ctx) {
        if (!ctx.focused)
            return false;
        const presets = ctx.options.column_widths;
        if (presets.length === 0)
            return false;
        const state = stateFor(ctx);
        const current = state.widths.get(ctx.focused.id) ?? ctx.options.column_width;
        const next = presets.find((preset) => preset > current + 1e-9) ?? presets[0];
        if (next === current)
            return false;
        state.widths.set(ctx.focused.id, next);
        return true;
    },
    centerColumn(ctx) {
        if (!ctx.focused)
            return false;
        const state = stateFor(ctx);
        const { positions, columnWidth, total } = contentLayout(ctx, state);
        const focusedX = positions.get(ctx.focused.id) ?? 0;
        const centered = focusedX + columnWidth(ctx.focused.id) / 2 - ctx.area.width / 2;
        state.pan = Math.min(Math.max(0, centered), Math.max(0, total - ctx.area.width));
        return true;
    },
};
