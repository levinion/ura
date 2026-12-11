import type { LayoutStrategy } from "../types.js";
import { columns } from "./columns.js";
import { grid } from "./grid.js";
import { halves } from "./halves.js";
import { masterStack } from "./master_stack.js";
import { monocle } from "./monocle.js";
import { rows } from "./rows.js";
import { scrolling } from "./scrolling.js";
import { spiral } from "./spiral.js";

export const builtinLayouts: Record<string, LayoutStrategy<any>> = {
  columns,
  tiling: columns,
  rows,
  master_stack: masterStack,
  halves,
  grid,
  spiral,
  monocle,
  scrolling,
};

export function resolveLayout(
  name: string,
  custom?: Record<string, LayoutStrategy<any>>,
): LayoutStrategy<any> {
  return custom?.[name] ?? builtinLayouts[name] ?? columns;
}

export {
  columns,
  grid,
  halves,
  masterStack,
  monocle,
  rows,
  scrolling,
  spiral,
};
