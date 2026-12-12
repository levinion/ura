// @ts-check

export function scaledRect(rect, scale) {
    const width = Math.round(rect.width * scale);
    const height = Math.round(rect.height * scale);
    return {
        x: Math.round(rect.x + (rect.width - width) / 2),
        y: Math.round(rect.y + (rect.height - height) / 2),
        width,
        height,
    };
}
export function shiftedRect(rect, direction, distance) {
    const shifted = { ...rect };
    if (direction === "top")
        shifted.y -= distance;
    else if (direction === "left")
        shifted.x -= distance;
    else if (direction === "right")
        shifted.x += distance;
    else
        shifted.y += distance;
    return shifted;
}
export function fadeOpenFields(settings) {
    return settings.fade === false ? {} : { from_opacity: 0, opacity: 1 };
}
export function fadeCloseFields(settings) {
    return settings.fade === false ? {} : { opacity: 0 };
}
export function rotationField(settings) {
    return settings.rotation === undefined
        ? {}
        : { rotation: settings.rotation };
}
