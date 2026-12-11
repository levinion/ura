import type { ExtensionAPI } from "ura";
import type { LayoutsOptions } from "./types.js";
export { directionalFocus, focusDirection } from "./focus.js";
export type { BuiltinLayoutName, DirectionalFocusOptions, FocusDirection, LayoutContext, LayoutName, LayoutScope, LayoutStrategy, LayoutsOptions, OuterEdges, Rect, } from "./types.js";
declare module "ura" {
    interface UraEventMap {
        "layout.change": {
            layout: string;
            previous: string;
            scope: string;
        };
    }
}
export default function layouts(ura: ExtensionAPI, options?: LayoutsOptions): void;
