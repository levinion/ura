import type { TransitionStyleStrategy } from "../types.js";
/** No animation: settle on the target immediately. Returning undefined
 * would defer to the next resolver and fall back to a default move
 * animation from the current bounds, so return explicit instant options. */
export declare const none: TransitionStyleStrategy;
