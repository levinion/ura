import type { Disposable, ExtensionAPI, WindowHandle } from "ura";
import type { DirectionalFocusOptions, FocusDirection } from "./types.js";
/**
 * Find the nearest mapped window in `direction` from `current` by center
 * distance. Returns null when nothing lies in that direction (windows
 * sharing the same center, as in monocle, never match).
 */
export declare function findNeighbor(windows: WindowHandle[], current: WindowHandle, direction: FocusDirection): WindowHandle | null;
/**
 * Focus the nearest window in `direction` relative to the focused window.
 */
export declare function focusDirection(ura: ExtensionAPI, direction: FocusDirection): void;
/**
 * Register the directional focus commands without a layout manager.
 */
export declare function directionalFocus(ura: ExtensionAPI, options?: DirectionalFocusOptions): Disposable;
