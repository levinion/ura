import type { EasingSpec, ExtensionAPI } from "ura";
import { easings } from "./easings.js";
import { resolveStyle } from "./styles/index.js";
import type {
  AnimationsController,
  AnimationsOptions,
  BaseTransitionOptions,
  WindowMoveConfig,
  TransitionStyleStrategy,
  WindowTransitionConfig,
} from "./types.js";

export { easings } from "./easings.js";

/** Identity helper for typed custom transition styles. */
export function defineStyle(
  strategy: TransitionStyleStrategy,
): TransitionStyleStrategy {
  return strategy;
}
export type {
  AnimationsController,
  AnimationsOptions,
  BaseTransitionOptions,
  BezierEasing,
  SlideDirection,
  SpringOptions,
  TransitionStyleName,
  TransitionStyleStrategy,
  WindowMoveConfig,
  WindowTransitionConfig,
} from "./types.js";

type Resolved<T extends object> = T & { enabled: boolean };

function resolveCategory<T extends { enabled?: boolean }>(
  defaults: T,
  value: T | false | undefined,
  globalEnabled: boolean,
): Resolved<T> {
  if (value === false) return { ...defaults, enabled: false };
  const overrides: T = value ?? ({} as T);
  return {
    ...defaults,
    ...overrides,
    enabled: globalEnabled && (overrides.enabled ?? defaults.enabled ?? globalEnabled),
  };
}

export default function animations(
  ura: ExtensionAPI,
  options: AnimationsOptions = {},
): AnimationsController {
  const global = {
    enabled: options.enabled ?? true,
    slowdown: Math.max(0, options.slowdown ?? 1),
    duration: Math.max(0, options.duration ?? 200),
    easing: (options.easing ?? easings.easeOutCubic) as EasingSpec,
  };

  const open: Resolved<WindowTransitionConfig> = resolveCategory(
    { enabled: true, style: "popin", scale: 0.88, fade: true },
    options.window_open,
    global.enabled,
  );
  const move: Resolved<WindowMoveConfig> = resolveCategory(
    { enabled: true },
    options.window_move,
    global.enabled,
  );
  const close: Resolved<WindowTransitionConfig> = resolveCategory(
    { enabled: true, style: "fade", fade: true },
    options.window_close,
    global.enabled,
  );
  const styles: Record<string, TransitionStyleStrategy> = {
    ...options.styles,
  };

  // Windows that already opened before this scope registered (e.g. layouts
  // was used first) count as seen, so the open animation fires at most once
  // per new window regardless of registration order.
  const seen = new Set(
    ura.window
      .all()
      .filter((window) => window.mapped)
      .map((window) => window.id),
  );

  function baseFor(
    settings: WindowTransitionConfig | WindowMoveConfig,
  ): BaseTransitionOptions {
    return {
      duration: Math.max(
        0,
        Math.round((settings.duration ?? global.duration) * global.slowdown),
      ),
      easing: settings.easing ?? global.easing,
    };
  }

  ura.registerTransition((context) => {
    if (!global.enabled) return undefined;
    const window = context.window;
    if (!seen.has(window.id)) {
      seen.add(window.id);
      if (open.enabled) {
        const opened = resolveStyle(open.style, styles).open(
          context.to,
          open,
          baseFor(open),
        );
        if (opened) return opened;
      }
    }
    if (!move.enabled) return undefined;
    return baseFor(move);
  });

  ura.on("window.map", (event) => {
    const id = event.id;
    if (seen.has(id)) return;
    seen.add(id);
    if (!global.enabled || !open.enabled) return;
    const window = ura.window.get(id);
    if (!window) return;
    const to = window.rect;
    const opened = resolveStyle(open.style, styles).open(to, open, baseFor(open));
    if (opened) window.setGeometry(to, opened);
  });

  ura.on("window.pre_unmap", (event) => {
    const id = event.id;
    seen.delete(id);
    if (!global.enabled || !close.enabled) return;
    const window = ura.window.get(id);
    if (!window) return;
    const from = window.rect;
    const base = baseFor(close);
    const closed = resolveStyle(close.style, styles).close(from, close, base);
    if (!closed?.from) return;
    const dest = closed.from;
    window.setGeometry(dest, {
      duration: closed.duration ?? base.duration,
      easing: closed.easing ?? base.easing,
      ...(closed.opacity === undefined ? {} : { opacity: closed.opacity }),
      ...(closed.rotation === undefined
        ? {}
        : { rotation: closed.rotation }),
    });
  });

  ura.on(["window.close", "window.unmap"], (data) => {
    seen.delete(data.id);
  });

  ura.onDispose(() => {
    seen.clear();
  });

  if (options.keybinds?.toggle) {
    const toggle = options.keybinds.toggle;
    for (const combo of Array.isArray(toggle) ? toggle : [toggle])
      ura.registerKeybind(
        combo,
        () => {
          global.enabled = !global.enabled;
        },
        { description: "Toggle animations" },
      );
  }

  return {
    isEnabled: () => global.enabled,
    setEnabled: (flag) => {
      global.enabled = Boolean(flag);
    },
    setSlowdown: (factor) => {
      global.slowdown = Math.max(0, factor);
    },
    registerStyle: (name, style) => {
      styles[name] = style;
    },
  };
}
