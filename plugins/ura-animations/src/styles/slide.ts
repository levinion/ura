import type { TransitionStyleStrategy } from "../types.js";
import {
  fadeCloseFields,
  fadeOpenFields,
  rotationField,
  shiftedRect,
} from "./shared.js";

/** Starts shifted away from the target, optionally fading/rotating in. */
export const slide: TransitionStyleStrategy = {
  open(to, settings, base) {
    return {
      ...base,
      from: shiftedRect(
        to,
        settings.direction ?? "bottom",
        settings.distance ?? 48,
      ),
      ...fadeOpenFields(settings),
      ...rotationField(settings),
    };
  },
  close(from, settings, base) {
    return {
      ...base,
      from: shiftedRect(
        from,
        settings.direction ?? "bottom",
        settings.distance ?? 48,
      ),
      ...fadeCloseFields(settings),
      ...rotationField(settings),
    };
  },
};
