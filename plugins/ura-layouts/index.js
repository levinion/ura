// @ts-check

const DIRECTIONS = ["left", "right", "up", "down"];

const RETILE_EVENTS = [
  "window.map",
  "window.unmap",
  "window.close",
  "window.tags",
  "output.tags",
  "output.usable_geometry",
  "output.add",
  "output.resume",
];

const LAYOUT_NAMES = ["tiling", "master_stack", "monocle", "floating"];

function number_or(value, fallback) {
  const number = Number(value);
  return Number.isFinite(number) ? number : fallback;
}

function outer_edges(outer) {
  if (typeof outer === "number")
    return {
      top: number_or(outer, 0),
      right: number_or(outer, 0),
      bottom: number_or(outer, 0),
      left: number_or(outer, 0),
    };
  return {
    top: number_or(outer?.top, 0),
    right: number_or(outer?.right, 0),
    bottom: number_or(outer?.bottom, 0),
    left: number_or(outer?.left, 0),
  };
}

function tiling_area(output, outer) {
  const edges = outer_edges(outer);
  return {
    x: output.usable_x + edges.left,
    y: output.usable_y + edges.top,
    width: Math.max(0, output.usable_width - edges.left - edges.right),
    height: Math.max(0, output.usable_height - edges.top - edges.bottom),
  };
}

function output_for(ura, window) {
  return ura.output.get(window.output) ?? ura.output.focused();
}

function visible_windows(ura, output) {
  return ura.window
    .all()
    .filter(
      (window) =>
        window.mapped &&
        !window.floating &&
        !window.fullscreen &&
        window.tags.some((tag) => output.tags.includes(tag))
    );
}

/**
 * Focus the nearest window in `direction` relative to the focused window.
 * @param {import("ura").ExtensionAPI} ura
 * @param {"left" | "right" | "up" | "down"} direction
 */
export function focusDirection(ura, direction) {
  const current = ura.window.focused();
  if (!current) return;
  const cx = current.x + current.width / 2;
  const cy = current.y + current.height / 2;
  let best = null;
  let best_distance = Infinity;

  for (const window of ura.window.all()) {
    if (window.id === current.id || !window.mapped) continue;
    const dx = window.x + window.width / 2 - cx;
    const dy = window.y + window.height / 2 - cy;
    if (direction === "left" && dx >= 0) continue;
    if (direction === "right" && dx <= 0) continue;
    if (direction === "up" && dy >= 0) continue;
    if (direction === "down" && dy <= 0) continue;
    const distance = dx * dx + dy * dy;
    if (distance < best_distance) {
      best = window;
      best_distance = distance;
    }
  }

  best?.focus();
}

/**
 * Register the directional focus commands without a layout manager.
 * @param {import("ura").ExtensionAPI} ura
 * @param {{ commands?: boolean }} [options]
 */
export function directionalFocus(ura, options = {}) {
  const handles = [];
  if (options.commands !== false) {
    for (const direction of DIRECTIONS) {
      handles.push(
        ura.registerCommand(`layout.focus_${direction}`, {
          description: `Focus the nearest window to the ${direction}`,
          handler: () => focusDirection(ura, direction),
        })
      );
    }
  }
  return {
    dispose() {
      for (const handle of handles) handle.dispose();
    },
  };
}

/**
 * Multi-layout manager for tiling, master_stack, monocle, and floating.
 * @param {import("ura").ExtensionAPI} ura
 * @param {import("./index").LayoutsOptions} [options]
 */
