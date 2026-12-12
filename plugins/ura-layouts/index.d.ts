// Public TypeScript declarations for ura/layouts. The runtime is plain
// ESM JavaScript under src/; this file only carries the types so
// init.js keeps full editor completion through jsconfig.json.

import type {
  Disposable,
  ExtensionAPI,
  OutputHandle,
  Rect,
  WindowHandle,
} from "ura";

export type { Rect } from "ura";

export type BuiltinLayoutName =
  | "columns"
  | "tiling"
  | "rows"
  | "master_stack"
  | "halves"
  | "grid"
  | "spiral"
  | "monocle"
  | "scrolling";

/** Built-in layout names plus custom strategy names from `options.custom`. */
export type LayoutName = BuiltinLayoutName | (string & {});

export type LayoutScope = "tag" | "output";

/** Declarative layout actions bindable through `LayoutsOptions.keybinds`. */
export type LayoutAction =
  | "next"
  | "prev"
  | "expand"
  | "shrink"
  | "promote"
  | "focus_left"
  | "focus_right"
  | "focus_up"
  | "focus_down"
  | "swap_left"
  | "swap_right"
  | "swap_up"
  | "swap_down"
  | "swap_next"
  | "swap_prev"
  | "cycle_column_width"
  | "center_column";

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
  resize_step: number;
  min_fraction: number;
  focus_commands: boolean;
}

/** Per-layout configuration block: strategy settings plus its keybinds. */
export interface LayoutBlockOptions {
  keybinds?: Record<string, string | string[]>;
  [key: string]: unknown;
}

export interface MasterStackBlock extends LayoutBlockOptions {
  ratio?: number;
}

export interface ScrollingBlock extends LayoutBlockOptions {
  column_width?: number;
  column_widths?: number[];
  center_focused?: boolean;
}

export interface MasterStackConfig {
  ratio: number;
}

export interface ScrollingConfig {
  column_width: number;
  column_widths: number[];
  center_focused: boolean;
}

export interface LayoutsOptions {
  default?: LayoutName;
  order?: LayoutName[];
  scope?: LayoutScope;
  inner?: number;
  outer?: number | OuterEdges;
  resize_step?: number;
  min_fraction?: number;
  focus_commands?: boolean;
  /** Additional or replacement layout strategies keyed by name. */
  custom?: Record<string, LayoutStrategy>;
  /**
   * Declarative keybindings for the global layout actions: map a
   * layout action to one chord or an array of chords. Registered on
   * the layouts scope, so they appear in `ura.keybinds()` and
   * unregister when the plugin is disposed. Per-layout keybinds live
   * in each layout's own config block instead; see below.
   */
  keybinds?: Partial<Record<LayoutAction, string | string[]>>;
  /** Per-layout config blocks for built-in layouts. */
  columns?: LayoutBlockOptions;
  rows?: LayoutBlockOptions;
  master_stack?: MasterStackBlock;
  scrolling?: ScrollingBlock;
  /** Per-layout config blocks for any other (custom) layout by name. */
  layouts?: Record<string, LayoutBlockOptions>;
  /**
   * Legacy top-level fallbacks, honored when the per-layout block
   * omits the setting. Prefer the per-layout blocks above.
   * @deprecated use `master_stack: { ratio }`
   */
  master_ratio?: number;
  /** @deprecated use `scrolling: { column_width }` */
  column_width?: number;
  /** @deprecated use `scrolling: { column_widths }` */
  column_widths?: number[];
  /** @deprecated use `scrolling: { center_focused }` */
  center_focused?: boolean;
}

export interface LayoutContext<Opts = Record<string, unknown>> {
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
  /** Merged per-layout config (strategy defaults + user block). */
  config: Opts;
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

/** A named action a strategy offers beyond arrange/resize/focus. */
export type LayoutActionHandler<Opts = Record<string, unknown>> = (
  ctx: LayoutContext<Opts>,
  args?: unknown,
) => boolean | void;

export interface LayoutStrategy<Opts = Record<string, unknown>> {
  name: string;
  /** Default per-layout config, merged under the user's config block. */
  defaults?: Opts;
  arrange(ctx: LayoutContext<Opts>): Map<number, Rect>;
  /** Adjust the focused window by `delta` (fraction units). */
  resize?(ctx: LayoutContext<Opts>, delta: number): boolean;
  /** When true, window focus changes also retile (scrolling viewport). */
  focus_tracks_viewport?: boolean;
  /**
   * Pick the focus target for a directional focus request. Return null
   * to fall back to geometric nearest-neighbor focus. Strategies whose
   * windows overlap (monocle) use this to step through windows by order.
   */
  focus?(
    ctx: LayoutContext<Opts>,
    direction: FocusDirection,
  ): WindowHandle | null;
  /** Named actions invoked via `layout.dispatch` / controller.dispatch. */
  actions?: Record<string, LayoutActionHandler<Opts>>;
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
  current(): { layout: string; scope: string };
  expand(step?: number): void;
  shrink(step?: number): void;
  focus(direction: FocusDirection): void;
  swap(target: FocusDirection | "next" | "prev"): void;
  promote(): void;
  cycleColumnWidth(): void;
  centerColumn(): void;
  /** Invoke a named action on the active layout's strategy. */
  dispatch(action: string, args?: unknown): boolean;
  /** Register or replace a layout strategy at runtime. */
  register(
    strategy: LayoutStrategy<Record<string, unknown>>,
    config?: Record<string, unknown>,
  ): void;
}

export type FocusDirection = "left" | "right" | "up" | "down";

export interface DirectionalFocusOptions {
  commands?: boolean;
}

export function findNeighbor(
  windows: WindowHandle[],
  current: WindowHandle,
  direction: FocusDirection,
): WindowHandle | null;

export function focusDirection(
  ura: ExtensionAPI,
  direction: FocusDirection,
): void;

export function directionalFocus(
  ura: ExtensionAPI,
  options?: DirectionalFocusOptions,
): Disposable;

/** Identity helper giving custom layouts precise config typing. */
export function defineLayout<Opts>(
  strategy: LayoutStrategy<Opts>,
): LayoutStrategy<Opts>;

declare module "ura" {
  interface UraEventMap {
    "layout.change": {
      layout: string;
      previous: string;
      scope: string;
    };
  }
}

export default function layouts(
  ura: ExtensionAPI,
  options?: LayoutsOptions,
): LayoutsController;
