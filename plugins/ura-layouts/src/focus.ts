import type { Disposable, ExtensionAPI, WindowHandle } from "ura";
import type { DirectionalFocusOptions, FocusDirection } from "./types.js";

const DIRECTIONS: FocusDirection[] = ["left", "right", "up", "down"];

/**
 * Find the nearest mapped window in `direction` from `current` by center
 * distance. Returns null when nothing lies in that direction (windows
 * sharing the same center, as in monocle, never match).
 */
export function findNeighbor(
  windows: WindowHandle[],
  current: WindowHandle,
  direction: FocusDirection,
): WindowHandle | null {
  const crect = current.rect;
  const cx = crect.x + crect.width / 2;
  const cy = crect.y + crect.height / 2;
  let best: WindowHandle | null = null;
  let bestDistance = Infinity;

  for (const window of windows) {
    if (window.id === current.id || !window.mapped) continue;
    const rect = window.rect;
    const dx = rect.x + rect.width / 2 - cx;
    const dy = rect.y + rect.height / 2 - cy;
    if (direction === "left" && dx >= 0) continue;
    if (direction === "right" && dx <= 0) continue;
    if (direction === "up" && dy >= 0) continue;
    if (direction === "down" && dy <= 0) continue;
    const distance = dx * dx + dy * dy;
    if (distance < bestDistance) {
      bestDistance = distance;
      best = window;
    }
  }

  return best;
}

/**
 * Focus the nearest window in `direction` relative to the focused window.
 */
export function focusDirection(
  ura: ExtensionAPI,
  direction: FocusDirection,
): void {
  const current = ura.window.focused();
  if (!current) return;
  findNeighbor(ura.window.all(), current, direction)?.focus();
}

/**
 * Register the directional focus commands without a layout manager.
 */
export function directionalFocus(
  ura: ExtensionAPI,
  options: DirectionalFocusOptions = {},
): Disposable {
  const handles: Disposable[] = [];
  if (options.commands ?? true) {
    for (const direction of DIRECTIONS) {
      handles.push(
        ura.registerCommand(`layout.focus_${direction}`, {
          description: `Focus the nearest window to the ${direction}`,
          handler: () => focusDirection(ura, direction),
        }),
      );
    }
  }
  return {
    dispose() {
      for (const handle of handles) handle.dispose();
    },
  };
}