export default function layouts(ura, options = {}) {
  const config = {
    default: LAYOUT_NAMES.includes(options.default)
      ? options.default
      : "tiling",
    order:
      Array.isArray(options.order) && options.order.length > 0
        ? options.order.filter((name) => LAYOUT_NAMES.includes(name))
        : LAYOUT_NAMES,
    scope: options.scope === "output" ? "output" : "tag",
    inner: number_or(options.inner, 10),
    outer: options.outer ?? 10,
    master_ratio: number_or(options.master_ratio, 0.55),
    resize_step: number_or(options.resize_step, 0.05),
    min_fraction: number_or(options.min_fraction, 0.1),
    focus_commands: options.focus_commands !== false,
  };
  if (config.order.length === 0) config.order = LAYOUT_NAMES;

  /** @type {Map<string, string>} */
  const active = new Map();
  /** @type {Map<string, string>} */
  const previous = new Map();
  /** @type {Map<string, Map<number, number>>} */
  const fractions = new Map();
  /** @type {Map<string, number>} */
  const ratios = new Map();
  /** @type {Set<number>} */
  const placed = new Set();
  const handles = [];

  function scope_key(output) {
    if (!output) return config.scope === "output" ? "output:0" : "tag:0";
    if (config.scope === "output") return `output:${output.id}`;
    return `tag:${output.id}:${output.tags[0] ?? ":1"}`;
  }

  function layout_for(output) {
    return active.get(scope_key(output)) ?? config.default;
  }

  function fraction_map(key) {
    let map = fractions.get(key);
    if (!map) {
      map = new Map();
      fractions.set(key, map);
    }
    return map;
  }

  function master_ratio(key) {
    return ratios.get(key) ?? config.master_ratio;
  }

  function set_master_ratio(key, ratio) {
    ratios.set(key, Math.min(0.8, Math.max(0.2, ratio)));
  }

  function tiling_fractions(key, ids) {
    const map = fraction_map(key);
    for (const id of [...map.keys()])
      if (!ids.includes(id)) map.delete(id);

    for (const id of ids) {
      if (map.has(id)) continue;
      const count = map.size;
      const scale = count / (count + 1);
      for (const [existing, value] of map) map.set(existing, value * scale);
      map.set(id, 1 / (count + 1));
    }

    let total = 0;
    for (const value of map.values()) total += value;
    if (total > 0)
      for (const [id, value] of map) map.set(id, value / total);
    return map;
  }

  function layout_tiling(output, windows, key) {
    if (windows.length === 0) return;
    const area = tiling_area(output, config.outer);
    const map = tiling_fractions(
      key,
      windows.map((window) => window.id)
    );
    const gap = Math.max(0, config.inner);
    const available = Math.max(0, area.width - gap * (windows.length - 1));
    let x = area.x;
    for (const window of windows) {
      const width = available * (map.get(window.id) ?? 0);
      window.setGeometry(
        Math.round(x),
        Math.round(area.y),
        Math.round(width),
        Math.round(area.height)
      );
      x += width + gap;
    }
  }

  function layout_master_stack(output, windows, key) {
    if (windows.length === 0) return;
    const area = tiling_area(output, config.outer);
    if (windows.length === 1) {
      windows[0].setGeometry(
        Math.round(area.x),
        Math.round(area.y),
        Math.round(area.width),
        Math.round(area.height)
      );
      return;
    }
    const gap = Math.max(0, config.inner);
    const available = Math.max(0, area.width - gap);
    const master_width = available * master_ratio(key);
    windows[0].setGeometry(
      Math.round(area.x),
      Math.round(area.y),
      Math.round(master_width),
      Math.round(area.height)
    );
    const stack = windows.slice(1);
    const stack_x = area.x + master_width + gap;
    const stack_width = Math.max(0, available - master_width);
    const stack_height = Math.max(0, area.height - gap * (stack.length - 1));
    const each = stack.length > 0 ? stack_height / stack.length : 0;
    let y = area.y;
    for (const window of stack) {
      window.setGeometry(
        Math.round(stack_x),
        Math.round(y),
        Math.round(stack_width),
        Math.round(each)
      );
      y += each + gap;
    }
  }

  function layout_monocle(output, windows) {
    if (windows.length === 0) return;
    const area = tiling_area(output, config.outer);
    for (const window of windows)
      window.setGeometry(
        Math.round(area.x),
        Math.round(area.y),
        Math.round(area.width),
        Math.round(area.height)
      );
  }

  function retile(output) {
    if (!output) return;
    const windows = visible_windows(ura, output);
    const key = scope_key(output);
    const name = layout_for(output);
    if (name === "tiling") layout_tiling(output, windows, key);
    else if (name === "master_stack") layout_master_stack(output, windows, key);
    else if (name === "monocle") layout_monocle(output, windows);
  }

  function retile_all() {
    for (const output of ura.output.all()) retile(output);
  }

  function focused_output() {
    const window = ura.window.focused();
    if (window) {
      const output = output_for(ura, window);
      if (output) return output;
    }
    return ura.output.focused();
  }

  function switch_layout(output, name, remember) {
    if (!output || !LAYOUT_NAMES.includes(name)) return;
    const key = scope_key(output);
    const current = layout_for(output);
    if (remember && current !== name) previous.set(key, current);
    active.set(key, name);
    if (current !== name)
      ura.emit("layout.change", {
        layout: name,
        previous: current,
        scope: key,
      });
    retile(output);
  }

  function cycle_layout(output, step) {
    if (!output) return;
    const current = layout_for(output);
    const index = config.order.indexOf(current);
    const next_index =
      ((index < 0 ? 0 : index) + step + config.order.length) %
      config.order.length;
    switch_layout(output, config.order[next_index], true);
  }

  function resize_focused(direction, args) {
    const window = ura.window.focused();
    if (!window) return;
    const output = output_for(ura, window);
    if (!output) return;
    const step = number_or(
      Array.isArray(args) ? args[0] : args?.step,
      config.resize_step
    );
    const name = layout_for(output);
    const key = scope_key(output);

    if (name === "master_stack") {
      const delta = direction === "expand" ? step : -step;
      set_master_ratio(key, master_ratio(key) + delta);
      retile(output);
      return;
    }
    if (name !== "tiling") return;

    const windows = visible_windows(ura, output);
    const count = windows.length;
    if (count <= 1) return;
    const index = windows.findIndex((item) => item.id === window.id);
    if (index < 0) return;

    const map = tiling_fractions(
      key,
      windows.map((item) => item.id)
    );
    const focused_id = windows[index].id;
    const neighbor_index = index + 1 < count ? index + 1 : index - 1;
    const neighbor_id = windows[neighbor_index].id;

    const focused = map.get(focused_id) ?? 0;
    const neighbor = map.get(neighbor_id) ?? 0;
    const pair = focused + neighbor;
    const min = Math.max(0.01, Math.min(0.49, config.min_fraction));
    const lower = Math.max(min, pair - (1 - min * (count - 2)));
    const upper = Math.min(1 - min * (count - 1), pair - min);
    if (lower >= upper) return;

    const delta = direction === "expand" ? step : -step;
    const target = Math.min(upper, Math.max(lower, focused + delta));
    map.set(focused_id, target);
    map.set(neighbor_id, pair - target);
    retile(output);
  }

  function center_floating(window) {
    if (placed.has(window.id) || window.fullscreen) return;
    const output = output_for(ura, window);
    if (!output || layout_for(output) !== "floating") return;
    if (window.width <= 0 || window.height <= 0) return;
    placed.add(window.id);

    let x = Math.round(
      output.usable_x + (output.usable_width - window.width) / 2
    );
    let y = Math.round(
      output.usable_y + (output.usable_height - window.height) / 2
    );
    x = Math.max(
      output.usable_x,
      Math.min(x, output.usable_x + output.usable_width - window.width)
    );
    y = Math.max(
      output.usable_y,
      Math.min(y, output.usable_y + output.usable_height - window.height)
    );

    const occupied = (left, top) =>
      ura.window
        .all()
        .some(
          (item) =>
            item.id !== window.id && item.mapped && item.x === left && item.y === top
        );
    let offset = 0;
    while (offset < 240 && occupied(x + offset, y + offset)) offset += 24;
    window.setGeometry(x + offset, y + offset, window.width, window.height);
  }

  function name_arg(args) {
    if (typeof args === "string") return args;
    if (Array.isArray(args) && args.length > 0 && typeof args[0] === "string")
      return args[0];
    if (args && typeof args === "object" && typeof args.name === "string")
      return args.name;
    return undefined;
  }

  for (const event of RETILE_EVENTS) {
    handles.push(
      ura.on(event, (data) => {
        if (event === "window.map" && data && typeof data.id === "number") {
          const window = ura.window.get(data.id);
          if (window) center_floating(window);
        }
        retile_all();
      })
    );
  }

  handles.push(
    ura.registerCommand("layout.set", {
      description: "Switch the active layout",
      handler: (args) => {
        const name = name_arg(args);
        if (name) switch_layout(focused_output(), name, true);
      },
    }),
    ura.registerCommand("layout.next", {
      description: "Cycle to the next layout",
      handler: () => cycle_layout(focused_output(), 1),
    }),
    ura.registerCommand("layout.prev", {
      description: "Cycle to the previous layout",
      handler: () => cycle_layout(focused_output(), -1),
    }),
    ura.registerCommand("layout.toggle", {
      description: "Toggle a layout and restore the previous one",
      handler: (args) => {
        const name = name_arg(args);
        const output = focused_output();
        if (!name || !output) return;
        const key = scope_key(output);
        if (layout_for(output) === name) {
          switch_layout(output, previous.get(key) ?? config.default, false);
        } else {
          switch_layout(output, name, true);
        }
      },
    }),
    ura.registerCommand("layout.current", {
      description: "Report the active layout for the focused output",
      handler: () => {
        const output = focused_output();
        if (!output) return { layout: config.default, scope: "tag:0" };
        return { layout: layout_for(output), scope: scope_key(output) };
      },
    }),
    ura.registerCommand("layout.expand", {
      description: "Give the focused window more space",
      handler: (args) => resize_focused("expand", args),
    }),
    ura.registerCommand("layout.shrink", {
      description: "Give the focused window less space",
      handler: (args) => resize_focused("shrink", args),
    })
  );

  if (config.focus_commands) {
    for (const direction of DIRECTIONS) {
      handles.push(
        ura.registerCommand(`layout.focus_${direction}`, {
          description: `Focus the nearest window to the ${direction}`,
          handler: () => focusDirection(ura, direction),
        })
      );
    }
  }

  retile_all();

  return {
    dispose() {
      for (const handle of handles) handle.dispose();
      active.clear();
      previous.clear();
      fractions.clear();
      ratios.clear();
      placed.clear();
    },
  };
}
