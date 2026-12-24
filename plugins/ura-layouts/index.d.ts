// Public TypeScript declarations for ura/layouts. The runtime is plain
// ESM JavaScript under src/; this file only carries the types so
// init.js keeps full editor completion through jsconfig.json.
//
// The pack is a pure strategy collection: it registers every built-in
// layout with the runtime layout engine (`ura.layout`) and returns
// that namespace. Orchestration types live in the "ura" module.

import type {
  AnimationOptions,
  ExtensionAPI,
  LayoutApi,
  LayoutContext,
  LayoutDefinition,
  LayoutFactory,
  LayoutStrategy,
  Rect,
  WindowHandle,
} from "ura";

export type { Rect } from "ura";
export type {
  FocusDirection,
  LayoutActionDescriptor,
  LayoutActionHandler,
  LayoutContext,
  LayoutDefinition,
  LayoutEngineOptions,
  LayoutFactory,
  LayoutInstance,
  LayoutStrategy,
} from "ura";

export type BuiltinLayoutName =
  | "columns"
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
  | (string & {});

export interface OuterEdges {
  top?: number;
  right?: number;
  bottom?: number;
  left?: number;
}

/** Resolved layout engine options (see `ura.layout.configure`). */
export type ResolvedLayoutOptions = import("ura").LayoutEngineOptions;

/** Per-layout configuration block: strategy settings plus its keybinds. */
export interface LayoutBlockOptions {
  keybinds?: Record<string, string | string[]>;
  resize_step?: number;
  min_fraction?: number;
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
  /** Additional or replacement layout strategies/factories keyed by name. */
  custom?: Record<string, LayoutStrategy | LayoutFactory>;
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
   * Intercept every retile geometry application. When provided, it is
   * called instead of `window.setGeometry(...)` for each changed
   * window; `animation` is the per-entry animation from a
   * `{ rect, animation }` arrange result, if any.
   */
  apply?: (
    window: WindowHandle,
    rect: Rect,
    ctx: LayoutContext,
    animation?: AnimationOptions,
  ) => void;
}

/** The built-in strategy pack registered with the layout engine. */
export declare const builtinLayouts: Record<
  BuiltinLayoutName,
  LayoutDefinition
>;

/** Identity helper giving custom layout factories or legacy strategies precise config typing. */
export function defineLayout<Opts>(
  strategy: LayoutDefinition<Opts>,
): LayoutDefinition<Opts>;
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
): LayoutApi;
