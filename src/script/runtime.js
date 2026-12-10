const raw = globalThis.__ura_raw;

const listeners = new Map();
const commands = new Map();
const keybinds = new Map();
const rules = new Map();
const timers = new Map();
const childScopes = new Map();
const scopedDisposables = new Map();
let nextListener = 1;
let nextRule = 1;
let nextKeybind = 1;
let nextTimer = 1;
let nextScope = 1;

function snapshot() {
  return JSON.parse(raw.snapshot());
}

function windowFrom(data) {
  return new WindowHandle(data);
}

function outputFrom(data) {
  return new OutputHandle(data);
}

function easingPayload(easing) {
  if (easing == null || easing === "linear") return null;
  if (typeof easing === "function") {
    const samples = Array.from({ length: 65 }, (_, i) =>
      Number(easing(i / 64))
    );
    // JSON.stringify turns NaN/Infinity into null, which the native easing
    // parser rejects. Fall back to a linear animation instead.
    return samples.every(Number.isFinite) ? samples : null;
  }
  if (Array.isArray(easing)) {
    const values = easing.map(Number);
    return values.every(Number.isFinite) ? values : null;
  }
  throw new TypeError(`unsupported easing: ${easing}`);
}

function easingJson(easing) {
  return JSON.stringify(easingPayload(easing));
}

class WindowHandle {
  constructor(data) {
    this._data = data;
    this.id = data.id;
  }

  get app_id() {
    return this._data.app_id;
  }
  get title() {
    return this._data.title;
  }
  get output() {
    return this._data.output;
  }
  get x() {
    return this._data.x;
  }
  get y() {
    return this._data.y;
  }
  get width() {
    return this._data.width;
  }
  get height() {
    return this._data.height;
  }
  get focused() {
    return this._data.focused;
  }
  get fullscreen() {
    return this._data.fullscreen;
  }
  get maximized() {
    return this._data.maximized;
  }
  get floating() {
    return this._data.floating;
  }
  get mapped() {
    return this._data.mapped;
  }
  get opacity() {
    return this._data.opacity;
  }
  get z_index() {
    return this._data.z_index;
  }
  get tags() {
    return [...this._data.tags];
  }

  close() {
    raw.windowClose(this.id);
  }
  focus() {
    raw.windowFocus(this.id);
  }
  move(x, y, opts = {}) {
    raw.windowMove(
      this.id,
      Number(x),
      Number(y),
      Number(opts.duration ?? 0),
      easingJson(opts.easing)
    );
  }
  resize(width, height, opts = {}) {
    raw.windowResize(
      this.id,
      Number(width),
      Number(height),
      Number(opts.duration ?? 0),
      easingJson(opts.easing)
    );
  }
  setGeometry(x, y, width, height, opts = {}) {
    raw.windowSetGeometry(
      this.id,
      Number(x),
      Number(y),
      Number(width),
      Number(height),
      Number(opts.duration ?? 0),
      easingJson(opts.easing)
    );
  }
  setOpacity(value, opts = {}) {
    raw.windowSetOpacity(
      this.id,
      Number(value),
      Number(opts.duration ?? 0),
      easingJson(opts.easing)
    );
  }
  setZIndex(z) {
    raw.windowSetZIndex(this.id, Number(z));
  }
  setTags(tags) {
    raw.windowSetTags(this.id, JSON.stringify([...tags]));
  }
  setFloating(flag) {
    raw.windowSetFloating(this.id, Boolean(flag));
  }
  setFullscreen(flag) {
    raw.windowSetFullscreen(this.id, Boolean(flag));
  }
}

class OutputHandle {
  constructor(data) {
    this._data = data;
    this.id = data.id;
  }

  get name() {
    return this._data.name;
  }
  get x() {
    return this._data.x;
  }
  get y() {
    return this._data.y;
  }
  get width() {
    return this._data.width;
  }
  get height() {
    return this._data.height;
  }
  get usable_x() {
    return this._data.usable_x;
  }
  get usable_y() {
    return this._data.usable_y;
  }
  get usable_width() {
    return this._data.usable_width;
  }
  get usable_height() {
    return this._data.usable_height;
  }
  get scale() {
    return this._data.scale;
  }
  get focused() {
    return this._data.focused;
  }
  get tags() {
    return [...this._data.tags];
  }

  select(tags) {
    raw.outputSelectTags(this.id, JSON.stringify([...tags]));
  }
}

