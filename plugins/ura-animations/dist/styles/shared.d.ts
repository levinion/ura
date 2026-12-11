import type { Rect, SlideDirection } from "../types.js";
export declare function scaledRect(rect: Rect, scale: number): Rect;
export declare function shiftedRect(rect: Rect, direction: SlideDirection, distance: number): Rect;
export declare function fadeOpenFields(settings: {
    fade?: boolean;
}): {
    from_opacity?: number;
    opacity?: number;
};
export declare function fadeCloseFields(settings: {
    fade?: boolean;
}): {
    opacity?: number;
};
export declare function rotationField(settings: {
    rotation?: number;
}): {
    rotation?: number;
};
