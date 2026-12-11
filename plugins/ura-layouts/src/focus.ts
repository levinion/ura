import type { Disposable, ExtensionAPI } from "ura";
import type { DirectionalFocusOptions, FocusDirection } from "./types.js";

const DIRECTIONS: FocusDirection[] = ["left", "right", "up", "down"];

/**
 * Focus the nearest window in `direction` relative to the focused window.
 */
export function focusDirection(
  ura: ExtensionAPI,
  direction: FocusDirection,
): void {
  const current = ura.window.focused();
  if (!current) return;
  const crect = current.rect;
  const cx = crect.x + crect.width / 2;
  const cy = crect.y + crect.height / 2;
  let best: ReturnType<typeof ura.window.all>[number] | null = null;
  let bestDistance = Infinity;

  for (const window of ura.window.all()) {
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

  best?.focus();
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
