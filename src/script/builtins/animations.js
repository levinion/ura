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

export default function animations(ura, options = {}) {
  const duration = Number(options.duration ?? 200);
  const easing = options.easing ?? easings.easeOutCubic;
  const handles = [];
  const shown = new Set();

  if (options.open ?? true) {
    handles.push(
      ura.on("window.map", (event) => {
        const win = ura.window.get(event.id);
        if (!win || shown.has(win.id)) return;
        shown.add(win.id);
        win.setOpacity(0);
        win.setOpacity(1, { duration, easing });
      })
    );
  }

  if (options.close ?? true) {
    handles.push(
      ura.on("window.pre_unmap", (event) => {
        shown.delete(Number(event.id));
        const win = ura.window.get(event.id);
        if (!win || win.opacity <= 0) return;
        win.setOpacity(0, { duration, easing });
      })
    );
  }

  return {
    dispose() {
      for (const handle of handles) handle.dispose();
    },
  };
}
