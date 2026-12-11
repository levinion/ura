import { strategyState } from "./shared.js";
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
        const gap = Math.max(0, ctx.inner);
        const columnWidth = (id) => (state.widths.get(id) ?? ctx.options.column_width) * ctx.area.width;
        const positions = new Map();
        let contentX = 0;
        for (const window of ctx.windows) {
            positions.set(window.id, contentX);
            contentX += columnWidth(window.id) + gap;
        }
        if (ctx.focused) {
            const focusedX = positions.get(ctx.focused.id) ?? 0;
            const focusedWidth = columnWidth(ctx.focused.id);
            if (focusedX < state.pan) {
                state.pan = focusedX;
            }
            else if (focusedX + focusedWidth > state.pan + ctx.area.width) {
                state.pan = focusedX + focusedWidth - ctx.area.width;
            }
        }
        state.pan = Math.max(0, state.pan);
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
};
