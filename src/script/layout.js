// Built-in layout engine behind `ura.layout`.
//
// The orchestrator owns four things: strategy-factory registration with
// backwards compatibility for plain-object strategies, per-scope strategy
// instances, universal commands plus open action/keybind routing, and
// event-driven batch geometry submission. Concrete tiling algorithms live
// in strategy packs (for example the official `ura/layouts` plugin).
// With no strategy registered the engine degrades to a pure floating
// desktop: retile() is a no-op and directional focus still works
// geometrically.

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

function normalizeActions(actions, descriptions) {
  const result = {};
  if (!actions || typeof actions !== "object")
    return result;
  for (const [name, entry] of Object.entries(actions)) {
    if (typeof entry === "function") {
      result[name] = {
        description: descriptions?.[name],
        run: entry,
      };
    } else if (
      entry !== null && typeof entry === "object"
      && typeof entry.run === "function"
    ) {
      result[name] = {
        description: entry.description ?? descriptions?.[name],
        run: entry.run,
      };
    }
  }
  return result;
}

function adaptLegacyStrategy(definition) {
  const actions = normalizeActions(
    definition.actions,
    definition.action_descriptions
  );
  const onEvent = typeof definition.onEvent === "function"
    ? definition.onEvent.bind(definition)
    : definition.focus_tracks_viewport === true
      ? (eventName) => eventName === "window.focus"
      : undefined;
  return {
    name: definition.name,
    defaults: definition.defaults,
    create() {
      return {
        arrange: (ctx) => definition.arrange.call(definition, ctx),
        focus: typeof definition.focus === "function"
          ? (ctx, direction) => definition.focus.call(definition, ctx, direction)
          : undefined,
        onEvent,
        actions,
        dispose: typeof definition.dispose === "function"
          ? () => definition.dispose.call(definition)
          : undefined,
      };
    },
  };
}

function normalizeDefinition(name, definition, defaults) {
  let source = definition;
  if (typeof source === "function")
    source = { name, create: source };
  else if (source && typeof source === "object")
    source = { ...source, name: source.name ?? name };
  else
    throw new TypeError(
      `layout strategy '${name}' requires a factory or strategy object`
    );
  const mergedDefaults = {
    ...(source.defaults && typeof source.defaults === "object"
      ? source.defaults
      : {}),
    ...(defaults && typeof defaults === "object" ? defaults : {}),
  };
  if (typeof source.create === "function") {
    return {
      name,
      defaults: mergedDefaults,
      create: source.create,
      legacy: false,
    };
  }
  if (typeof source.arrange === "function") {
    const adapted = adaptLegacyStrategy({
      ...source,
      name,
      defaults: mergedDefaults,
    });
    return {
      name,
      defaults: mergedDefaults,
      create: adapted.create,
      legacy: true,
    };
  }
  throw new TypeError(
    `layout strategy '${name}' requires create(config) or arrange(ctx)`
  );
}

