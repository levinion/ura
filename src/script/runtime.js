const raw = globalThis.__ura_raw;

const listeners = new Map();
const commands = new Map();
const keybinds = new Map();
const rules = new Map();
const timers = new Map();
let nextListener = 1;
let nextRule = 1;
let nextKeybind = 1;
let nextTimer = 1;

function snapshot() {
  return JSON.parse(raw.snapshot());
}

function windowFrom(data) {
  return new WindowHandle(data);
}

function outputFrom(data) {
  return new OutputHandle(data);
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
  get userdata() {
    return this._data.userdata;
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
      String(opts.easing ?? "linear")
    );
  }
  resize(width, height, opts = {}) {
    raw.windowResize(
      this.id,
      Number(width),
      Number(height),
      Number(opts.duration ?? 0),
      String(opts.easing ?? "linear")
    );
  }
  setOpacity(value, opts = {}) {
    raw.windowSetOpacity(
      this.id,
      Number(value),
      Number(opts.duration ?? 0),
      String(opts.easing ?? "linear")
    );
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
    raw.spawn(JSON.stringify(list.map(String)));
  },
  notify(summary, body) {
    raw.notify(String(summary), String(body));
  },
  quit() {
    raw.quit();
  },
  log(...args) {
    raw.log(args.map((value) => String(value)).join(" "));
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
  return id;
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
  commands.set(command, {
    scope,
    description: spec.description ?? "",
    handler,
  });
  raw.registerCommand(command);
  return command;
}

function unregisterCommand(scope, name) {
  const command = String(name);
  const entry = commands.get(command);
  if (!entry || entry.scope !== scope) return;
  commands.delete(command);
  raw.unregisterCommand(command);
}

function registerKeybind(scope, mods, key, handler) {
  const id = nextKeybind++;
  const command = `__ura_keybind_${scope}_${id}`;
  registerCommand(scope, command, { handler });
  keybinds.set(id, { scope, mods: String(mods), key: String(key), command });
  syncKeybinds();
  return { id, dispose: () => removeKeybind(id) };
}

function removeKeybind(id) {
  const entry = keybinds.get(id);
  if (!entry) return;
  unregisterCommand(entry.scope, entry.command);
  keybinds.delete(id);
  syncKeybinds();
}

function registerRule(scope, rule) {
  const id = nextRule++;
  rules.set(id, { scope, rule });
  syncRules();
  return { id, dispose: () => removeRule(id) };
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
  return {
    id,
    cancel() {
      cancelTimer(id);
    },
  };
}

function cancelTimer(id) {
  const entry = timers.get(id);
  if (!entry) return;
  if (entry.repeat) globalThis.clearInterval(entry.nativeId);
  else globalThis.clearTimeout(entry.nativeId);
  timers.delete(id);
}

function disposeScope(scopeId) {
  const scope = String(scopeId);
  for (const [id, entry] of [...listeners]) {
    if (entry.scope === scope) removeListener(id);
  }
  for (const [name, entry] of [...commands]) {
    if (entry.scope === scope) unregisterCommand(scope, name);
  }
  for (const [id, entry] of [...keybinds]) {
    if (entry.scope === scope) removeKeybind(id);
  }
  for (const [id, entry] of [...rules]) {
    if (entry.scope === scope) removeRule(id);
  }
  for (const [id, entry] of [...timers]) {
    if (entry.scope === scope) cancelTimer(id);
  }
}

function createExtensionApi(scopeId) {
  const scope = String(scopeId);
  return {
    window: ura.window,
    output: ura.output,
    spawn: ura.spawn,
    notify: ura.notify,
    quit: ura.quit,
    log: ura.log,
    on(event, handler) {
      return addListener(scope, event, handler, false);
    },
    once(event, handler) {
      return addListener(scope, event, handler, true);
    },
    off(id) {
      return removeListener(id);
    },
    registerCommand(name, spec) {
      return registerCommand(scope, name, spec);
    },
    registerKeybind(mods, key, handler) {
      return registerKeybind(scope, mods, key, handler);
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
    dispose() {
      disposeScope(scope);
    },
  };
}

function runCommand(name, argsJson) {
  const entry = commands.get(String(name));
  if (!entry) throw new Error(`unknown command: ${name}`);
  return entry.handler(JSON.parse(argsJson));
}

globalThis.__ura_create_api = createExtensionApi;
globalThis.__ura_dispose_scope = disposeScope;
globalThis.__ura_dispatch_event = dispatchEvent;
globalThis.__ura_run_command = runCommand;

export const window = ura.window;
export const output = ura.output;
export const spawn = ura.spawn;
export const notify = ura.notify;
export const quit = ura.quit;
export const log = ura.log;
export { createExtensionApi };
export default ura;
