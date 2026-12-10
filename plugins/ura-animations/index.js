// @ts-check

function number_or(value, fallback) {
  const number = Number(value);
  return Number.isFinite(number) ? number : fallback;
}

function clamp(value, low, high) {
  return Math.min(high, Math.max(low, value));
}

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
    const omega = Math.sqrt(Math.max(0.0001, Number(stiffness)));
    const zeta = Math.max(0, Number(damping)) / (2 * omega);
    const raw = (t) => {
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
    return (t) => {
      if (t <= 0) return 0;
      if (t >= 1) return 1;
      return end === 0 ? t : raw(t) / end;
    };
  },
};

function category(base, value, global) {
  const overrides = value === true || value === undefined ? {} : value;
  const enabled =
    value === false
      ? false
      : (overrides.enabled ?? base.enabled ?? global.enabled);
  return {
    ...base,
    ...overrides,
    enabled: global.enabled && enabled,
  };
}

function scaled_rect(rect, scale) {
  const width = Math.round(rect.width * scale);
  const height = Math.round(rect.height * scale);
  return {
    x: Math.round(rect.x + (rect.width - width) / 2),
    y: Math.round(rect.y + (rect.height - height) / 2),
    width,
    height,
  };
}

function shifted_rect(rect, direction, distance) {
  const from = { ...rect };
  if (direction === "top") from.y -= distance;
  else if (direction === "left") from.x -= distance;
  else if (direction === "right") from.x += distance;
  else from.y += distance;
  return from;
}

function rotation_of(settings) {
  const rotation = Number(settings.rotation);
  return Number.isFinite(rotation) ? rotation : undefined;
}

/**
 * Hierarchical open/close/move animations for windows.
 * @param {import("ura").ExtensionAPI} ura
 * @param {import("./index").AnimationsOptions} [options]
 */
export default function animations(ura, options = {}) {
  const global = {
    enabled: options.enabled !== false,
    slowdown: Math.max(0, number_or(options.slowdown, 1)),
    duration: Math.max(0, number_or(options.duration, 200)),
    easing: options.easing ?? easings.easeOutCubic,
  };

  const open = category(
    { enabled: true, style: "popin", scale: 0.88, fade: true },
    options.window_open,
    global
  );
  const move = category({ enabled: true }, options.window_move, global);
  const close = category(
    { enabled: true, style: "fade", fade: true },
    options.window_close,
    global
  );

  const seen = new Set(
    ura.window
      .all()
      .filter((window) => window.mapped)
      .map((window) => window.id)
  );

  /** @param {{ duration?: number, easing?: import("ura").EasingSpec }} settings */
  function duration_of(settings) {
    const base = number_or(settings.duration, global.duration);
    return Math.max(0, Math.round(base * global.slowdown));
  }

  function easing_of(settings) {
    return settings.easing ?? global.easing;
  }

  function open_options(settings, to) {
    if (!global.enabled || !settings.enabled) return undefined;
    const style = settings.style ?? "popin";
    if (style === "none") return undefined;
    const base = { duration: duration_of(settings), easing: easing_of(settings) };
    const fade = settings.fade !== false;
    const rotation = rotation_of(settings);
    if (style === "fade")
      return {
        ...base,
        from: { ...to },
        ...(fade ? { from_opacity: 0, opacity: 1 } : {}),
        ...(rotation === undefined ? {} : { rotation }),
      };
    if (style === "slide") {
      const from = shifted_rect(
        to,
        settings.direction ?? "bottom",
        number_or(settings.distance, 48)
      );
      return {
        ...base,
        from,
        ...(fade ? { from_opacity: 0, opacity: 1 } : {}),
        ...(rotation === undefined ? {} : { rotation }),
      };
    }
    const scale = clamp(number_or(settings.scale, 0.88), 0.1001, 1);
    return {
      ...base,
      from: scaled_rect(to, scale),
      ...(fade ? { from_opacity: 0, opacity: 1 } : {}),
      ...(rotation === undefined ? {} : { rotation }),
    };
  }

  function close_geometry(settings, from) {
    const style = settings.style ?? "fade";
    if (style === "none") return undefined;
    if (style === "slide")
      return shifted_rect(
        from,
        settings.direction ?? "bottom",
        number_or(settings.distance, 48)
      );
    if (style === "fade") return { ...from };
    const scale = clamp(number_or(settings.scale, 0.88), 0.1001, 1);
    return scaled_rect(from, scale);
  }

  const handles = [];
  handles.push(
    ura.registerTransition((context) => {
      if (!global.enabled) return undefined;
      const window = context.window;
      if (!seen.has(window.id)) {
        seen.add(window.id);
        const options = open_options(open, context.to);
        if (options) return options;
      }
      if (!move.enabled) return undefined;
      return { duration: duration_of(move), easing: easing_of(move) };
    })
  );

  handles.push(
    ura.on("window.map", (event) => {
      const id = Number(event?.id);
      if (!Number.isFinite(id) || seen.has(id)) return;
      seen.add(id);
      if (!global.enabled || !open.enabled) return;
      if ((open.style ?? "popin") === "none") return;
      const window = ura.window.get(id);
      if (!window) return;
      const to = {
        x: window.x,
        y: window.y,
        width: window.width,
        height: window.height,
      };
      const options = open_options(open, to);
      if (options)
        window.setGeometry(to.x, to.y, to.width, to.height, options);
    })
  );

  handles.push(
    ura.on("window.pre_unmap", (event) => {
      const id = Number(event?.id);
      if (!Number.isFinite(id)) return;
      seen.delete(id);
      if (!global.enabled || !close.enabled) return;
      const window = ura.window.get(id);
      if (!window) return;
      const from = {
        x: window.x,
        y: window.y,
        width: window.width,
        height: window.height,
      };
      const to = close_geometry(close, from);
      if (!to) return;
      const settings = {
        duration: duration_of(close),
        easing: easing_of(close),
      };
      if (close.fade !== false) settings.opacity = 0;
      const rotation = rotation_of(close);
      if (rotation !== undefined) settings.rotation = rotation;
      window.setGeometry(to.x, to.y, to.width, to.height, settings);
    })
  );

  for (const event of ["window.close", "window.unmap"])
    handles.push(
      ura.on(event, (data) => {
        const id = Number(data?.id);
        if (Number.isFinite(id)) seen.delete(id);
      })
    );

  return {
    dispose() {
      for (const handle of handles) handle.dispose();
      seen.clear();
    },
  };
}
