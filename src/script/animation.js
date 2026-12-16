// Built-in animation engine behind `ura.animation`.
//
// The engine owns transition orchestration: category resolution
// (open/move/close), seen-window tracking with tag-switch safety,
// and the transition resolver. Concrete easing curves live below;
// concrete styles are registered by packs (for example the official
// ura-animations plugin) through `ura.animation.registerStyle()`.
//
// Animations are disabled out of the box; calling
// `ura.animation.configure()` enables them unless `enabled: false`
// is passed explicitly.

/** Pure easing curves and constructors. No compositor dependency. */
export const easings = {
  linear: "linear",
  easeInQuad: [0.11, 0, 0.5, 0],
  easeOutQuad: [0.5, 1, 0.89, 1],
  easeInOutQuad: [0.45, 0, 0.55, 1],
  easeInCubic: [0.32, 0, 0.67, 0],
  easeOutCubic: [0.33, 1, 0.68, 1],
  easeInOutCubic: [0.65, 0, 0.35, 1],
  easeOutExpo: [0.16, 1, 0.3, 1],
  easeInOutSine: [0.37, 0, 0.63, 1],
  cubicBezier(x1, y1, x2, y2) {
    return [x1, y1, x2, y2];
  },
  spring({ stiffness = 300, damping = 26 } = {}) {
    const omega = Math.sqrt(Math.max(0.0001, stiffness));
    const zeta = Math.max(0, damping) / (2 * omega);
    const raw = (t) => {
      if (zeta < 1) {
        const damped = omega * Math.sqrt(1 - zeta * zeta);
        return (1 -
          Math.exp(-zeta * omega * t) *
          (Math.cos(damped * t) +
            (Math.sin(damped * t) * zeta * omega) / damped));
      }
      if (Math.abs(zeta - 1) < 0.0001) {
        return 1 - Math.exp(-omega * t) * (1 + omega * t);
      }
      const root = Math.sqrt(Math.max(0, zeta * zeta - 1));
      const r1 = -omega * (zeta - root);
      const r2 = -omega * (zeta + root);
      return 1 - (r2 * Math.exp(r1 * t) - r1 * Math.exp(r2 * t)) / (r2 - r1);
    };
    const end = raw(1);
    return (t) => {
      if (t <= 0)
        return 0;
      if (t >= 1)
        return 1;
      return end === 0 ? t : raw(t) / end;
    };
  },
};

function resolveCategory(defaults, value, globalEnabled) {
  if (value === false)
    return { ...defaults, enabled: false };
  const overrides = value ?? {};
  return {
    ...defaults,
    ...overrides,
    enabled: globalEnabled && (overrides.enabled ?? defaults.enabled ?? globalEnabled),
  };
}

