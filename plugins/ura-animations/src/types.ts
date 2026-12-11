import type { AnimationOptions, EasingSpec, Rect } from "ura";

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

export interface TransitionStyleStrategy {
  open(
    to: Rect,
    settings: WindowTransitionConfig,
    base: BaseTransitionOptions,
  ): AnimationOptions | undefined;
  /**
   * Animation for closing. The returned options' `from` field carries the
   * destination rect to animate to; `opacity`/`rotation` are targets.
   */
  close(
    from: Rect,
    settings: WindowTransitionConfig,
    base: BaseTransitionOptions,
  ): AnimationOptions | undefined;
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
  duration?: number;
  easing?: EasingSpec;
}

export interface AnimationsOptions {
  enabled?: boolean;
  slowdown?: number;
  duration?: number;
  easing?: EasingSpec;
  window_open?: WindowTransitionConfig | false;
  window_move?: WindowMoveConfig | false;
  window_close?: WindowTransitionConfig | false;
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
