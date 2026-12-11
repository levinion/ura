import type { ExtensionAPI } from "ura";
import type { LayoutsController, LayoutsOptions } from "./types.js";
export { directionalFocus, findNeighbor, focusDirection } from "./focus.js";
export type { BuiltinLayoutName, DirectionalFocusOptions, FocusDirection, LayoutAction, LayoutContext, LayoutName, LayoutScope, LayoutStrategy, LayoutsController, LayoutsOptions, OuterEdges, Rect, } from "./types.js";
declare module "ura" {
    interface UraEventMap {
        "layout.change": {
            layout: string;
            previous: string;
            scope: string;
        };
    }
}
export default function layouts(ura: ExtensionAPI, options?: LayoutsOptions): LayoutsController;
