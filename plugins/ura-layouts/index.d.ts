import type { Disposable, ExtensionAPI } from "ura";

export type LayoutName = "tiling" | "master_stack" | "monocle" | "floating";

export type LayoutScope = "tag" | "output";

export interface OuterEdges {
  top?: number;
  right?: number;
  bottom?: number;
  left?: number;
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
  focus_commands?: boolean;
}

export interface DirectionalFocusOptions {
  commands?: boolean;
}

export type FocusDirection = "left" | "right" | "up" | "down";

export function focusDirection(
  ura: ExtensionAPI,
  direction: FocusDirection
): void;

export function directionalFocus(
  ura: ExtensionAPI,
  options?: DirectionalFocusOptions
): Disposable;

export default function layouts(
  ura: ExtensionAPI,
  options?: LayoutsOptions
): Disposable;

declare module "ura" {
  interface UraEventMap {
    "layout.change": {
      layout: LayoutName;
      previous: LayoutName;
      scope: string;
    };
  }
}
