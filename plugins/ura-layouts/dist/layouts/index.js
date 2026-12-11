import { columns } from "./columns.js";
import { floating } from "./floating.js";
import { grid } from "./grid.js";
import { halves } from "./halves.js";
import { masterStack } from "./master_stack.js";
import { monocle } from "./monocle.js";
import { rows } from "./rows.js";
import { scrolling } from "./scrolling.js";
import { spiral } from "./spiral.js";
export const builtinLayouts = {
    columns,
    tiling: columns,
    rows,
    master_stack: masterStack,
    halves,
    grid,
    spiral,
    monocle,
    scrolling,
    floating,
};
export function resolveLayout(name, custom) {
    return custom?.[name] ?? builtinLayouts[name] ?? columns;
}
export { columns, floating, grid, halves, masterStack, monocle, rows, scrolling, spiral, };
