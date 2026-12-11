import type { ExtensionAPI } from "ura";
import type { AnimationsOptions } from "./types.js";
export { easings } from "./easings.js";
export type { AnimationsOptions, BaseTransitionOptions, BezierEasing, SlideDirection, SpringOptions, TransitionStyleName, TransitionStyleStrategy, WindowMoveConfig, WindowTransitionConfig, } from "./types.js";
export default function animations(ura: ExtensionAPI, options?: AnimationsOptions): void;
