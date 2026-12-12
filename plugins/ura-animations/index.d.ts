// Public TypeScript declarations for ura/animations. The runtime is
// plain ESM JavaScript under src/; this file only carries the types so
// init.js keeps full editor completion through jsconfig.json.

import type {
  AnimationOptions,
  EasingSpec,
  ExtensionAPI,
  Rect,
  WindowHandle,
} from "ura";

export type { EasingSpec, Rect } from "ura";

export type BezierEasing = [number, number, number, number];

export interface SpringOptions {
  stiffness?: number;
  damping?: number;
}

export interface BaseTransitionOptions {
  duration: number;
  easing: EasingSpec;
}

export type TransitionStyleName = "popin" | "slide" | "fade" | "none";

export type SlideDirection = "bottom" | "top" | "left" | "right";

export interface WindowMoveContext {
  window: WindowHandle;
  from: Rect;
  to: Rect;
  kind: "geometry" | "move" | "resize";
  settings: WindowMoveConfig;
  base: BaseTransitionOptions;
}

export interface TransitionStyleStrategy {
  open(
    to: Rect,
    settings: WindowTransitionConfig,
    base: BaseTransitionOptions,
    window: WindowHandle,
  ): AnimationOptions | undefined;
  /**
   * Animation for closing. The returned options' `from` field carries the
   * destination rect to animate to; `opacity`/`rotation` are targets.
   */
  close(
    from: Rect,
    settings: WindowTransitionConfig,
    base: BaseTransitionOptions,
    window: WindowHandle,
  ): AnimationOptions | undefined;
  /** Optional move/resize animation hook (window_move styles). */
  move?(ctx: WindowMoveContext): AnimationOptions | null | undefined;
}

export interface WindowTransitionConfig {
  enabled?: boolean;
  style?: TransitionStyleName | TransitionStyleStrategy | string;
  duration?: number;
  easing?: EasingSpec;
  scale?: number;
  fade?: boolean;
  direction?: SlideDirection;
  distance?: number;
  rotation?: number;
}

export interface WindowMoveConfig {
  enabled?: boolean;
  style?: TransitionStyleName | TransitionStyleStrategy | string;
  duration?: number;
  easing?: EasingSpec;
}

export interface AnimationsOptions {
  enabled?: boolean;
  slowdown?: number;
  duration?: number;
  easing?: EasingSpec;
  window_open?:
    | WindowTransitionConfig
    | ((
        ctx: {
          window: WindowHandle;
          to: Rect;
          base: BaseTransitionOptions;
        },
      ) => AnimationOptions | null | undefined)
    | false;
  window_move?:
    | WindowMoveConfig
    | ((
        ctx: {
          window: WindowHandle;
          from: Rect;
          to: Rect;
          kind: "geometry" | "move" | "resize";
          base: BaseTransitionOptions;
        },
      ) => AnimationOptions | null | undefined)
    | false;
  window_close?:
    | WindowTransitionConfig
    | ((
        ctx: {
          window: WindowHandle;
          from: Rect;
          base: BaseTransitionOptions;
        },
      ) => AnimationOptions | null | undefined)
    | false;
  styles?: Record<string, TransitionStyleStrategy>;
  /** Declarative keybinds: `toggle` flips the enabled state. */
  keybinds?: { toggle?: string | string[] };
}

/**
 * Typed handle returned by `animations()` (and passed through by
 * `ura.use()`), for toggling the plugin at runtime from `init.js`.
 */
export interface AnimationsController {
  isEnabled(): boolean;
  setEnabled(flag: boolean): void;
  setSlowdown(factor: number): void;
  /** Register or replace a custom transition style at runtime. */
  registerStyle(name: string, style: TransitionStyleStrategy): void;
}

export declare const easings: {
  linear: "linear";
  easeInQuad: BezierEasing;
  easeOutQuad: BezierEasing;
  easeInOutQuad: BezierEasing;
  easeInCubic: BezierEasing;
  easeOutCubic: BezierEasing;
  easeInOutCubic: BezierEasing;
  easeOutExpo: BezierEasing;
  easeInOutSine: BezierEasing;
  cubicBezier(x1: number, y1: number, x2: number, y2: number): BezierEasing;
  spring(options?: SpringOptions): (t: number) => number;
};

/** Identity helper for typed custom transition styles. */
export function defineStyle(
  strategy: TransitionStyleStrategy,
): TransitionStyleStrategy;

export default function animations(
  ura: ExtensionAPI,
  options?: AnimationsOptions,
): AnimationsController;
