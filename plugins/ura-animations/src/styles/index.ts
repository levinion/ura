import type {
  TransitionStyleStrategy,
  WindowTransitionConfig,
} from "../types.js";
import { fade } from "./fade.js";
import { none } from "./none.js";
import { popin } from "./popin.js";
import { slide } from "./slide.js";

export const builtinStyles: Record<string, TransitionStyleStrategy> = {
  popin,
  slide,
  fade,
  none,
};

export function resolveStyle(
  style: WindowTransitionConfig["style"],
  custom?: Record<string, TransitionStyleStrategy>,
): TransitionStyleStrategy {
  if (style !== null && typeof style === "object") return style;
  const name = typeof style === "string" ? style : "popin";
  return custom?.[name] ?? builtinStyles[name] ?? popin;
}

export { fade, none, popin, slide };
