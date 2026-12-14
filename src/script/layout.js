// Built-in layout engine behind `ura.layout`.
//
// The engine owns orchestration only: strategy registry, per-scope
// active-layout tracking, the dwm-style global window order, focus /
// swap geometry, dynamic strategy-command sync, and keybind routing.
// Concrete tiling algorithms live in strategy packs (for example the
// official ura-layouts plugin), registered through
// `ura.layout.register()`. With no strategy registered the engine
// degrades to a pure floating desktop: retile() is a no-op and
// directional focus still works geometrically.

const DIRECTIONS = ["left", "right", "up", "down"];

const RETILE_EVENTS = [
  "window.map",
  "window.unmap",
  "window.close",
  "window.tags",
  "window.floating",
  "window.fullscreen",
  "output.tags",
  "output.usable_geometry",
  "output.add",
  "output.resume",
  "window.focus",
];

function outerEdges(outer) {
  if (typeof outer === "number")
    return { top: outer, right: outer, bottom: outer, left: outer };
  return {
    top: outer?.top ?? 0,
    right: outer?.right ?? 0,
    bottom: outer?.bottom ?? 0,
    left: outer?.left ?? 0,
  };
}

function areaFor(usable, outer) {
  const edges = outerEdges(outer);
  return {
    x: usable.x + edges.left,
    y: usable.y + edges.top,
    width: Math.max(0, usable.width - edges.left - edges.right),
    height: Math.max(0, usable.height - edges.top - edges.bottom),
  };
}

/**
 * Find the nearest mapped window in `direction` from `current`.
 * Primary pass: windows edge-separated in that direction (2px
 * tolerance), ranked by cross-axis overlap, then center distance,
 * then focus recency. Cone fallback: any window whose center lies in
 * that direction, ranked the same way. Null when nothing qualifies.
 */
export function findNeighbor(windows, current, direction) {
  if (!current)
    return null;
  const crect = current.rect;
  const horizontal = direction === "left" || direction === "right";
  const sign = direction === "right" || direction === "down" ? 1 : -1;
  const tolerance = 2;
  const primary = [];
  const cone = [];
  for (const window of windows) {
    if (window.id === current.id || !window.mapped)
      continue;
    const rect = window.rect;
    const dx = rect.x + rect.width / 2 - (crect.x + crect.width / 2);
    const dy = rect.y + rect.height / 2 - (crect.y + crect.height / 2);
    const inDirection = horizontal ? dx * sign > 0 : dy * sign > 0;
    if (!inDirection)
      continue;
    const gap = horizontal
      ? sign > 0
        ? rect.x - (crect.x + crect.width)
        : crect.x - (rect.x + rect.width)
      : sign > 0
        ? rect.y - (crect.y + crect.height)
        : crect.y - (rect.y + rect.height);
    const overlap = horizontal
      ? Math.max(
          0,
          Math.min(rect.y + rect.height, crect.y + crect.height)
            - Math.max(rect.y, crect.y)
        )
      : Math.max(
          0,
          Math.min(rect.x + rect.width, crect.x + crect.width)
            - Math.max(rect.x, crect.x)
        );
    const entry = {
      window,
      gap,
      overlap,
      distance: dx * dx + dy * dy,
      lru: window.lru ?? 0,
    };
    if (gap >= -tolerance)
      primary.push(entry);
    else
      cone.push(entry);
  }
  const pool = primary.length > 0 ? primary : cone;
  if (pool.length === 0)
    return null;
  pool.sort(
    (a, b) =>
      b.overlap - a.overlap || a.distance - b.distance || b.lru - a.lru
  );
  return pool[0].window;
}

