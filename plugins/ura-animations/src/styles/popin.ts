import type { TransitionStyleStrategy } from "../types.js";
import {
  fadeCloseFields,
  fadeOpenFields,
  rotationField,
  scaledRect,
} from "./shared.js";

/** Starts scaled toward the window center, optionally fading/rotating in. */
export const popin: TransitionStyleStrategy = {
  open(to, settings, base) {
    const scale = Math.min(1, Math.max(0.1001, settings.scale ?? 0.88));
    return {
      ...base,
      from: scaledRect(to, scale),
      ...fadeOpenFields(settings),
      ...rotationField(settings),
    };
  },
  close(from, settings, base) {
    const scale = Math.min(1, Math.max(0.1001, settings.scale ?? 0.88));
    return {
      ...base,
      from: scaledRect(from, scale),
      ...fadeCloseFields(settings),
      ...rotationField(settings),
    };
  },
};
