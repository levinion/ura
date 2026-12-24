// @ts-check

import { builtinLayouts } from "./layouts/index.js";

export { builtinLayouts };

/** Identity helper giving custom layout factories precise config typing. */
export const defineLayout = (strategy) => strategy;

/**
 * Pure strategy pack: registers every built-in layout with the
 * runtime layout engine (`ura.layout`) and configures it. All
 * orchestration (ordering, commands, keybinds) lives in the engine.
 */
export default function layouts(ura, options = {}) {
    const { resize_step, min_fraction, ...engineOptions } = options;
    const builtinOverrides = {};
    if (typeof resize_step === "number")
        builtinOverrides.resize_step = resize_step;
    if (typeof min_fraction === "number")
        builtinOverrides.min_fraction = min_fraction;
    const withBuiltinOverrides = (name) => {
        const block = options[name];
        if (
            Object.keys(builtinOverrides).length === 0
            && (block === undefined || block === null)
        )
            return undefined;
        return {
            ...builtinOverrides,
            ...(block !== null && typeof block === "object" ? block : {}),
        };
    };
    const knownDefault = options.default !== undefined &&
        (builtinLayouts[options.default] !== undefined ||
            options.custom?.[options.default] !== undefined);
    // One configure() call registers the whole pack: built-ins are
    // passed as `custom` (user customs win by name), so the first
    // retile already uses the configured default strategy.
    const next = {
        ...engineOptions,
        custom: { ...builtinLayouts, ...options.custom },
        default: knownDefault ? options.default : "columns",
        order: options.order ?? ["columns", "master_stack", "monocle"],
    };
    for (const name of ["columns", "rows", "master_stack", "scrolling"]) {
        const block = withBuiltinOverrides(name);
        if (block)
            next[name] = block;
    }
    ura.layout.configure(next);
    return ura.layout;
}
