import type { ExtensionAPI, OutputHandle, Rect, WindowHandle } from "ura";
export type { Rect } from "ura";
export type BuiltinLayoutName = "columns" | "tiling" | "rows" | "master_stack" | "halves" | "grid" | "spiral" | "monocle" | "scrolling" | "floating";
/** Built-in layout names plus custom strategy names from `options.custom`. */
export type LayoutName = BuiltinLayoutName | (string & {});
export type LayoutScope = "tag" | "output";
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
    focus_commands?: boolean;
    /** Additional or replacement layout strategies keyed by name. */
    custom?: Record<string, LayoutStrategy>;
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
}
export type FocusDirection = "left" | "right" | "up" | "down";
export interface DirectionalFocusOptions {
    commands?: boolean;
}