const ura = {
  window: {
    all() {
      return snapshot().windows.map(windowFrom);
    },
    focused() {
      const data = snapshot();
      if (data.focused_window_id == null) return null;
      const found = data.windows.find(
        (item) => item.id === data.focused_window_id
      );
      return found ? windowFrom(found) : null;
    },
    get(id) {
      const found = snapshot().windows.find(
        (item) => item.id === Number(id)
      );
      return found ? windowFrom(found) : null;
    },
  },
  output: {
    all() {
      return snapshot().outputs.map(outputFrom);
    },
    focused() {
      const data = snapshot();
      if (data.focused_output_id == null) return null;
      const found = data.outputs.find(
        (item) => item.id === data.focused_output_id
      );
      return found ? outputFrom(found) : null;
    },
    get(id) {
      const found = snapshot().outputs.find(
        (item) => item.id === Number(id)
      );
      return found ? outputFrom(found) : null;
    },
  },
  spawn(argv) {
    const list = Array.isArray(argv) ? argv : [argv];
    // `raw.spawn` JSON-encodes its argument itself and expects an array, so
    // passing pre-stringified JSON here used to turn every spawn into a
    // no-op (the native side parsed a JSON string, not an array).
    raw.spawn(list.map(String));
  },
  notify(summary, body) {
    raw.notify(String(summary), String(body));
  },
  quit() {
    raw.quit();
  },
  reload() {
    raw.reload();
  },
  runCommand(name, args = {}) {
    return invokeCommand(String(name), JSON.stringify(args ?? {}));
  },
  log(...args) {
    raw.log(args.map((value) => String(value)).join(" "));
  },
  use(plugin, options) {
    return usePlugin("global", plugin, options);
  },
};

function syncKeybinds() {
  raw.replaceKeybinds(
    JSON.stringify(
      [...keybinds.values()].map(({ mods, key, command }) => ({
        mods,
        key,
        command,
      }))
    )
  );
}

function syncRules() {
  raw.replaceRules(JSON.stringify([...rules.values()].map(({ rule }) => rule)));
}

function addListener(scope, event, handler, once) {
  const id = nextListener++;
  const name = String(event);
  listeners.set(id, { scope, event: name, handler, once });
  raw.subscribeEvent(name);
  return { dispose: () => removeListener(id) };
}

function removeListener(id) {
  const entry = listeners.get(id);
  if (!entry) return false;
  listeners.delete(id);
  raw.unsubscribeEvent(entry.event);
  return true;
}

function dispatchEvent(event, dataJson) {
  const data = JSON.parse(dataJson);
  const name = String(event);
  for (const [id, entry] of [...listeners]) {
    if (entry.event !== name && entry.event !== "*") continue;
    if (entry.once) removeListener(id);
    try {
      entry.handler(data);
    } catch (error) {
      raw.log(`event handler failed: ${error && error.stack ? error.stack : error}`);
    }
  }
}

function registerCommand(scope, name, spec = {}) {
  const command = String(name);
  const handler = spec.handler;
  if (typeof handler !== "function") {
    throw new TypeError(`command ${command} requires a handler`);
  }
  const token = Symbol(command);
  commands.set(command, {
    scope,
    token,
    description: spec.description ?? "",
    handler,
  });
  raw.registerCommand(command);
  return { dispose: () => unregisterCommand(scope, command, token) };
}

function unregisterCommand(scope, name, token) {
  const command = String(name);
  const entry = commands.get(command);
  if (!entry || entry.scope !== scope) return;
  if (token !== undefined && entry.token !== token) return;
  commands.delete(command);
  raw.unregisterCommand(command);
}

function parseChord(chord) {
  const value = String(chord).trim();
  if (!value) throw new TypeError("keybind chord must not be empty");
  const tokens = value.split("+");
  const key = tokens.pop();
  if (!key) throw new TypeError(`invalid keybind chord: ${chord}`);
  return { mods: tokens.join("+"), key };
}

function registerKeybind(scope, combo, handler) {
  if (typeof handler !== "function")
    throw new TypeError("keybind requires a handler");
  const chords = Array.isArray(combo) ? combo : [combo];
  if (chords.length === 0)
    throw new TypeError("keybind requires at least one chord");
  const parsed_chords = chords.map(parseChord);
  const id = nextKeybind++;
  const command = `__ura_keybind_${scope}_${id}`;
  const token = Symbol(command);
  commands.set(command, {
    scope,
    token,
    description: "",
    handler,
  });
  raw.registerCommand(command);
  const ids = [];
  for (const parsed of parsed_chords) {
    const keybindId = nextKeybind++;
    keybinds.set(keybindId, {
      scope,
      mods: parsed.mods,
      key: parsed.key,
      command,
    });
    ids.push(keybindId);
  }
  syncKeybinds();
  return {
    dispose() {
      for (const keybindId of ids) removeKeybind(keybindId, false);
      syncKeybinds();
      if (![...keybinds.values()].some((entry) => entry.command === command))
        unregisterCommand(scope, command, token);
    },
  };
}

function removeKeybind(id, sync = true) {
  const entry = keybinds.get(id);
  if (!entry) return;
  keybinds.delete(id);
  if (![...keybinds.values()].some((item) => item.command === entry.command))
    unregisterCommand(entry.scope, entry.command);
  if (sync) syncKeybinds();
}

function registerRule(scope, rule) {
  const id = nextRule++;
  rules.set(id, { scope, rule });
  syncRules();
  return { dispose: () => removeRule(id) };
}

function removeRule(id) {
  if (rules.delete(id)) syncRules();
}