export function createLayoutEngine(host) {
  const ura = host.ura;
  const registry = new Map();
  const config = {
    default: "columns",
    order: [],
    scope: "tag",
    inner: 10,
    outer: 10,
    focus_commands: true,
    apply: undefined,
  };
  let userOptions = {};
  const active = new Map();
  const previous = new Map();
  // scopeKey -> Map<strategyName, { instance, config, actions, name }>
  const instances = new Map();
  let syncedCommandsKey = null;
  let strategyDisposables = [];
  let focusDisposables = [];
  let keybindDisposables = [];
  let keybindScope = null;
  let configured = false;
  let batchRegistering = false;

  function layoutBlock(name) {
    const candidate = userOptions[name] ?? userOptions.layouts?.[name];
    return candidate !== null && typeof candidate === "object"
      ? candidate
      : {};
  }

  function mergedConfig(name, entry) {
    const merged = { ...(entry.definition.defaults ?? {}) };
    if (entry.config && typeof entry.config === "object")
      Object.assign(merged, entry.config);
    for (const [key, value] of Object.entries(layoutBlock(name)))
      if (key !== "keybinds")
        merged[key] = value;
    return merged;
  }

  function disposeInstance(entry) {
    if (!entry?.instance)
      return;
    if (typeof entry.instance.dispose === "function") {
      try {
        entry.instance.dispose();
      } catch (error) {
        ura.log(
          `layout instance dispose failed: ${
            error && error.stack ? error.stack : error
          }`
        );
      }
    }
  }

  function clearStrategyInstances(name) {
    for (const [scope, map] of [...instances]) {
      const entry = map.get(name);
      if (!entry)
        continue;
      disposeInstance(entry);
      map.delete(name);
      if (map.size === 0)
        instances.delete(scope);
    }
    syncedCommandsKey = null;
  }

  function clearAllInstances() {
    for (const map of instances.values())
      for (const entry of map.values())
        disposeInstance(entry);
    instances.clear();
    syncedCommandsKey = null;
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

  function instanceEntryFor(output, name, create = true) {
    const registration = registry.get(name);
    if (!registration)
      return null;
    const key = scopeKey(output);
    let map = instances.get(key);
    if (!map) {
      if (!create)
        return null;
      map = new Map();
      instances.set(key, map);
    }
    let entry = map.get(name);
    if (entry)
      return entry;
    if (!create)
      return null;
    const instanceConfig = mergedConfig(name, registration);
    const instance = registration.definition.create(instanceConfig);
    if (!instance || typeof instance.arrange !== "function")
      throw new TypeError(
        `layout strategy '${name}' returned an invalid instance`
      );
    entry = {
      name,
      instance,
      config: instanceConfig,
      actions: normalizeActions(
        instance.actions,
        instance.action_descriptions
      ),
    };
    map.set(name, entry);
    return entry;
  }

  function cycleOrder() {
    const filtered = config.order.filter((name) => registry.has(name));
    return filtered.length > 0 ? filtered : [...registry.keys()];
  }

  function visibleWindows(output) {
    return ura.window.all().filter((window) =>
      window.mapped &&
      !window.floating &&
      !window.fullscreen &&
      window.tags.some((tag) => output.tags.includes(tag))
    );
  }

  function buildCtx(output) {
    const name = layoutFor(output);
    const entry = instanceEntryFor(output, name);
    if (!entry)
      return null;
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
      config: entry.config,
      options: config,
      swap: (idA, idB) => ura.window.swapOrder(idA, idB),
      moveBefore: (id, targetId) => ura.window.moveBefore(id, targetId),
    };
  }

  function retile(output) {
    if (!output)
      return;
    const name = layoutFor(output);
    const entry = instanceEntryFor(output, name);
    if (!entry)
      return;
    const ctx = buildCtx(output);
    if (!ctx)
      return;
    const arranged = entry.instance.arrange(ctx);
    if (!arranged)
      return;
    const placements = [];
    for (const [id, entryValue] of arranged) {
      const wrapped = entryValue !== null
        && typeof entryValue === "object" && "rect" in entryValue;
      const rect = wrapped ? entryValue.rect : entryValue;
      const animation = wrapped ? entryValue.animation : undefined;
      if (!rect)
        continue;
      const window = ctx.windows.find((item) => item.id === id);
      if (!window)
        continue;
      const current = window.rect;
      if (
        current.x === rect.x && current.y === rect.y
        && current.width === rect.width && current.height === rect.height
      )
        continue;
      if (config.apply) {
        config.apply(window, rect, ctx, animation);
      } else {
        placements.push({ window, rect, animation });
      }
    }
    if (placements.length === 0)
      return;
    if (typeof host.applyLayoutBatch === "function") {
      host.applyLayoutBatch(placements);
      return;
    }
    for (const { window, rect, animation } of placements) {
      if (animation)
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

  function activeInstance(output) {
    if (!output)
      return null;
    return instanceEntryFor(output, layoutFor(output));
  }

  function syncStrategyCommands(output) {
    const target = output ?? focusedOutput();
    const key = target ? `${scopeKey(target)}|${layoutFor(target)}` : null;
    if (key === syncedCommandsKey)
      return;
    for (const disposable of strategyDisposables)
      disposable.dispose();
    strategyDisposables = [];
    syncedCommandsKey = key;
    if (!target)
      return;
    const entry = instanceEntryFor(target, layoutFor(target));
    if (!entry)
      return;
    for (const [action, meta] of Object.entries(entry.actions)) {
      strategyDisposables.push(
        host.registerCommand(`layout.${action}`, {
          description: meta.description
            ?? `Invoke ${entry.name} action '${action}'`,
          handler: (args) => api.dispatch(action, args),
        })
      );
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
      focusDisposables.push(
        host.registerCommand(`layout.focus_${direction}`, {
          description: `Focus the nearest window to the ${direction}`,
          handler: () => api.focus(direction),
        })
      );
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
      host.emit("layout.change", {
        layout: name,
        previous: current,
        scope: key,
      });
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
    const nextIndex =
      ((index < 0 ? 0 : index) + step + order.length) % order.length;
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

  function focusTargetId(target) {
    if (target === null || target === undefined)
      return null;
    if (typeof target === "number")
      return Number.isFinite(target) ? target : null;
    if (typeof target === "object" && typeof target.id === "number")
      return target.id;
    return null;
  }

  function focusInDirection(direction) {
    const output = focusedOutput();
    if (!output)
      return;
    const entry = activeInstance(output);
    if (entry?.instance.focus) {
      const ctx = buildCtx(output);
      if (ctx) {
        const id = focusTargetId(entry.instance.focus(ctx, direction));
        if (id !== null) {
          const target =
            ctx.windows.find((window) => window.id === id)
            ?? ura.window.get(id);
          if (target) {
            target.focus();
            return;
          }
        }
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
    if (!ctx || ctx.windows.length < 2 || !ctx.focused)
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
      const entry = activeInstance(output);
      let targetId = null;
      if (entry?.instance.focus)
        targetId = focusTargetId(entry.instance.focus(ctx, target));
      if (targetId === null) {
        const neighbor = findNeighbor(ctx.windows, ctx.focused, target);
        targetId = neighbor ? neighbor.id : null;
      }
      if (targetId === null)
        return;
      other = ids.indexOf(targetId);
      if (other < 0)
        return;
    }
    if (other === index)
      return;
    ura.window.swapOrder(ids[index], ids[other]);
    retile(output);
  }

  function dispatchAction(action, args) {
    const output = focusedOutput();
    if (!output)
      return false;
    const entry = activeInstance(output);
    if (!entry)
      return false;
    const meta = entry.actions[action];
    if (!meta)
      return false;
    const ctx = buildCtx(output);
    if (!ctx)
      return false;
    if (meta.run(ctx, args) === true)
      retile(output);
    return true;
  }

  const UNIVERSAL_KEYBIND_ACTIONS = {
    next: {
      description: "Cycle to the next layout",
      run: () => api.next(),
    },
    prev: {
      description: "Cycle to the previous layout",
      run: () => api.prev(),
    },
    focus_left: {
      description: "Focus the nearest window to the left",
      run: () => api.focus("left"),
    },
    focus_right: {
      description: "Focus the nearest window to the right",
      run: () => api.focus("right"),
    },
    focus_up: {
      description: "Focus the nearest window above",
      run: () => api.focus("up"),
    },
    focus_down: {
      description: "Focus the nearest window below",
      run: () => api.focus("down"),
    },
    swap_left: {
      description: "Swap the focused window with the window to its left",
      run: () => api.swap("left"),
    },
    swap_right: {
      description: "Swap the focused window with the window to its right",
      run: () => api.swap("right"),
    },
    swap_up: {
      description: "Swap the focused window with the window above it",
      run: () => api.swap("up"),
    },
    swap_down: {
      description: "Swap the focused window with the window below it",
      run: () => api.swap("down"),
    },
    swap_next: {
      description: "Swap the focused window with the next window in order",
      run: () => api.swap("next"),
    },
    swap_prev: {
      description: "Swap the focused window with the previous window in order",
      run: () => api.swap("prev"),
    },
  };

  function dispatchKeybindAction(action) {
    if (dispatchAction(action))
      return true;
    const universal = UNIVERSAL_KEYBIND_ACTIONS[action];
    if (!universal)
      return false;
    universal.run();
    return true;
  }

  function keybindDescription(action) {
    const output = focusedOutput();
    if (output) {
      const entry = activeInstance(output);
      const description = entry?.actions?.[action]?.description;
      if (description)
        return description;
    }
    if (UNIVERSAL_KEYBIND_ACTIONS[action])
      return UNIVERSAL_KEYBIND_ACTIONS[action].description;
    return `Invoke layout action '${action}'`;
  }

  function disposeKeybinds() {
    for (const disposable of keybindDisposables)
      disposable.dispose();
    keybindDisposables = [];
  }

  function wireKeybinds(options, scope) {
    disposeKeybinds();
    keybindScope = scope ?? "global";
    if (options?.keybinds && typeof options.keybinds === "object") {
      for (const [action, combos] of Object.entries(options.keybinds)) {
        if (!combos)
          continue;
        const description = keybindDescription(action);
        for (const combo of Array.isArray(combos) ? combos : [combos]) {
          keybindDisposables.push(
            host.registerKeybind(
              combo,
              () => dispatchKeybindAction(action),
              { description },
              scope
            )
          );
        }
      }
    }
    const byChord = new Map();
    for (const name of registry.keys()) {
      const kb = layoutBlock(name).keybinds;
      if (kb === null || typeof kb !== "object")
        continue;
      for (const [action, combos] of Object.entries(kb)) {
        for (const combo of Array.isArray(combos) ? combos : [combos]) {
          let perLayout = byChord.get(combo);
          if (!perLayout) {
            perLayout = new Map();
            byChord.set(combo, perLayout);
          }
          perLayout.set(name, action);
        }
      }
    }
    for (const [combo, perLayout] of byChord) {
      const description = [...perLayout.entries()]
        .map(([layout, action]) => `${layout}:${action}`)
        .join(", ");
      keybindDisposables.push(
        host.registerKeybind(
          combo,
          () => {
            const output = focusedOutput();
            if (!output)
              return;
            const action = perLayout.get(layoutFor(output));
            if (!action)
              return;
            dispatchKeybindAction(action);
          },
          { description },
          scope
        )
      );
    }
  }

  function addStrategy(first, second, third, scope) {
    let name;
    let normalized;
    let registrationConfig = {};
    if (typeof first === "string") {
      name = first;
      normalized = normalizeDefinition(name, second, third);
    } else {
      if (
        !first || typeof first !== "object"
        || typeof first.name !== "string"
      )
        throw new TypeError("layout strategy requires a name");
      name = first.name;
      normalized = normalizeDefinition(name, first, undefined);
      if (second && typeof second === "object" && !Array.isArray(second))
        registrationConfig = second;
    }
    const entry = {
      name,
      definition: normalized,
      config: registrationConfig,
      owner: scope ?? "global",
    };
    if (registry.has(name))
      clearStrategyInstances(name);
    registry.set(name, entry);
    if (!configured || batchRegistering) {
      return {
        dispose() {
          if (registry.get(name) === entry)
            unregisterStrategy(name, undefined);
        },
      };
    }
    syncedCommandsKey = null;
    syncStrategyCommands(focusedOutput());
    retileAll();
    return {
      dispose() {
        if (registry.get(name) === entry)
          unregisterStrategy(name, undefined);
      },
    };
  }

  function unregisterStrategy(name, scope, shouldRetile = true) {
    const entry = registry.get(name);
    if (!entry)
      return false;
    if (scope !== undefined && entry.owner !== scope)
      return false;
    registry.delete(name);
    clearStrategyInstances(name);
    syncedCommandsKey = null;
    syncStrategyCommands(focusedOutput());
    if (shouldRetile)
      retileAll();
    return true;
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
    if (typeof options.focus_commands === "boolean")
      config.focus_commands = options.focus_commands;
    if (options.apply !== undefined)
      config.apply = options.apply;
    userOptions = { ...userOptions, ...options };
    clearAllInstances();
    syncFocusCommands();
    if (options.custom && typeof options.custom === "object") {
      batchRegistering = true;
      for (const [customName, strategy] of Object.entries(options.custom)) {
        if (
          typeof strategy === "function"
          || (strategy && typeof strategy === "object" && !strategy.name)
        )
          addStrategy(customName, strategy, undefined, scope);
        else
          addStrategy(strategy, undefined, undefined, scope);
      }
      batchRegistering = false;
    }
    wireKeybinds(options, scope);
    syncStrategyCommands(focusedOutput());
    retileAll();
  }

  const api = {
    register: (...args) => addStrategy(args[0], args[1], args[2], undefined),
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
    if (
      args !== null && typeof args === "object" && !Array.isArray(args)
      && typeof args.name === "string"
    )
      return args.name;
    if (Array.isArray(args) && typeof args[0] === "string")
      return args[0];
    return undefined;
  }

  function dispatchArg(args) {
    if (Array.isArray(args) && typeof args[0] === "string")
      return { action: args[0], args: args[1] };
    if (
      args !== null && typeof args === "object"
      && "action" in args && typeof args.action === "string"
    ) {
      return {
        action: args.action,
        args: args.args,
      };
    }
    return undefined;
  }

  const universalCommands = [
    [
      "layout.set",
      "Switch the active layout",
      (args) => {
        const name = nameArg(args);
        if (name)
          api.set(name);
      },
    ],
    ["layout.list", "List available layouts", () => api.list()],
    ["layout.next", "Cycle to the next layout", () => api.next()],
    ["layout.prev", "Cycle to the previous layout", () => api.prev()],
    [
      "layout.toggle",
      "Toggle a layout and restore the previous one",
      (args) => {
        const name = nameArg(args);
        if (name)
          api.toggle(name);
      },
    ],
    [
      "layout.current",
      "Report the active layout for the focused output",
      () => api.current(),
    ],
    [
      "layout.swap_left",
      "Swap the focused window with the window to its left",
      () => api.swap("left"),
    ],
    [
      "layout.swap_right",
      "Swap the focused window with the window to its right",
      () => api.swap("right"),
    ],
    [
      "layout.swap_up",
      "Swap the focused window with the window above it",
      () => api.swap("up"),
    ],
    [
      "layout.swap_down",
      "Swap the focused window with the window below it",
      () => api.swap("down"),
    ],
    [
      "layout.swap_next",
      "Swap the focused window with the next window in order",
      () => api.swap("next"),
    ],
    [
      "layout.swap_prev",
      "Swap the focused window with the previous window in order",
      () => api.swap("prev"),
    ],
    [
      "layout.dispatch",
      "Invoke a named action on the active layout strategy",
      (args) => {
        const parsed = dispatchArg(args);
        return parsed ? api.dispatch(parsed.action, parsed.args) : false;
      },
    ],
  ];
  for (const [command, description, handler] of universalCommands)
    host.registerCommand(command, { description, handler });

  syncFocusCommands();

  host.on([...RETILE_EVENTS], (data, eventName) => {
    if (
      eventName === "window.focus" || eventName === "output.tags"
      || eventName === "output.add" || eventName === "output.resume"
    )
      syncStrategyCommands(focusedOutput());
    const id = data?.id;
    if (eventName === "window.focus") {
      if (typeof id !== "number")
        return;
      const window = ura.window.get(id);
      const output = window ? outputForWindow(window) : null;
      if (!output)
        return;
      const entry = activeInstance(output);
      const ctx = entry?.instance.onEvent ? buildCtx(output) : null;
      if (
        entry?.instance.onEvent
        && entry.instance.onEvent(eventName, data, ctx) === true
      )
        retile(output);
      return;
    }
    let output = null;
    if (typeof id === "number") {
      if (eventName.startsWith("output.")) {
        output = ura.output.get(id);
      } else {
        const window = ura.window.get(id);
        output = window ? outputForWindow(window) : null;
        if (!output)
          output = focusedOutput();
      }
    } else {
      output = focusedOutput();
    }
    if (output) {
      const entry = activeInstance(output);
      if (entry?.instance.onEvent) {
        const ctx = buildCtx(output);
        if (ctx)
          entry.instance.onEvent(eventName, data, ctx);
      }
    }
    if (typeof id === "number") {
      if (eventName.startsWith("output.")) {
        if (output) {
          retile(output);
          return;
        }
      } else {
        const window = ura.window.get(id);
        const eventOutput = window ? outputForWindow(window) : null;
        if (eventOutput) {
          retile(eventOutput);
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
      register: (...args) => addStrategy(args[0], args[1], args[2], scope),
      configure: (options) => configure(options, scope),
    };
  }

  function disposeScope(scope) {
    for (const [name, entry] of [...registry.entries()])
      if (entry.owner === scope)
        unregisterStrategy(name, scope, false);
    clearAllInstances();
    if (keybindScope === scope) {
      disposeKeybinds();
      keybindScope = null;
    }
    syncStrategyCommands(focusedOutput());
    retileAll();
  }

  return { api, facade, disposeScope };
}
