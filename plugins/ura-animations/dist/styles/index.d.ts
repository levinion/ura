import type { TransitionStyleStrategy, WindowTransitionConfig } from "../types.js";
import { fade } from "./fade.js";
import { none } from "./none.js";
import { popin } from "./popin.js";
import { slide } from "./slide.js";
export declare const builtinStyles: Record<string, TransitionStyleStrategy>;
export declare function resolveStyle(style: WindowTransitionConfig["style"], custom?: Record<string, TransitionStyleStrategy>): TransitionStyleStrategy;
export { fade, none, popin, slide };
