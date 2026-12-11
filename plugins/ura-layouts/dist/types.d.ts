import type { ExtensionAPI, OutputHandle, Rect, WindowHandle } from "ura";
export type { Rect } from "ura";
export type BuiltinLayoutName = "columns" | "tiling" | "rows" | "master_stack" | "halves" | "grid" | "spiral" | "monocle" | "scrolling" | "floating";
/** Built-in layout names plus custom strategy names from `options.custom`. */
export type LayoutName = BuiltinLayoutName | (string & {});
export type LayoutScope = "tag" | "output";
/** Declarative layout actions bindable through `LayoutsOptions.keybinds`. */
export type LayoutAction = "next" | "prev" | "expand" | "shrink" | "promote" | "focus_left" | "focus_right" | "focus_up" | "focus_down" | "swap_left" | "swap_right" | "swap_up" | "swap_down" | "swap_next" | "swap_prev" | "cycle_column_width" | "center_column";
export interface OuterEdges {
    top?: number;
    right?: number;
    bottom?: number;
    left?: number;
}
export interface ResolvedLayoutOptions {
    scope: LayoutScope;
    inner: number;
    outer: number | OuterEdges;
    master_ratio: number;
    resize_step: number;
    min_fraction: number;
    column_width: number;
    column_widths: number[];
    center_focused: boolean;
    focus_commands: boolean;
}
export interface LayoutsOptions {
    default?: LayoutName;
    order?: LayoutName[];
    scope?: LayoutScope;
    inner?: number;
    outer?: number | OuterEdges;
    master_ratio?: number;
    resize_step?: number;
    min_fraction?: number;
    /** Fraction of the usable width occupied by one scrolling column. */
    column_width?: number;
    /** Scrolling column width presets cycled by `layout.cycle_column_width`. */
    column_widths?: number[];
    /** Scrolling: keep the focused column centered instead of edge-panned. */
    center_focused?: boolean;
    focus_commands?: boolean;
    /** Additional or replacement layout strategies keyed by name. */
    custom?: Record<string, LayoutStrategy>;
    /**
     * Declarative keybindings: map a layout action to one chord or an
     * array of chords. Registered on the layouts scope, so they appear in
     * `ura.keybinds()` and unregister when the plugin is disposed.
     */
    keybinds?: Partial<Record<LayoutAction, string | string[]>>;
}
export interface LayoutContext {
    ura: ExtensionAPI;
    output: OutputHandle;
    /** Output usable area inset by the configured outer edges. */
    area: Rect;
    /** Output usable area before outer insetting. */
    usable: Rect;
    inner: number;
    /** Mapped, non-floating, non-fullscreen windows visible on this output. */
    windows: WindowHandle[];
    focused: WindowHandle | null;
    /** Scope-tracking key (`tag:<output>:<tag>` or `output:<id>`). */
    key: string;
    /** Event that triggered this retile, when known. */
    event?: string;
    /**
     * Per-instance strategy state, shared by every arrange/resize call of
     * one `layouts()` mount and cleared when it is disposed. Strategies
     * keep their caches here (keyed by strategy name via `strategyState`)
     * instead of module-level mutable state, so disposing and remounting
     * layouts in the same realm never leaks stale state.
     */
    state: Map<string, unknown>;
    options: ResolvedLayoutOptions;
}
export interface LayoutStrategy {
    name: string;
    arrange(ctx: LayoutContext): Map<number, Rect>;
    /** Adjust the focused window by `delta` (fraction units). */
    resize?(ctx: LayoutContext, delta: number): boolean;
    /** When true, window focus changes also retile (scrolling viewport). */
    focus_tracks_viewport?: boolean;
    /**
     * Pick the focus target for a directional focus request. Return null
     * to fall back to geometric nearest-neighbor focus. Strategies whose
     * windows overlap (monocle) use this to step through windows by order.
     */
    focus?(ctx: LayoutContext, direction: FocusDirection): WindowHandle | null;
    /** Step the focused window to the next preset size. True if handled. */
    cycleColumnWidth?(ctx: LayoutContext): boolean;
    /** Center the focused window in the area. True if handled. */
    centerColumn?(ctx: LayoutContext): boolean;
}
/**
 * Typed handle returned by `layouts()` (and passed through by `ura.use()`),
 * mirroring the `layout.*` commands for use from `init.js`.
 */
export interface LayoutsController {
    set(name: string): void;
    next(): void;
    prev(): void;
    toggle(name: string): void;
    current(): {
        layout: string;
        scope: string;
    };
    expand(step?: number): void;
    shrink(step?: number): void;
    focus(direction: FocusDirection): void;
    swap(target: FocusDirection | "next" | "prev"): void;
    promote(): void;
    cycleColumnWidth(): void;
    centerColumn(): void;
}
export type FocusDirection = "left" | "right" | "up" | "down";
export interface DirectionalFocusOptions {
    commands?: boolean;
}
