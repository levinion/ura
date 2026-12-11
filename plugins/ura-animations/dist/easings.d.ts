import type { BezierEasing, SpringOptions } from "./types.js";
/** Pure easing curves and constructors. No compositor dependency. */
export declare const easings: {
    linear: string;
    easeInQuad: BezierEasing;
    easeOutQuad: BezierEasing;
    easeInOutQuad: BezierEasing;
    easeInCubic: BezierEasing;
    easeOutCubic: BezierEasing;
    easeInOutCubic: BezierEasing;
    easeOutExpo: BezierEasing;
    easeInOutSine: BezierEasing;
    cubicBezier(x1: number, y1: number, x2: number, y2: number): BezierEasing;
    spring({ stiffness, damping }?: SpringOptions): (t: number) => number;
};
