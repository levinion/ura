// Public TypeScript declarations for ura/animations. The runtime is
// plain ESM JavaScript under src/; this file only carries the types so
// init.js keeps full editor completion through jsconfig.json.
//
// The pack is a pure style collection: it registers every built-in
// style with the runtime animation engine (`ura.animation`) and
// returns that namespace. Orchestration types, easings, and options
// live in the "ura" module.

import type {
  AnimationApi,
  AnimationStyle,
  ExtensionAPI,
} from "ura";

export type {
  AnimationStyle,
  BaseTransitionOptions,
  BezierEasing,
  EasingsApi,
  SlideDirection,
  SpringOptions,
  WindowMoveConfig,
  WindowMoveContext,
  WindowTransitionConfig,
} from "ura";

export type TransitionStyleName = "popin" | "slide" | "fade" | "none";

/** Options accepted by the animations plugin (`ura.animation.configure`). */
export type AnimationsOptions = import("ura").AnimationConfigureOptions;

/** The built-in style pack registered with the animation engine. */
export declare const builtinStyles: Record<
  TransitionStyleName,
  AnimationStyle
>;

/** Identity helper for typed custom transition styles. */
export function defineStyle(style: AnimationStyle): AnimationStyle;

export default function animations(
  ura: ExtensionAPI,
  options?: AnimationsOptions,
): AnimationApi;
