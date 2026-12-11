import type { TransitionStyleStrategy } from "../types.js";
import {
  fadeCloseFields,
  fadeOpenFields,
  rotationField,
} from "./shared.js";

/** Opacity-only transition at the target geometry. */
export const fade: TransitionStyleStrategy = {
  open(to, settings, base) {
    return {
      ...base,
      from: { ...to },
      ...fadeOpenFields(settings),
      ...rotationField(settings),
    };
  },
  close(from, settings, base) {
    return {
      ...base,
      from: { ...from },
      ...fadeCloseFields(settings),
      ...rotationField(settings),
    };
  },
};
