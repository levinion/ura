import { strategyState } from "./shared.js";
/**
 * Centers each window once when it first appears in this scope, then
 * leaves geometry entirely to the client/user.
 */
export const floating = {
    name: "floating",
    arrange(ctx) {
        const seen = strategyState(ctx, "floating", () => new Map());
        let centered = seen.get(ctx.key);
        if (!centered) {
            centered = new Set();
            seen.set(ctx.key, centered);
        }
        const ids = new Set(ctx.windows.map((window) => window.id));
        for (const id of [...centered])
            if (!ids.has(id))
                centered.delete(id);
        // Only arrivals get centered; switching to floating or unrelated
        // retriggers leave existing windows where they are.
        if (ctx.event !== "window.map")
            return new Map();
        for (const window of ctx.windows) {
            if (centered.has(window.id))
                continue;
            centered.add(window.id);
            window.center();
        }
        return new Map();
    },
};