export function createLayoutEngine(host) {
  const ura = host.ura;
  const registry = new Map();
  const owners = new Map();
  const config = {
    default: "columns",
    order: [],
    scope: "tag",
    inner: 10,
    outer: 10,
    resize_step: 0.05,
    min_fraction: 0.1,
    focus_commands: true,
    apply: undefined,
  };
  let userOptions = {};
  const active = new Map();
  const previous = new Map();
  const windowOrder = [];
  const strategyStateBag = new Map();
  const layoutConfigs = new Map();
  let syncedStrategy = null;
  let strategyDisposables = [];
  let focusDisposables = [];
  let keybindsWired = false;
  let configured = false;
  let batchRegistering = false;

  function layoutBlock(name) {
    const candidate = userOptions[name] ?? userOptions.layouts?.[name];
    return candidate !== null && typeof candidate === "object"
      ? candidate
      : {};
  }

  function layoutConfigFor(name, strategy) {
    const cached = layoutConfigs.get(name);
    if (cached)
      return cached;
    const merged = { ...(strategy?.defaults ?? {}) };
    for (const [key, value] of Object.entries(layoutBlock(name)))
      if (key !== "keybinds")
        merged[key] = value;
    layoutConfigs.set(name, merged);
    return merged;
  }

  function scopeKey(output) {
    if (!output)
      return config.scope === "output" ? "output:0" : "tag:0";
    if (config.scope === "output")
      return `output:${output.id}`;
    return `tag:${output.id}:${output.tags[0] ?? ":1"}`;
  }

  function layoutFor(output) {
    return active.get(scopeKey(output)) ?? config.default;
  }

  function resolveStrategy(name) {
    return registry.get(name) ?? null;
  }

  function cycleOrder() {
    const filtered = config.order.filter((name) => registry.has(name));
    return filtered.length > 0 ? filtered : [...registry.keys()];
  }

  function visibleWindows(output) {
    const all = ura.window.all();
    // Reconcile the global order against every alive window, not the
    // visible set: ids are pruned only when a window is actually
    // destroyed, so temporarily floating/fullscreen or other-tag
    // windows keep their slot when they return. Every tag view then
    // projects from this one partial order.
    const aliveIds = new Set(all.map((window) => window.id));
    for (let i = windowOrder.length - 1; i >= 0; i--)
      if (!aliveIds.has(windowOrder[i]))
        windowOrder.splice(i, 1);
    for (const window of all)
      if (!windowOrder.includes(window.id))
        windowOrder.push(window.id);
    const visible = all.filter((window) => window.mapped &&
      !window.floating &&
      !window.fullscreen &&
      window.tags.some((tag) => output.tags.includes(tag)));
    const byId = new Map(visible.map((window) => [window.id, window]));
    return windowOrder
      .map((id) => byId.get(id))
      .filter((window) => window !== undefined);
  }

  function swapWindowIds(idA, idB) {
    const posA = windowOrder.indexOf(idA);
    const posB = windowOrder.indexOf(idB);
    if (posA < 0 || posB < 0 || posA === posB)
      return;
    windowOrder[posA] = idB;
    windowOrder[posB] = idA;
  }

  function moveWindowBefore(id, targetId) {
    const at = windowOrder.indexOf(id);
    if (at < 0)
      return;
    windowOrder.splice(at, 1);
    const targetAt = windowOrder.indexOf(targetId);
    windowOrder.splice(
      targetAt < 0 ? windowOrder.length : targetAt,
      0,
      id
    );
  }

  function buildCtx(output) {
    const name = layoutFor(output);
    const strategy = resolveStrategy(name);
    return {
      ura,
      output,
      area: areaFor(output.usable, config.outer),
      usable: output.usable,
      inner: config.inner,
      windows: visibleWindows(output),
      focused: ura.window.focused(),
      key: scopeKey(output),
      layout: name,
      config: layoutConfigFor(name, strategy),
      state: strategyStateBag,
      options: config,
      swap: (idA, idB) => swapWindowIds(idA, idB),
      moveBefore: (id, targetId) => moveWindowBefore(id, targetId),
    };
  }

  function retile(output) {
    if (!output)
      return;
    const strategy = resolveStrategy(layoutFor(output));
    if (!strategy)
      return;
    const ctx = buildCtx(output);
    for (const [id, entry] of strategy.arrange(ctx)) {
      // Entries are either a plain Rect or { rect, animation } for
      // per-window animation control.
      const wrapped =
        entry !== null && typeof entry === "object" && "rect" in entry;
      const rect = wrapped ? entry.rect : entry;
      const animation = wrapped ? entry.animation : undefined;
      const window = ctx.windows.find((item) => item.id === id);
      if (!window)
        continue;
      const current = window.rect;
      if (current.x === rect.x &&
        current.y === rect.y &&
        current.width === rect.width &&
        current.height === rect.height)
        continue;
      if (config.apply)
        config.apply(window, rect, ctx, animation);
      else if (animation)
        window.setGeometry(rect, animation);
      else
        window.setGeometry(rect);
    }
  }

  function retileAll() {
    for (const output of ura.output.all())
      retile(output);
  }

  function outputForWindow(window) {
    return ura.output.get(window.output) ?? ura.output.focused();
  }

  function focusedOutput() {
    const window = ura.window.focused();
    if (window) {
      const output = outputForWindow(window);
      if (output)
        return output;
    }
    return ura.output.focused();
  }

  function resolveActive(output) {
    const name = output ? layoutFor(output) : config.default;
    return resolveStrategy(name);
  }

  function syncStrategyCommands(output) {
    const strategy = resolveActive(output);
    if (strategy === syncedStrategy)
      return;
    for (const disposable of strategyDisposables)
      disposable.dispose();
    strategyDisposables = [];
    syncedStrategy = strategy;
    if (!strategy)
      return;
    for (const action of Object.keys(strategy.actions ?? {})) {
      strategyDisposables.push(host.registerCommand(`layout.${action}`, {
        description:
          strategy.action_descriptions?.[action] ??
          `Invoke ${strategy.name} action '${action}'`,
        handler: (args) => api.dispatch(action, args),
      }));
    }
  }

  function syncFocusCommands() {
    if (config.focus_commands === false) {
      for (const disposable of focusDisposables)
        disposable.dispose();
      focusDisposables = [];
      return;
    }
    if (focusDisposables.length > 0)
      return;
    for (const direction of DIRECTIONS) {
      focusDisposables.push(host.registerCommand(
        `layout.focus_${direction}`,
        {
          description: `Focus the nearest window to the ${direction}`,
          handler: () => api.focus(direction),
        }
      ));
    }
  }

  function switchLayout(output, name, remember) {
    if (!output || !registry.has(name))
      return;
    const key = scopeKey(output);
    const current = layoutFor(output);
    if (remember && current !== name)
      previous.set(key, current);
    active.set(key, name);
    syncStrategyCommands(output);
    if (current !== name)
      host.emit("layout.change", { layout: name, previous: current, scope: key });
    retile(output);
  }

  function cycleLayout(output, step) {
    if (!output)
      return;
    const order = cycleOrder();
    if (order.length === 0)
      return;
    const current = layoutFor(output);
    const index = order.indexOf(current);
    const nextIndex = ((index < 0 ? 0 : index) + step + order.length) %
      order.length;
    switchLayout(output, order[nextIndex], true);
  }

  function currentFor(output) {
    if (!output)
      return { layout: config.default, scope: "tag:0" };
    return { layout: layoutFor(output), scope: scopeKey(output) };
  }

  function toggleLayout(name) {
    const output = focusedOutput();
    if (!output)
      return;
    const key = scopeKey(output);
    if (layoutFor(output) === name)
      switchLayout(output, previous.get(key) ?? config.default, false);
    else
      switchLayout(output, name, true);
  }

  function focusInDirection(direction) {
    const output = focusedOutput();
    if (!output)
      return;
    const strategy = resolveActive(output);
    if (strategy?.focus) {
      const target = strategy.focus(buildCtx(output), direction);
      if (target) {
        target.focus();
        return;
      }
    }
    const current = ura.window.focused();
    if (!current)
      return;
    findNeighbor(ura.window.all(), current, direction)?.focus();
  }

  function swapWindow(target) {
    const output = focusedOutput();
    if (!output)
      return;
    const ctx = buildCtx(output);
    if (ctx.windows.length < 2 || !ctx.focused)
      return;
    const ids = ctx.windows.map((window) => window.id);
    const index = ids.indexOf(ctx.focused.id);
    if (index < 0)
      return;
    let other = -1;
    if (target === "next") {
      other = (index + 1) % ids.length;
    } else if (target === "prev") {
      other = (index - 1 + ids.length) % ids.length;
    } else {
      const strategy = resolveActive(output);
      const neighbor = strategy?.focus
        ? strategy.focus(ctx, target)
        : findNeighbor(ctx.windows, ctx.focused, target);
      if (!neighbor)
        return;
      other = ids.indexOf(neighbor.id);
      if (other < 0)
        return;
    }
    if (other === index)
      return;
    swapWindowIds(ids[index], ids[other]);
    retile(output);
  }

  function dispatchAction(action, args) {
    const output = focusedOutput();
    if (!output)
      return false;
    const strategy = resolveActive(output);
    const handler = strategy?.actions?.[action];
    if (!handler)
      return false;
    if (handler(buildCtx(output), args) === true)
      retile(output);
    return true;
  }

  function unregisterStrategy(name, scope) {
    if (scope !== undefined && owners.get(name) !== scope)
      return false;
    if (!registry.has(name))
      return false;
    registry.delete(name);
    owners.delete(name);
    layoutConfigs.delete(name);
    for (const slot of [...strategyStateBag.keys()])
      if (slot === name || slot.startsWith(name + "-"))
        strategyStateBag.delete(slot);
    syncStrategyCommands(focusedOutput());
    retileAll();
    return true;
  }

  function registerStrategy(strategy, cfg, scope) {
    if (
      !strategy ||
      typeof strategy.name !== "string" ||
      typeof strategy.arrange !== "function"
    )
      throw new TypeError("layout strategy requires name and arrange(ctx)");
    const name = strategy.name;
    const owner = scope ?? "global";
    registry.set(name, strategy);
    owners.set(name, owner);
    layoutConfigs.delete(name);
    if (cfg)
      layoutConfigs.set(name, { ...(strategy.defaults ?? {}), ...cfg });
    // Before the first configure(), registration is inert bulk
    // loading (strategy packs register many strategies at once);
    // retile/command sync start once the engine is configured.
    // The same applies while a configure() call registers its
    // custom strategies in a batch (one retile at the end).
    if (!configured || batchRegistering)
      return {
        dispose() {
          if (registry.get(name) === strategy)
            unregisterStrategy(name, undefined);
        },
      };
    syncedStrategy = null;
    syncStrategyCommands(focusedOutput());
    retileAll();
    return {
      dispose() {
        if (registry.get(name) === strategy)
          unregisterStrategy(name, undefined);
      },
    };
  }

  const KEYBIND_ACTIONS = [
    { action: "next", description: "Cycle to the next layout", run: () => api.next() },
    { action: "prev", description: "Cycle to the previous layout", run: () => api.prev() },
    { action: "expand", description: "Give the focused window more space", run: () => api.dispatch("expand") },
    { action: "shrink", description: "Give the focused window less space", run: () => api.dispatch("shrink") },
    { action: "promote", description: "Move the focused window to the master slot", run: () => api.dispatch("promote") },
    { action: "focus_left", description: "Focus the nearest window to the left", run: () => api.focus("left") },
    { action: "focus_right", description: "Focus the nearest window to the right", run: () => api.focus("right") },
    { action: "focus_up", description: "Focus the nearest window above", run: () => api.focus("up") },
    { action: "focus_down", description: "Focus the nearest window below", run: () => api.focus("down") },
    { action: "swap_left", description: "Swap the focused window with the window to its left", run: () => api.swap("left") },
    { action: "swap_right", description: "Swap the focused window with the window to its right", run: () => api.swap("right") },
    { action: "swap_up", description: "Swap the focused window with the window above it", run: () => api.swap("up") },
    { action: "swap_down", description: "Swap the focused window with the window below it", run: () => api.swap("down") },
    { action: "swap_next", description: "Swap the focused window with the next window in order", run: () => api.swap("next") },
    { action: "swap_prev", description: "Swap the focused window with the previous window in order", run: () => api.swap("prev") },
    { action: "cycle_column_width", description: "Cycle the focused column width through the presets", run: () => api.dispatch("cycle_column_width") },
    { action: "center_column", description: "Center the focused column in the viewport", run: () => api.dispatch("center_column") },
  ];

  function wireKeybinds(options, scope) {
    if (keybindsWired)
      return;
    keybindsWired = true;
    if (options.keybinds) {
      for (const { action, run, description } of KEYBIND_ACTIONS) {
        const combos = options.keybinds[action];
        if (!combos)
          continue;
        for (const combo of Array.isArray(combos) ? combos : [combos])
          host.registerKeybind(combo, run, { description }, scope);
      }
    }
    // Per-layout keybinds: one underlying registration per unique
    // chord, dispatched at trigger time by the focused output's
    // active layout. An action name resolves to the active
    // strategy's actions first, then to a built-in global action;
    // chords the active layout did not bind do nothing.
    const byChord = new Map();
    for (const name of registry.keys()) {
      const kb = layoutBlock(name).keybinds;
      if (kb === null || typeof kb !== "object")
        continue;
      for (const [action, combos] of Object.entries(kb))
        for (const combo of Array.isArray(combos) ? combos : [combos]) {
          let perLayout = byChord.get(combo);
          if (!perLayout) {
            perLayout = new Map();
            byChord.set(combo, perLayout);
          }
          perLayout.set(name, action);
        }
    }
    for (const [combo, perLayout] of byChord) {
      const description = [...perLayout.entries()]
        .map(([layout, action]) => `${layout}:${action}`)
        .join(", ");
      host.registerKeybind(combo, () => {
        const output = focusedOutput();
        if (!output)
          return;
        const action = perLayout.get(layoutFor(output));
        if (!action)
          return;
        if (dispatchAction(action))
          return;
        KEYBIND_ACTIONS.find((binding) => binding.action === action)?.run();
      }, { description }, scope);
    }
  }

  function configure(options = {}, scope) {
    configured = true;
    if (typeof options.default === "string")
      config.default = options.default;
    if (Array.isArray(options.order))
      config.order = [...options.order];
    if (options.scope === "output" || options.scope === "tag")
      config.scope = options.scope;
    if (typeof options.inner === "number")
      config.inner = Math.max(0, options.inner);
    if (options.outer !== undefined)
      config.outer = options.outer;
    if (typeof options.resize_step === "number")
      config.resize_step = options.resize_step;
    if (typeof options.min_fraction === "number")
      config.min_fraction = options.min_fraction;
    if (typeof options.focus_commands === "boolean")
      config.focus_commands = options.focus_commands;
    if (options.apply !== undefined)
      config.apply = options.apply;
    userOptions = { ...userOptions, ...options };
    layoutConfigs.clear();
    syncFocusCommands();
    if (options.custom && typeof options.custom === "object") {
      batchRegistering = true;
      for (const strategy of Object.values(options.custom))
        registerStrategy(strategy, undefined, scope);
      batchRegistering = false;
    }
    wireKeybinds(options, scope);
    syncStrategyCommands(focusedOutput());
    retileAll();
  }

  const api = {
    register: (strategy, cfg) => registerStrategy(strategy, cfg),
    configure: (options) => configure(options),
    list: () => [...registry.keys()],
    set: (name) => switchLayout(focusedOutput(), name, true),
    next: () => cycleLayout(focusedOutput(), 1),
    prev: () => cycleLayout(focusedOutput(), -1),
    shift: (delta) => cycleLayout(focusedOutput(), delta),
    toggle: (name) => toggleLayout(name),
    current: () => currentFor(focusedOutput()),
    retile: (output) => {
      if (output)
        retile(output);
      else
        retileAll();
    },
    focus: (direction) => focusInDirection(direction),
    swap: (target) => swapWindow(target),
    dispatch: (action, args) => dispatchAction(action, args),
    define: (strategy) => strategy,
  };

  function nameArg(args) {
    if (typeof args === "string")
      return args;
    if (args !== null && typeof args === "object" && !Array.isArray(args) &&
      typeof args.name === "string")
      return args.name;
    if (Array.isArray(args) && typeof args[0] === "string")
      return args[0];
    return undefined;
  }

  function dispatchArg(args) {
    if (Array.isArray(args) && typeof args[0] === "string")
      return { action: args[0], args: args[1] };
    if (args !== null &&
      typeof args === "object" &&
      "action" in args &&
      typeof args.action === "string")
      return {
        action: args.action,
        args: args.args,
      };
    return undefined;
  }

  // Universal commands, registered once at engine creation.
  const universalCommands = [
    ["layout.set", "Switch the active layout",
      (args) => { const name = nameArg(args); if (name) api.set(name); }],
    ["layout.list", "List available layouts", () => api.list()],
    ["layout.next", "Cycle to the next layout", () => api.next()],
    ["layout.prev", "Cycle to the previous layout", () => api.prev()],
    ["layout.toggle", "Toggle a layout and restore the previous one",
      (args) => { const name = nameArg(args); if (name) api.toggle(name); }],
    ["layout.current", "Report the active layout for the focused output",
      () => api.current()],
    ...DIRECTIONS.map((direction) => [
      `layout.focus_${direction}`,
      `Focus the nearest window to the ${direction}`,
      () => api.focus(direction),
    ]),
    ["layout.swap_left", "Swap the focused window with the window to its left", () => api.swap("left")],
    ["layout.swap_right", "Swap the focused window with the window to its right", () => api.swap("right")],
    ["layout.swap_up", "Swap the focused window with the window above it", () => api.swap("up")],
    ["layout.swap_down", "Swap the focused window with the window below it", () => api.swap("down")],
    ["layout.swap_next", "Swap the focused window with the next window in order", () => api.swap("next")],
    ["layout.swap_prev", "Swap the focused window with the previous window in order", () => api.swap("prev")],
    ["layout.dispatch", "Invoke a named action on the active layout strategy",
      (args) => {
        const parsed = dispatchArg(args);
        return parsed ? api.dispatch(parsed.action, parsed.args) : false;
      }],
  ];
  for (const [command, description, handler] of universalCommands)
    host.registerCommand(command, { description, handler });

  syncFocusCommands();

  host.on([...RETILE_EVENTS], (data, eventName) => {
    if (
      eventName === "window.focus" ||
      eventName === "output.tags" ||
      eventName === "output.add" ||
      eventName === "output.resume"
    )
      syncStrategyCommands(focusedOutput());
    const id = data?.id;
    if (eventName === "window.focus") {
      if (typeof id !== "number")
        return;
      const window = ura.window.get(id);
      const output = window ? outputForWindow(window) : null;
      if (output &&
        resolveActive(output)?.focus_tracks_viewport)
        retile(output);
      return;
    }
    if (typeof id === "number") {
      if (eventName.startsWith("output.")) {
        const output = ura.output.get(id);
        if (output) {
          retile(output);
          return;
        }
      } else {
        const window = ura.window.get(id);
        const output = window ? outputForWindow(window) : null;
        if (output) {
          retile(output);
          return;
        }
      }
    }
    retileAll();
  });

  syncStrategyCommands(focusedOutput());

  function facade(scope) {
    return {
      ...api,
      register: (strategy, cfg) => registerStrategy(strategy, cfg, scope),
      configure: (options) => configure(options, scope),
    };
  }

  function disposeScope(scope) {
    for (const [name, owner] of [...owners.entries()])
      if (owner === scope)
        unregisterStrategy(name, scope);
    syncStrategyCommands(focusedOutput());
  }

  return { api, facade, disposeScope };
}