function addTimer(scope, ms, fn, repeat) {
  const id = nextTimer++;
  const callback = () => {
    if (!repeat) {
      timers.delete(id);
    }
    try {
      fn();
    } catch (error) {
      raw.log(`timer failed: ${error && error.stack ? error.stack : error}`);
    }
  };
  const nativeId = repeat
    ? globalThis.setInterval(callback, Math.max(0, Number(ms)))
    : globalThis.setTimeout(callback, Math.max(0, Number(ms)));
  timers.set(id, { scope, nativeId, repeat });
  return { dispose: () => cancelTimer(id) };
}

function cancelTimer(id) {
  const entry = timers.get(id);
  if (!entry) return;
  if (entry.repeat) globalThis.clearInterval(entry.nativeId);
  else globalThis.clearTimeout(entry.nativeId);
  timers.delete(id);
}

function addChildScope(parent, child) {
  let children = childScopes.get(parent);
  if (!children) {
    children = new Set();
    childScopes.set(parent, children);
  }
  children.add(child);
}

function removeChildScope(parent, child) {
  const children = childScopes.get(parent);
  if (!children) return;
  children.delete(child);
  if (children.size === 0) childScopes.delete(parent);
}

function addScopedDisposable(scope, disposable) {
  let entries = scopedDisposables.get(scope);
  if (!entries) {
    entries = new Set();
    scopedDisposables.set(scope, entries);
  }
  entries.add(disposable);
}

function disposeScope(scopeId) {
  const scope = String(scopeId);
  for (const child of [...(childScopes.get(scope) ?? [])]) {
    disposeScope(child);
    removeChildScope(scope, child);
  }
  for (const disposable of [...(scopedDisposables.get(scope) ?? [])]) {
    try {
      disposable.dispose();
    } catch (error) {
      raw.log(`dispose failed: ${error && error.stack ? error.stack : error}`);
    }
  }
  scopedDisposables.delete(scope);
  for (const [id, entry] of [...listeners]) {
    if (entry.scope === scope) removeListener(id);
  }
  for (const [name, entry] of [...commands]) {
    if (entry.scope === scope)
      unregisterCommand(scope, name, entry.token);
  }
  let keybinds_changed = false;
  for (const [id, entry] of [...keybinds]) {
    if (entry.scope === scope) {
      removeKeybind(id, false);
      keybinds_changed = true;
    }
  }
  if (keybinds_changed) syncKeybinds();
  for (const [id, entry] of [...rules]) {
    if (entry.scope === scope) removeRule(id);
  }
  for (const [id, entry] of [...timers]) {
    if (entry.scope === scope) cancelTimer(id);
  }
}

function usePlugin(parentScope, plugin, options) {
  if (typeof plugin !== "function")
    throw new TypeError("use() requires a function");
  const parent = String(parentScope);
  const scope = `${parent}/use:${nextScope++}`;
  addChildScope(parent, scope);
  const api = createExtensionApi(scope);
  let result;
  try {
    result = plugin(api, options);
  } catch (error) {
    disposeScope(scope);
    removeChildScope(parent, scope);
    throw error;
  }
  if (result && typeof result.dispose === "function")
    addScopedDisposable(scope, result);
  return {
    dispose() {
      disposeScope(scope);
      removeChildScope(parent, scope);
    },
  };
}

function createExtensionApi(scopeId) {
  const scope = String(scopeId);
  return {
    window: ura.window,
    output: ura.output,
    spawn: ura.spawn,
    notify: ura.notify,
    quit: ura.quit,
    reload: ura.reload,
    runCommand: ura.runCommand,
    log: ura.log,
    on(event, handler) {
      return addListener(scope, event, handler, false);
    },
    once(event, handler) {
      return addListener(scope, event, handler, true);
    },
    registerCommand(name, spec) {
      return registerCommand(scope, name, spec);
    },
    registerKeybind(combo, handler) {
      return registerKeybind(scope, combo, handler);
    },
    registerRule(rule) {
      return registerRule(scope, rule);
    },
    timer: {
      after(ms, fn) {
        return addTimer(scope, ms, fn, false);
      },
      every(ms, fn) {
        return addTimer(scope, ms, fn, true);
      },
    },
    use(plugin, options) {
      return usePlugin(scope, plugin, options);
    },
    dispose() {
      disposeScope(scope);
    },
  };
}

function invokeCommand(name, argsJson) {
  const entry = commands.get(String(name));
  if (!entry) throw new Error(`unknown command: ${name}`);
  return entry.handler(JSON.parse(argsJson));
}

globalThis.__ura_create_api = createExtensionApi;
globalThis.__ura_dispose_scope = disposeScope;
globalThis.__ura_dispatch_event = dispatchEvent;
globalThis.__ura_run_command = invokeCommand;

export const window = ura.window;
export const output = ura.output;
export const spawn = ura.spawn;
export const notify = ura.notify;
export const quit = ura.quit;
export const reload = ura.reload;
export const runCommand = ura.runCommand;
export const log = ura.log;
export const use = ura.use;
export { createExtensionApi };
export default ura;
