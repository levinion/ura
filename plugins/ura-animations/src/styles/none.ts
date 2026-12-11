import type { TransitionStyleStrategy } from "../types.js";

/** No animation. */
export const none: TransitionStyleStrategy = {
  open() {
    return undefined;
  },
  close() {
    return undefined;
  },
};
