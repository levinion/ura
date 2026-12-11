import type { BezierEasing, SpringOptions } from "./types.js";

/** Pure easing curves and constructors. No compositor dependency. */
export const easings = {
  linear: "linear",
  easeInQuad: [0.11, 0, 0.5, 0] as BezierEasing,
  easeOutQuad: [0.5, 1, 0.89, 1] as BezierEasing,
  easeInOutQuad: [0.45, 0, 0.55, 1] as BezierEasing,
  easeInCubic: [0.32, 0, 0.67, 0] as BezierEasing,
  easeOutCubic: [0.33, 1, 0.68, 1] as BezierEasing,
  easeInOutCubic: [0.65, 0, 0.35, 1] as BezierEasing,
  easeOutExpo: [0.16, 1, 0.3, 1] as BezierEasing,
  easeInOutSine: [0.37, 0, 0.63, 1] as BezierEasing,

  cubicBezier(
    x1: number,
    y1: number,
    x2: number,
    y2: number,
  ): BezierEasing {
    return [x1, y1, x2, y2];
  },

  spring(
    { stiffness = 300, damping = 26 }: SpringOptions = {},
  ): (t: number) => number {
    const omega = Math.sqrt(Math.max(0.0001, stiffness));
    const zeta = Math.max(0, damping) / (2 * omega);
    const raw = (t: number): number => {
      if (zeta < 1) {
        const damped = omega * Math.sqrt(1 - zeta * zeta);
        return (
          1 -
          Math.exp(-zeta * omega * t) *
            (Math.cos(damped * t) +
              ((zeta * omega) / damped) * Math.sin(damped * t))
        );
      }
      if (Math.abs(zeta - 1) < 0.0001) {
        return 1 - Math.exp(-omega * t) * (1 + omega * t);
      }
      const root = Math.sqrt(zeta * zeta - 1);
      const r1 = -omega * (zeta - root);
      const r2 = -omega * (zeta + root);
      return 1 - (r2 * Math.exp(r1 * t) - r1 * Math.exp(r2 * t)) / (r2 - r1);
    };
    const end = raw(1);
    return (t: number): number => {
      if (t <= 0) return 0;
      if (t >= 1) return 1;
      return end === 0 ? t : raw(t) / end;
    };
  },
};