export function createAnimationEngine(host) {
  const ura = host.ura;
  const global = {
    enabled: false,
    slowdown: 1,
    duration: 200,
    easing: easings.easeOutCubic,
  };
  let openResolver = null;
  let moveResolver = null;
  let closeResolver = null;
  let open = resolveCategory(
    { enabled: true, style: "popin", scale: 0.88, fade: true },
    undefined,
    false
  );
  let move = resolveCategory({ enabled: true }, undefined, false);
  let close = resolveCategory(
    { enabled: true, style: "fade", fade: true },
    undefined,
    false
  );
  // name -> { style, scope }
  const styles = new Map();
  let keybindsScope = null;
  // Scope that last called configure(); the transition resolver and
  // open/close handlers stay inert until a scope configures the
  // engine, and go inert again when that scope is disposed.
  let configuredScope = null;

  // Windows that already opened before this engine registered count
  // as seen, so the open animation fires at most once per new window.
  const seen = new Set(ura.window
    .all()
    .filter((window) => window.mapped)
    .map((window) => window.id));

  function resolveStyle(style) {
    if (style !== null && typeof style === "object")
      return style;
    if (typeof style !== "string")
      return null;
    return styles.get(style)?.style ?? null;
  }

  function baseFor(settings) {
    return {
      duration: Math.max(
        0,
        Math.round((settings.duration ?? global.duration) * global.slowdown)
      ),
      easing: settings.easing ?? global.easing,
    };
  }

  host.registerTransition((context) => {
    if (!global.enabled || configuredScope === null)
      return undefined;
    const window = context.window;
    if (!seen.has(window.id)) {
      seen.add(window.id);
      if (openResolver) {
        const opened = openResolver({ window, to: context.to, base: baseFor(open) });
        if (opened)
          return opened;
      } else if (open.enabled) {
        const style = resolveStyle(open.style);
        const opened = style?.open?.(context.to, open, baseFor(open), window);
        if (opened)
          return opened;
      }
    }
    if (moveResolver) {
      const moved = moveResolver({ window, from: window.rect, to: context.to, kind: context.kind, base: baseFor(move) });
      if (moved)
        return moved;
    } else if (move.enabled && move.style) {
      const style = resolveStyle(move.style);
      const moved = style?.move?.({ window, from: window.rect, to: context.to, kind: context.kind, settings: move, base: baseFor(move) });
      if (moved)
        return moved;
    }
    if (!move.enabled)
      return undefined;
    return baseFor(move);
  });

  host.on("window.map", (event) => {
    const id = event.id;
    // Re-maps after a tag switch are not fresh opens: mark seen and
    // skip the open animation.
    if (event.initial === false) {
      seen.add(id);
      return;
    }
    if (seen.has(id))
      return;
    seen.add(id);
    if (!global.enabled || configuredScope === null || (!openResolver && !open.enabled))
      return;
    const window = ura.window.get(id);
    if (!window)
      return;
    const to = window.rect;
    const opened = openResolver
      ? openResolver({ window, to, base: baseFor(open) })
      : resolveStyle(open.style)?.open?.(to, open, baseFor(open), window);
    if (opened)
      window.setGeometry(to, opened);
  });

  host.on("window.pre_unmap", (event) => {
    // Tag switches hide and re-show the window; that is neither a
    // close nor a fresh open, so keep it seen and stay silent.
    if (event.tag_switch === true)
      return;
    const id = event.id;
    seen.delete(id);
    if (!global.enabled || configuredScope === null || (!closeResolver && !close.enabled))
      return;
    const window = ura.window.get(id);
    if (!window)
      return;
    const from = window.rect;
    const base = baseFor(close);
    const closed = closeResolver
      ? closeResolver({ window, from, base })
      : resolveStyle(close.style)?.close?.(from, close, base, window);
    if (!closed?.from)
      return;
    const duration = closed.duration ?? base.duration;
    if (!(duration > 0))
      return;
    const dest = closed.from;
    window.animateClose(dest, {
      duration,
      easing: closed.easing ?? base.easing,
      ...(closed.opacity === undefined ? {} : { opacity: closed.opacity }),
      ...(closed.rotation === undefined
        ? {}
        : { rotation: closed.rotation }),
    });
  });

  host.on("window.close", (data) => {
    seen.delete(data.id);
  });
  host.on("window.unmap", (data) => {
    if (data.tag_switch !== true)
      seen.delete(data.id);
  });

  function registerStyle(name, style, scope) {
    const owner = scope ?? "global";
    const entry = { style, scope: owner };
    styles.set(name, entry);
    return {
      dispose() {
        if (styles.get(name) === entry)
          styles.delete(name);
      },
    };
  }

  function listStyles() {
    return [...styles.keys()];
  }

  function configure(options = {}, scope) {
    const owner = scope ?? "global";
    configuredScope = owner;
    // Windows already mapped when animations are (re)configured
    // count as seen, so enabling animations mid-session does not
    // replay the open transition on their next geometry change.
    for (const window of ura.window.all())
      if (window.mapped)
        seen.add(window.id);
    if (options.enabled !== undefined)
      global.enabled = Boolean(options.enabled);
    else
      global.enabled = true;
    if (typeof options.slowdown === "number")
      global.slowdown = Math.max(0, options.slowdown);
    if (typeof options.duration === "number")
      global.duration = Math.max(0, options.duration);
    if (options.easing !== undefined)
      global.easing = options.easing;
    openResolver = typeof options.window_open === "function" ? options.window_open : null;
    moveResolver = typeof options.window_move === "function" ? options.window_move : null;
    closeResolver = typeof options.window_close === "function" ? options.window_close : null;
    open = resolveCategory(
      { enabled: true, style: "popin", scale: 0.88, fade: true },
      openResolver ? undefined : options.window_open,
      global.enabled
    );
    move = resolveCategory(
      { enabled: true },
      moveResolver ? undefined : options.window_move,
      global.enabled
    );
    close = resolveCategory(
      { enabled: true, style: "fade", fade: true },
      closeResolver ? undefined : options.window_close,
      global.enabled
    );
    if (options.styles && typeof options.styles === "object") {
      for (const [name, style] of Object.entries(options.styles))
        styles.set(name, { style, scope: owner });
    }
    if (keybindsScope === null && options.keybinds?.toggle) {
      keybindsScope = owner;
      const toggle = options.keybinds.toggle;
      for (const combo of Array.isArray(toggle) ? toggle : [toggle])
        host.registerKeybind(combo, () => {
          global.enabled = !global.enabled;
        }, { description: "Toggle animations" }, owner);
    }
  }

  const api = {
    easings,
    registerStyle: (name, style) => registerStyle(name, style),
    listStyles,
    configure: (options) => configure(options),
    isEnabled: () => global.enabled,
    setEnabled: (flag) => {
      global.enabled = Boolean(flag);
    },
    setSlowdown: (factor) => {
      global.slowdown = Math.max(0, factor);
    },
    defineStyle: (style) => style,
  };

  host.registerCommand("animation.status", {
    description: "Report animation engine status",
    handler: () => ({
      enabled: global.enabled,
      slowdown: global.slowdown,
      duration: global.duration,
      styles: listStyles(),
    }),
  });
  host.registerCommand("animation.toggle", {
    description: "Toggle animations on or off",
    handler: () => {
      global.enabled = !global.enabled;
      return { enabled: global.enabled };
    },
  });
  host.registerCommand("animation.enable", {
    description: "Enable animations",
    handler: () => {
      global.enabled = true;
      return { enabled: global.enabled };
    },
  });
  host.registerCommand("animation.disable", {
    description: "Disable animations",
    handler: () => {
      global.enabled = false;
      return { enabled: global.enabled };
    },
  });
  host.registerCommand("animation.list_styles", {
    description: "List registered animation styles",
    handler: () => listStyles(),
  });

  function facade(scope) {
    return {
      ...api,
      registerStyle: (name, style) => registerStyle(name, style, scope),
      configure: (options) => configure(options, scope),
    };
  }

  function disposeScope(scope) {
    for (const [name, entry] of [...styles.entries()])
      if (entry.scope === scope)
        styles.delete(name);
    if (configuredScope === scope)
      configuredScope = null;
    if (keybindsScope === scope)
      keybindsScope = null;
  }

  return { api, facade, disposeScope };
}
