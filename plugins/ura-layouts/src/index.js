// @ts-check

import { builtinLayouts } from "./layouts/index.js";

export { builtinLayouts };

/** Identity helper giving custom layouts precise config typing. */
export const defineLayout = (strategy) => strategy;

/**
 * Pure strategy pack: registers every built-in layout with the
 * runtime layout engine (`ura.layout`) and configures it. All
 * orchestration (ordering, commands, keybinds) lives in the engine.
 */
export default function layouts(ura, options = {}) {
    const knownDefault = options.default !== undefined &&
        (builtinLayouts[options.default] !== undefined ||
            options.custom?.[options.default] !== undefined);
    // One configure() call registers the whole pack: built-ins are
    // passed as `custom` (user customs win by name), so the first
    // retile already uses the configured default strategy.
    ura.layout.configure({
        ...options,
        custom: { ...builtinLayouts, ...options.custom },
        default: knownDefault ? options.default : "columns",
        order: options.order ?? ["columns", "master_stack", "monocle"],
    });
    return ura.layout;
}
