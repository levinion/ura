import type { TransitionStyleStrategy } from "../types.js";

/** No animation: settle on the target immediately. Returning undefined
 * would defer to the next resolver and fall back to a default move
 * animation from the current bounds, so return explicit instant options. */
export const none: TransitionStyleStrategy = {
  open(to, _settings, base) {
    return { ...base, duration: 0, from: { ...to } };
  },
  close(from, _settings, base) {
    return { ...base, duration: 0, from: { ...from } };
  },
};
