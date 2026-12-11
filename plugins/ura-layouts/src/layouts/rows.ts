import type { LayoutStrategy } from "../types.js";
import { FractionStore } from "./shared.js";

const fractions = new FractionStore();

/** Horizontal rows with per-window resizable height fractions. */
export const rows: LayoutStrategy = {
  name: "rows",

  arrange(ctx) {
    const rects = new Map();
    if (ctx.windows.length === 0) return rects;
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

  resize(ctx, delta) {
    if (!ctx.focused) return false;
    return fractions.transfer(
      ctx.key,
      ctx.windows.map((window) => window.id),
      ctx.focused.id,
      delta,
      ctx.options.min_fraction,
    );
  },
};
