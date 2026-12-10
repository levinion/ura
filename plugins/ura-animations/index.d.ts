import type { Disposable, EasingSpec, ExtensionAPI } from "ura";

export type { EasingSpec } from "ura";

export type BezierEasing = [number, number, number, number];

export interface SpringOptions {
  stiffness?: number;
  damping?: number;
}

export interface Easings {
  readonly linear: "linear";
  readonly easeInQuad: BezierEasing;
  readonly easeOutQuad: BezierEasing;
  readonly easeInOutQuad: BezierEasing;
  readonly easeInCubic: BezierEasing;
  readonly easeOutCubic: BezierEasing;
  readonly easeInOutCubic: BezierEasing;
  readonly easeOutExpo: BezierEasing;
  readonly easeInOutSine: BezierEasing;
  cubicBezier(
    x1: number,
    y1: number,
    x2: number,
    y2: number
  ): BezierEasing;
  spring(options?: SpringOptions): (t: number) => number;
}

export const easings: Easings;

export type TransitionStyle = "popin" | "slide" | "fade" | "none";

export type SlideDirection = "bottom" | "top" | "left" | "right";

export interface WindowTransitionConfig {
  enabled?: boolean;
  style?: TransitionStyle;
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
}

export default function animations(
  ura: ExtensionAPI,
  options?: AnimationsOptions
): Disposable;
