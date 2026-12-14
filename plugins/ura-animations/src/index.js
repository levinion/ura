// @ts-check

import { builtinStyles } from "./styles/index.js";

export { builtinStyles };

/** Identity helper for typed custom transition styles. */
export const defineStyle = (style) => style;

/**
 * Pure style pack: registers every built-in style with the runtime
 * animation engine (`ura.animation`) and configures it. All
 * orchestration (transitions, tag-switch safety, commands) lives in
 * the engine; easing curves are `ura.animation.easings`.
 */
export default function animations(ura, options = {}) {
    for (const [name, style] of Object.entries(builtinStyles))
        ura.animation.registerStyle(name, style);
    ura.animation.configure(options);
    return ura.animation;
}
