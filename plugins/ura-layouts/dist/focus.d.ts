import type { Disposable, ExtensionAPI } from "ura";
import type { DirectionalFocusOptions, FocusDirection } from "./types.js";
/**
 * Focus the nearest window in `direction` relative to the focused window.
 */
export declare function focusDirection(ura: ExtensionAPI, direction: FocusDirection): void;
/**
 * Register the directional focus commands without a layout manager.
 */
export declare function directionalFocus(ura: ExtensionAPI, options?: DirectionalFocusOptions): Disposable;
