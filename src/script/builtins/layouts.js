const TILE_EVENTS = [
  "window.map",
  "window.unmap",
  "window.close",
  "window.tags",
  "output.tags",
  "output.usable_geometry",
  "output.add",
  "output.resume",
];

function outer_edges(outer) {
  if (typeof outer === "number") {
    return { top: outer, right: outer, bottom: outer, left: outer };
  }
  return {
    top: Number(outer?.top ?? 0),
    right: Number(outer?.right ?? 0),
    bottom: Number(outer?.bottom ?? 0),
    left: Number(outer?.left ?? 0),
  };
}

function output_for(ura, win) {
  return ura.output.get(win.output) ?? ura.output.focused();
}

function visible_windows(ura, output) {
  return ura.window
    .all()
    .filter(
      (win) =>
        win.mapped &&
        !win.floating &&
        !win.fullscreen &&
        win.tags.some((tag) => output.tags.includes(tag))
    );
}

function weight_of(weights, id) {
  const weight = weights.get(id);
  return Number.isFinite(weight) && weight >= 0.1 ? weight : 1;
}

function set_weight(weights, id, weight) {
  weights.set(id, Math.max(0.1, Number(weight)));
}

function make_tiler(
  ura,
  weights,
  monocled,
  hidden,
  animation,
  inner,
  outer
) {
  return (output) => {
    const windows = visible_windows(ura, output).filter(
      (win) => !monocled.has(win.id) && !hidden.has(win.id)
    );
    if (windows.length === 0) return;

    const edges = outer_edges(outer);
    const gap = Math.max(0, Number(inner));
    const available_width = Math.max(
      0,
      output.usable_width -
        edges.left -
        edges.right -
        gap * (windows.length - 1)
    );
    const height = Math.max(
      0,
      output.usable_height - edges.top - edges.bottom
    );
    const total_weight = windows.reduce(
      (sum, win) => sum + weight_of(weights, win.id),
      0
    );
    if (total_weight <= 0) return;

    let x = output.usable_x + edges.left;
    const y = output.usable_y + edges.top;
    for (const win of windows) {
      const weight = weight_of(weights, win.id);
      const width = available_width * (weight / total_weight);
      win.setGeometry(
        Math.round(x),
        Math.round(y),
        Math.round(width),
        Math.round(height),
        animation
      );
      x += width + gap;
    }
  };
}

function focus_direction(ura, direction) {
  const current = ura.window.focused();
  if (!current) return;
  const cx = current.x + current.width / 2;
  const cy = current.y + current.height / 2;
  let best = null;
  let best_distance = Infinity;

  for (const win of ura.window.all()) {
    if (win.id === current.id || !win.mapped) continue;
    const dx = win.x + win.width / 2 - cx;
    const dy = win.y + win.height / 2 - cy;
    if (direction === "left" && dx >= 0) continue;
    if (direction === "right" && dx <= 0) continue;
    if (direction === "up" && dy >= 0) continue;
    if (direction === "down" && dy <= 0) continue;
    const distance = dx * dx + dy * dy;
    if (distance < best_distance) {
      best = win;
      best_distance = distance;
    }
  }

  best?.focus();
}

function register_focus_commands(ura) {
  const handles = [];
  for (const direction of ["left", "right", "up", "down"]) {
    handles.push(
      ura.registerCommand(`layout.focus-${direction}`, {
        description: `Focus the nearest window to the ${direction}`,
        handler: () => focus_direction(ura, direction),
      })
    );
  }
  return handles;
}

export function tiling(ura, options = {}) {
  const weights = new Map();
  const monocled = new Map();
  const hidden = new Set();
  const inner = Number(options.inner ?? 10);
  const outer = options.outer ?? 10;
  const animation = options.animation;
  const tile = make_tiler(
    ura,
    weights,
    monocled,
    hidden,
    animation,
    inner,
    outer
  );
  const handles = [];
  const retile = () => {
    for (const output of ura.output.all()) tile(output);
  };

  const focused_layout = () => {
    const win = ura.window.focused();
    if (!win) return null;
    const output = output_for(ura, win);
    return output ? { win, output } : null;
  };

  for (const event of TILE_EVENTS) {
    handles.push(
      ura.on(event, (data) => {
        const id = Number(data?.id);
        if (event === "window.map") hidden.delete(id);
        if (event === "window.unmap" || event === "window.close")
          hidden.add(id);
        if (event === "window.close") {
          weights.delete(id);
          monocled.delete(id);
        }
        retile();
      })
    );
  }

  handles.push(...register_focus_commands(ura));
  handles.push(
    ura.registerCommand("layout.expand", {
      description: "Increase the focused window's tiling weight",
      handler: (args) => {
        const target = focused_layout();
        if (!target) return;
        const ratio = Number(args?.ratio ?? 0.1);
        set_weight(
          weights,
          target.win.id,
          weight_of(weights, target.win.id) + ratio
        );
        tile(target.output);
      },
    }),
    ura.registerCommand("layout.shrink", {
      description: "Decrease the focused window's tiling weight",
      handler: (args) => {
        const target = focused_layout();
        if (!target) return;
        const ratio = Number(args?.ratio ?? 0.1);
        set_weight(
          weights,
          target.win.id,
          weight_of(weights, target.win.id) - ratio
        );
        tile(target.output);
      },
    }),
    ura.registerCommand("layout.toggle-monocle", {
      description: "Toggle the focused window's monocle state",
      handler: () => {
        const target = focused_layout();
        if (!target) return;
        const { win, output } = target;
        const previous = monocled.get(win.id);
        if (previous !== undefined) {
          monocled.delete(win.id);
          win.setZIndex(previous);
          tile(output);
          return;
        }
        if (win.floating || win.fullscreen) return;
        const raised =
          Math.max(0, ...ura.window.all().map((item) => item.z_index)) + 1;
        monocled.set(win.id, win.z_index);
        win.setZIndex(raised);
        win.setGeometry(
          Math.round(output.usable_x),
          Math.round(output.usable_y),
          Math.round(output.usable_width),
          Math.round(output.usable_height),
          animation
        );
      },
    })
  );

  retile();

  return {
    dispose() {
      for (const [id, z_index] of monocled)
        ura.window.get(id)?.setZIndex(z_index);
      for (const handle of handles) handle.dispose();
      weights.clear();
      monocled.clear();
      hidden.clear();
    },
  };
}

export function monocle(ura, options = {}) {
  const animation = options.animation;
  const handles = [];
  const tile = () => {
    for (const output of ura.output.all()) {
      for (const win of visible_windows(ura, output)) {
        win.setGeometry(
          Math.round(output.usable_x),
          Math.round(output.usable_y),
          Math.round(output.usable_width),
          Math.round(output.usable_height),
          animation
        );
      }
    }
  };
  for (const event of TILE_EVENTS) handles.push(ura.on(event, tile));
  tile();
  return {
    dispose() {
      for (const handle of handles) handle.dispose();
    },
  };
}

export function floating(ura) {
  const handles = register_focus_commands(ura);
  return {
    dispose() {
      for (const handle of handles) handle.dispose();
    },
  };
}

export default tiling;
