import type { LayoutStrategy } from "../types.js";

/** Every tiled window fills the whole area. */
export const monocle: LayoutStrategy = {
  name: "monocle",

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
};
