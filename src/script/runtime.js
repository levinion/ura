import { createLayoutEngine } from "ura/internal/layout";
import { createAnimationEngine } from "ura/internal/animation";

const raw = globalThis.__ura_raw;

const listeners = new Map();
const commands = new Map();
const keybindMap = new Map();
const rules = new Map();
const timers = new Map();
const transitions = [];
const childScopes = new Map();
const scopedDisposables = new Map();
const disposeCallbacks = new Map();
const previousTags = new Map();
const lastIndexes = new Map();
let nextListener = 1;
let nextRule = 1;
let nextKeybind = 1;
let nextTimer = 1;
let nextScope = 1;

function windowFrom(data) {
  return data ? new WindowHandle(data) : null;
}

function outputFrom(data) {
  return data ? new OutputHandle(data) : null;
}

function finite_or_null(value) {
  const number = Number(value);
  return Number.isFinite(number) ? number : null;
}

function rect_payload(rect) {
  if (!rect || typeof rect !== "object") return null;
  const x = finite_or_null(rect.x);
  const y = finite_or_null(rect.y);
  const width = finite_or_null(rect.width);
  const height = finite_or_null(rect.height);
  if (x === null || y === null || width === null || height === null)
    return null;
  return { x, y, width, height };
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

function animation_extras(options) {
  if (
    options.from === undefined && options.from_opacity === undefined
    && options.opacity === undefined && options.rotation === undefined
  )
    return null;
  return {
    from: rect_payload(options.from),
    from_opacity: finite_or_null(options.from_opacity),
    opacity: finite_or_null(options.opacity),
    rotation: finite_or_null(options.rotation),
  };
}

function tag_parts(value) {
  const text = String(value).trim();
  if (!text) return null;
  if (/^[0-9]+$/.test(text))
    return { namespace: "", index: Number(text) };
  const colon = text.lastIndexOf(":");
  if (colon >= 0) {
    const suffix = text.slice(colon + 1);
    if (/^[0-9]+$/.test(suffix))
      return { namespace: text.slice(0, colon), index: Number(suffix) };
  }
  return { namespace: text, index: 1 };
}

function format_tag(namespace, index) {
  const ns = String(namespace ?? "");
  const value = Number(index);
  const clamped = Number.isFinite(value) ? Math.max(1, Math.trunc(value)) : 1;
  return `${ns}:${clamped}`;
}

function canonical_tag(value) {
  const parts = tag_parts(value);
  if (!parts) return null;
  return format_tag(parts.namespace, parts.index);
}

function canonical_tags(values) {
  const result = [];
  for (const value of values ?? []) {
    const tag = canonical_tag(value);
    if (tag && !result.includes(tag)) result.push(tag);
  }
  return result;
}

function compare_tags(lhs, rhs) {
  const a = tag_parts(lhs);
  const b = tag_parts(rhs);
  if (!a || !b) return String(lhs).localeCompare(String(rhs));
  if (a.namespace !== b.namespace)
    return a.namespace === ""
      ? -1
      : b.namespace === ""
        ? 1
        : a.namespace.localeCompare(b.namespace);
  return a.index - b.index;
}

function active_tags() {
  const tags = [];
  for (const output of raw.outputAll())
    for (const tag of output.tags) tags.push(tag);
  for (const window of raw.windowAll()) {
    if (!window.mapped) continue;
    for (const tag of window.tags) tags.push(tag);
  }
  return tags;
}

function save_previous_tags(output, next) {
  const current = [...(output?.tags ?? [])];
  if (current.length > 0) previousTags.set(output.id, current);
  const indexes = lastIndexes.get(output.id) ?? new Map();
  for (const tag of next) {
    const parts = tag_parts(tag);
    if (parts) indexes.set(parts.namespace, parts.index);
  }
  lastIndexes.set(output.id, indexes);
}

const tag_api = {
  parse(value) {
    const parts = tag_parts(value);
    if (!parts) return null;
    return {
      namespace: parts.namespace,
      index: parts.index,
      name: format_tag(parts.namespace, parts.index),
    };
  },
  format(namespace, index) {
    return format_tag(namespace, index);
  },
  all() {
    return [...new Set(active_tags().map((tag) => canonical_tag(tag)))]
      .filter(Boolean)
      .sort(compare_tags);
  },
  namespaces() {
    const namespaces = new Set();
    for (const tag of tag_api.all()) {
      const parts = tag_parts(tag);
      if (parts) namespaces.add(parts.namespace);
    }
    return [...namespaces].sort((lhs, rhs) => {
      if (lhs === rhs) return 0;
      if (lhs === "") return -1;
      if (rhs === "") return 1;
      return lhs.localeCompare(rhs);
    });
  },
  byNamespace(namespace) {
    const ns = String(namespace ?? "");
    return tag_api.all().filter((tag) => tag_parts(tag)?.namespace === ns);
  },
  windows(tag) {
    const wanted = canonical_tag(tag);
    if (!wanted) return [];
    return raw
      .windowAll()
      .filter((window) => window.mapped && window.tags.includes(wanted))
      .map(windowFrom);
  },
};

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
    return floatingWindows.has(this.id);
  }
  get mapped() {
    return this._data.mapped;
  }
  get opacity() {
    return this._data.opacity;
  }
  get pid() {
    return this._data.pid ?? 0;
  }
  get lru() {
    return this._data.lru ?? 0;
  }
  get rotation() {
    return this._data.rotation ?? 0;
  }
  get border_color() {
    return this._data.border_color ?? "";
  }
  get corner_radius() {
    return this._data.corner_radius ?? 0;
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
  move(x, y, options) {
    const rect = {
      x: Number(x),
      y: Number(y),
      width: this.width,
      height: this.height,
    };
    const opts = options === undefined
      ? resolve_transition({ window: this, to: rect, kind: "move" })
      : options;
    const value = opts ?? {};
    raw.windowMove(
      this.id,
      rect.x,
      rect.y,
      Number(value.duration ?? 0),
      easingPayload(value.easing),
      animation_extras(value)
    );
  }
  resize(width, height, options) {
    const rect = {
      x: this.x,
      y: this.y,
      width: Number(width),
      height: Number(height),
    };
    const opts = options === undefined
      ? resolve_transition({ window: this, to: rect, kind: "resize" })
      : options;
    const value = opts ?? {};
    raw.windowResize(
      this.id,
      rect.width,
      rect.height,
      Number(value.duration ?? 0),
      easingPayload(value.easing),
      animation_extras(value)
    );
  }
  get rect() {
    return { x: this.x, y: this.y, width: this.width, height: this.height };
  }
  setGeometry(x, y, width, height, options) {
    let rect;
    let optsArg = options;
    if (x && typeof x === "object") {
      rect = {
        x: Number(x.x),
        y: Number(x.y),
        width: Number(x.width),
        height: Number(x.height),
      };
      optsArg = y;
    } else {
      rect = {
        x: Number(x),
        y: Number(y),
        width: Number(width),
        height: Number(height),
      };
    }
    const opts = optsArg === undefined
      ? resolve_transition({ window: this, to: rect, kind: "geometry" })
      : optsArg;
    const value = opts ?? {};
    raw.windowSetGeometry(
      this.id,
      rect.x,
      rect.y,
      rect.width,
      rect.height,
      Number(value.duration ?? 0),
      easingPayload(value.easing),
      animation_extras(value)
    );
  }
  animateClose(x, y, width, height, options) {
    let rect;
    let optsArg = options;
    if (x && typeof x === "object") {
      rect = {
        x: Number(x.x),
        y: Number(x.y),
        width: Number(x.width),
        height: Number(x.height),
      };
      optsArg = y;
    } else {
      rect = {
        x: Number(x),
        y: Number(y),
        width: Number(width),
        height: Number(height),
      };
    }
    const value = optsArg ?? {};
    raw.windowAnimateClose(
      this.id,
      rect.x,
      rect.y,
      rect.width,
      rect.height,
      Number(value.duration ?? 0),
      easingPayload(value.easing),
      animation_extras(value)
    );
  }
  setRotation(degrees, opts = {}) {
    raw.windowSetRotation(
      this.id,
      Number(degrees),
      Number(opts.duration ?? 0),
      easingPayload(opts.easing)
    );
  }
  setOpacity(value, opts = {}) {
    raw.windowSetOpacity(
      this.id,
      Number(value),
      Number(opts.duration ?? 0),
      easingPayload(opts.easing)
    );
  }
  setZIndex(z) {
    raw.windowSetZIndex(this.id, Number(z));
  }
  setTags(tags) {
    raw.windowSetTags(this.id, canonical_tags(tags));
  }
  addTag(tag) {
    const wanted = canonical_tag(tag);
    if (!wanted) return;
    const tags = this.tags;
    if (tags.includes(wanted)) return;
    raw.windowSetTags(this.id, [...tags, wanted]);
  }
  removeTag(tag) {
    const wanted = canonical_tag(tag);
    if (!wanted) return;
    const tags = this.tags;
    if (!tags.includes(wanted) || tags.length <= 1) return;
    raw.windowSetTags(
      this.id,
      tags.filter((item) => item !== wanted)
    );
  }
  toggleTag(tag) {
    const wanted = canonical_tag(tag);
    if (!wanted) return;
    if (this.tags.includes(wanted)) this.removeTag(wanted);
    else this.addTag(wanted);
  }
  setIndex(index, options) {
    const target = Number(index);
    if (!Number.isFinite(target)) return;
    const parsed = tag_parts(this.tags[0] ?? ":1");
    const ns = parsed?.namespace ?? "";
    const tag = format_tag(ns, Math.trunc(target));
    this.setTags([tag]);
    if (options?.follow === true) {
      const output = ura.output.get(this.output) ?? ura.output.focused();
      output?.setTags([tag]);
    }
  }
  shiftIndex(delta, options) {
    const step = Number(delta);
    if (!Number.isFinite(step) || step === 0) return;
    const parsed = tag_parts(this.tags[0] ?? ":1");
    const ns = parsed?.namespace ?? "";
    let index = (parsed?.index ?? 1) + step;
    const wrap = options?.wrap;
    if (Number.isInteger(wrap) && wrap >= 1)
      index = ((((index - 1) % wrap) + wrap) % wrap) + 1;
    const tag = format_tag(ns, index);
    this.setTags([tag]);
    if (options?.follow === true) {
      const output = ura.output.get(this.output) ?? ura.output.focused();
      output?.setTags([tag]);
    }
  }
  setFloating(flag) {
    const next = !!flag;
    const prev = floatingWindows.has(this.id);
    if (next === prev) {
      // Re-asserting keeps the scene layer in sync after a rule/map reset.
      if (next && !this.fullscreen) this.setZIndex(ura.layer.floating);
      return;
    }
    // Capture before leaving the set: remember_floating_geometry() only
    // tracks windows that are currently floating.
    if (!next) remember_floating_geometry(this);
    if (next) floatingWindows.add(this.id);
    else floatingWindows.delete(this.id);
    if (!this.fullscreen) {
      if (next) {
        this.setZIndex(ura.layer.floating);
        restore_floating_geometry(this);
      } else {
        this.setZIndex(ura.layer.normal);
      }
    }
    deliverEvent("window.floating", {
      id: this.id,
      floating: next,
      window: this,
    });
  }
  setFullscreen(flag) {
    raw.windowSetFullscreen(this.id, Boolean(flag));
  }
  toggleFloating() {
    this.setFloating(!this.floating);
  }
  toggleFullscreen() {
    this.setFullscreen(!this.fullscreen);
  }
  setBorderColor(color) {
    raw.windowSetBorderColor(this.id, String(color));
  }
  setCornerRadius(radius) {
    const value = Number(radius);
    raw.windowSetCornerRadius(
      this.id,
      Number.isFinite(value) ? Math.max(0, value) : 0
    );
  }
  center(options) {
    const output = ura.output.get(this.output) ?? ura.output.focused();
    if (!output) return;
    const x = Math.round(
      output.usable_x + (output.usable_width - this.width) / 2
    );
    const y = Math.round(
      output.usable_y + (output.usable_height - this.height) / 2
    );
    this.setGeometry(x, y, this.width, this.height, options);
  }
  nextIndex(options) {
    this.shiftIndex(1, options);
  }
  prevIndex(options) {
    this.shiftIndex(-1, options);
  }
  beginMove() {
    raw.windowBeginMove(this.id);
  }
  beginResize() {
    raw.windowBeginResize(this.id);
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
  get usable() {
    return {
      x: this.usable_x,
      y: this.usable_y,
      width: this.usable_width,
      height: this.usable_height,
    };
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
  get dpms() {
    return this._data.dpms ?? true;
  }

  setDpms(enabled) {
    raw.outputSetDpms(this.id, Boolean(enabled));
  }
  setTags(tags) {
    const next = canonical_tags(tags);
    save_previous_tags(this, next);
    raw.outputSelectTags(this.id, next);
  }
  toggleTag(tag) {
    const wanted = canonical_tag(tag);
    if (!wanted) return;
    const tags = this.tags;
    if (tags.includes(wanted)) {
      if (tags.length <= 1) return;
      this.setTags(tags.filter((item) => item !== wanted));
      return;
    }
    this.setTags([...tags, wanted]);
  }
  restoreTags() {
    const previous = previousTags.get(this.id);
    if (!previous || previous.length === 0) return;
    this.setTags(previous);
  }
  setNamespace(namespace, index) {
    const ns = String(namespace ?? "");
    const indexes = lastIndexes.get(this.id);
    let target = Number(index);
    if (!Number.isFinite(target)) {
      const recorded = indexes?.get(ns);
      if (Number.isFinite(recorded)) target = recorded;
    }
    if (!Number.isFinite(target)) {
      const active = tag_api.byNamespace(ns);
      const lowest = active.length > 0 ? tag_parts(active[0]).index : 1;
      target = lowest;
    }
    this.setTags([format_tag(ns, target)]);
  }
  nextIndex(options) {
    this.shiftIndex(1, options);
  }
  prevIndex(options) {
    this.shiftIndex(-1, options);
  }
  shiftIndex(step, options) {
    const primary = canonical_tag(this.tags[0] ?? ":1");
    if (!primary || !Number.isFinite(step) || step === 0) return;
    const parts = tag_parts(primary);
    let index = parts.index + step;
    const wrap = options?.wrap;
    if (Number.isInteger(wrap) && wrap >= 1)
      index = ((((index - 1) % wrap) + wrap) % wrap) + 1;
    this.setTags([format_tag(parts.namespace, index)]);
  }
  setIndex(index) {
    const target = Number(index);
    if (!Number.isFinite(target)) return;
    const parts = tag_parts(this.tags[0] ?? ":1");
    const ns = parts?.namespace ?? "";
    this.setTags([format_tag(ns, Math.trunc(target))]);
  }
  nextNamespace() {
    this.shiftNamespace(1);
  }
  prevNamespace() {
    this.shiftNamespace(-1);
  }
  shiftNamespace(step) {
    const namespaces = tag_api.namespaces();
    if (namespaces.length === 0) return;
    const primary = tag_parts(this.tags[0] ?? ":1");
    const current = namespaces.indexOf(primary?.namespace ?? "");
    const next = ((current < 0 ? 0 : current) + step + namespaces.length)
      % namespaces.length;
    this.setNamespace(namespaces[next]);
  }
  windows() {
    const tags = this.tags;
    return raw
      .windowAll()
      .filter(
        (window) =>
          window.mapped && window.tags.some((tag) => tags.includes(tag))
      )
      .map(windowFrom);
  }
}

function resolve_transition(context) {
  for (let i = transitions.length - 1; i >= 0; i--) {
    const entry = transitions[i];
    try {
      const result = entry.resolver(context);
      if (result !== undefined && result !== null) return result;
    } catch (error) {
      raw.log(
        `transition resolver failed: ${error && error.stack ? error.stack : error}`
      );
    }
  }
  return undefined;
}

// Multi-stage idle timeouts: C++ owns the timers (by name); JS owns the
// per-stage callbacks and fired state. Stages are scoped: disposing an
// ExtensionAPI scope removes exactly its stages.
const idle_stages = new Map();

function add_idle_timeout(scope, name, seconds, onIdle, onResume) {
  if (typeof name !== "string" || name.length === 0)
    throw new TypeError("idle timeout name must be a non-empty string");
  const secs = Number(seconds);
  if (!Number.isFinite(secs) || secs <= 0)
    throw new RangeError("idle timeout seconds must be a finite number > 0");
  idle_stages.set(name, {
    scope: String(scope),
    onIdle: typeof onIdle === "function" ? onIdle : null,
    onResume: typeof onResume === "function" ? onResume : null,
    fired: false,
  });
  raw.idleAddTimeout(name, Math.round(secs * 1000));
  return {
    dispose() {
      remove_idle_timeout(scope, name);
    },
  };
}

function remove_idle_timeout(scope, name) {
  const stage = idle_stages.get(name);
  if (!stage || stage.scope !== String(scope))
    return;
  idle_stages.delete(name);
  raw.idleRemoveTimeout(name);
}

function clear_idle_timeouts(scope) {
  if (scope === null) {
    idle_stages.clear();
    raw.idleClearTimeouts();
    return;
  }
  for (const [name, stage] of [...idle_stages]) {
    if (stage.scope !== String(scope))
      continue;
    idle_stages.delete(name);
    raw.idleRemoveTimeout(name);
  }
}

const ura = {
  window: {
    all() {
      return raw.windowAll().map(windowFrom);
    },
    focused() {
      return windowFrom(raw.windowFocused());
    },
    get(id) {
      return windowFrom(raw.windowGet(Number(id)));
    },
    atCursor() {
      const pos = raw.cursorPosition();
      const px = pos.x ?? 0;
      const py = pos.y ?? 0;
      let best = null;
      for (const item of raw.windowAll()) {
        if (!item.mapped) continue;
        if (
          px < item.x || px >= item.x + item.width
          || py < item.y || py >= item.y + item.height
        )
          continue;
        if (!best || item.z_index > best.z_index) best = item;
      }
      return windowFrom(best);
    },
    swapOrder(idA, idB) {
      return Boolean(raw.windowSwapOrder(Number(idA), Number(idB)));
    },
    moveBefore(id, targetId) {
      return Boolean(raw.windowMoveBefore(Number(id), Number(targetId)));
    },
  },
  output: {
    all() {
      return raw.outputAll().map(outputFrom);
    },
    focused() {
      return outputFrom(raw.outputFocused());
    },
    get(id) {
      return outputFrom(raw.outputGet(Number(id)));
    },
    byName(name) {
      const target = String(name);
      const found = raw.outputAll().find((item) => item.name === target);
      return outputFrom(found);
    },
    setDefaultTags(tags) {
      const list = Array.isArray(tags) ? tags : [tags];
      const next = canonical_tags(list);
      if (next.length > 0) raw.outputSetDefaultTags(next);
    },
  },
  tag: tag_api,
  layer: Object.freeze({ ...raw.layers }),
  input: {
    setKeyboard(config = {}) {
      raw.inputSetKeyboard(config ?? {});
    },
    setPointer(config = {}) {
      raw.inputSetPointer(config ?? {});
    },
    setTouchpad(config = {}) {
      raw.inputSetTouchpad(config ?? {});
    },
    setFocus(config = {}) {
      raw.inputSetFocus(config ?? {});
    },
  },
  cursor: {
    pos() {
      const pos = raw.cursorPosition();
      return { x: pos.x ?? 0, y: pos.y ?? 0 };
    },
    setTheme(name, size) {
      raw.cursorSetTheme(String(name), Number(size ?? 24));
    },
    setVisible(visible) {
      raw.cursorSetVisible(Boolean(visible));
    },
    isVisible() {
      return Boolean(raw.cursorVisible());
    },
    setShape(name) {
      raw.cursorSetShape(String(name));
    },
  },
  env: {
    get(name) {
      const value = raw.envGet(String(name));
      return value === undefined || value === null ? null : value;
    },
    set(name, value) {
      if (name && typeof name === "object") {
        for (const [key, entry] of Object.entries(name))
          raw.envSet(String(key), String(entry));
        return;
      }
      raw.envSet(String(name), String(value));
    },
    unset(name) {
      raw.envUnset(String(name));
    },
  },
  idle: {
    setInhibitor(enabled) {
      raw.idleSetInhibitor(Boolean(enabled));
    },
    notifyActivity() {
      raw.idleNotifyActivity();
    },
    isIdle() {
      return Boolean(raw.isIdle());
    },
    addTimeout(name, seconds, onIdle, onResume) {
      return add_idle_timeout("global", name, seconds, onIdle, onResume);
    },
    removeTimeout(name) {
      remove_idle_timeout("global", name);
    },
    clearTimeouts() {
      clear_idle_timeouts(null);
    },
  },
  spawn(argv) {
    const list = Array.isArray(argv) ? argv : [argv];
    raw.spawn(list.map(String));
  },
  shell(command) {
    raw.spawn(["sh", "-c", String(command)]);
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
  emit(event, data) {
    deliverEvent(String(event), data === undefined ? null : data);
  },
  runCommand(name, args = {}) {
    return invokeCommand(String(name), args ?? {});
  },
  registerCommand(name, spec) {
    return registerCommand("global", name, spec);
  },
  registerCommands(bindings) {
    return registerCommands("global", bindings);
  },
  registerKeybinds(bindings, options) {
    return registerKeybinds("global", bindings, options);
  },
  keybinds() {
    return [...keybindMap.values()].map((entry) => ({
      combo: entry.combo,
      description: entry.description,
      repeat: entry.repeat,
      locked: entry.locked,
      release: entry.release,
    }));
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
    [...keybindMap.values()].map(
      ({ mods, key, command, repeat, locked, release }) => ({
        mods,
        key,
        command,
        repeat: !!repeat,
        locked: !!locked,
        release: !!release,
      })
    )
  );
}

function rule_matches(pattern, value) {
  if (pattern === undefined || pattern === null || pattern === "") return true;
  if (pattern instanceof RegExp) {
    pattern.lastIndex = 0;
    return pattern.test(String(value ?? ""));
  }
  return String(pattern) === String(value ?? "");
}

function rule_dimension(value, usable) {
  const size = Number(value);
  if (!Number.isFinite(size) || size <= 0)
    return null;
  // Convention: values in (0, 1] are fractions of the usable dimension,
  // values > 1 are pixels.
  return Math.round(size <= 1 ? usable * size : size);
}

function apply_rule(ura, window, rule, geometryOnly = false) {
  if (!rule_matches(rule.app_id, window.app_id)) return;
  if (!rule_matches(rule.title, window.title)) return;
  const output = ura.output.get(window.output);
  if (!rule_matches(rule.output, output ? output.name : "")) return;
  if (!geometryOnly) {
    if (Array.isArray(rule.tags))
      window.setTags(rule.tags);
    if (rule.floating !== undefined) window.setFloating(!!rule.floating);
    if (rule.fullscreen !== undefined) window.setFullscreen(!!rule.fullscreen);
    if (rule.opacity !== undefined) window.setOpacity(Number(rule.opacity));
    if (rule.border_color !== undefined)
      window.setBorderColor(String(rule.border_color));
    if (rule.corner_radius !== undefined)
      window.setCornerRadius(Number(rule.corner_radius));
  }
  if (
    rule.width !== undefined || rule.height !== undefined || rule.center
  ) {
    const targetOutput = output ?? ura.output.focused();
    let x = window.x;
    let y = window.y;
    let width = window.width;
    let height = window.height;
    if (targetOutput) {
      const resolved_width = rule.width !== undefined
        ? rule_dimension(rule.width, targetOutput.usable_width)
        : null;
      const resolved_height = rule.height !== undefined
        ? rule_dimension(rule.height, targetOutput.usable_height)
        : null;
      if (resolved_width !== null) width = resolved_width;
      if (resolved_height !== null) height = resolved_height;
      if (rule.center) {
        x = Math.round(
          targetOutput.usable_x + (targetOutput.usable_width - width) / 2
        );
        y = Math.round(
          targetOutput.usable_y + (targetOutput.usable_height - height) / 2
        );
      }
      x = Math.min(
        Math.max(x, targetOutput.usable_x),
        Math.max(
          targetOutput.usable_x,
          targetOutput.usable_x + targetOutput.usable_width - width
        )
      );
      y = Math.min(
        Math.max(y, targetOutput.usable_y),
        Math.max(
          targetOutput.usable_y,
          targetOutput.usable_y + targetOutput.usable_height - height
        )
      );
    }
    window.setGeometry({ x, y, width, height });
  }
  // z_index is re-asserted in both passes: mapping a window resets
  // its scene ZOrder to Normal, which would drop a pre_map-only value.
  if (rule.z_index !== undefined) window.setZIndex(Number(rule.z_index));
  if (!geometryOnly && rule.focus === true) window.focus();
}

const ura_applied_rules = new Set();

// Floating is pure JS state: the compositor no longer tracks it, and
// snapshot items carry no floating field. setFloating updates this set
// and fires window.floating; external window.floating events sync it.
const floatingWindows = new Set();

// Last known geometry of each floating window. It seeds from the initial
// mapped size (before layout.js retiles the window), so the first
// toggleFloating() can restore a sensible size instead of the tiled slot.
const floatingGeometry = new Map();

// Subscribe the runtime to events handled directly inside dispatchEvent()
// (window rules, floating geometry/layer sync, client fullscreen requests,
// close cleanup, and multi-stage idle timeouts) so they always run even when
// no user listener subscribes to them explicitly.
raw.subscribeEvent("window.pre_map");
raw.subscribeEvent("window.map");
raw.subscribeEvent("window.floating");
raw.subscribeEvent("window.move");
raw.subscribeEvent("window.resize");
raw.subscribeEvent("window.fullscreen");
raw.subscribeEvent("window.request_fullscreen");
raw.subscribeEvent("window.close");
raw.subscribeEvent("idle.timeout");
raw.subscribeEvent("idle.resume");

function floating_bounds(rect) {
  return rect
    && Number.isFinite(rect.x) && Number.isFinite(rect.y)
    && rect.width > 0 && rect.height > 0;
}

function clamp_floating_geometry(output, rect) {
  if (!output) return { ...rect };
  const width = Math.min(
    Math.max(1, Math.round(rect.width)),
    Math.max(1, Math.round(output.usable_width))
  );
  const height = Math.min(
    Math.max(1, Math.round(rect.height)),
    Math.max(1, Math.round(output.usable_height))
  );
  const max_x = output.usable_x + Math.max(0, output.usable_width - width);
  const max_y = output.usable_y + Math.max(0, output.usable_height - height);
  return {
    x: Math.round(Math.min(Math.max(rect.x, output.usable_x), max_x)),
    y: Math.round(Math.min(Math.max(rect.y, output.usable_y), max_y)),
    width,
    height,
  };
}

function floating_output_for(window) {
  return ura.output.get(window.output) ?? ura.output.focused() ?? null;
}

function remember_floating_geometry(window) {
  if (!window || window.fullscreen) return;
  if (!floatingWindows.has(window.id)) return;
  if (!(window.width > 0 && window.height > 0)) return;
  floatingGeometry.set(window.id, {
    x: window.x,
    y: window.y,
    width: window.width,
    height: window.height,
    hasPos: true,
  });
}

// Restores the remembered floating rectangle (first float centers the initial
// mapped size on the output; later floats keep where the user left it).
function restore_floating_geometry(window) {
  const saved = floatingGeometry.get(window.id);
  if (!floating_bounds(saved)) return false;
  const output = floating_output_for(window);
  let rect = {
    x: saved.x,
    y: saved.y,
    width: saved.width,
    height: saved.height,
  };
  if (!saved.hasPos) {
    if (!output) return false;
    const width = Math.min(saved.width, output.usable_width);
    const height = Math.min(saved.height, output.usable_height);
    rect = {
      x: Math.round(output.usable_x + (output.usable_width - width) / 2),
      y: Math.round(output.usable_y + (output.usable_height - height) / 2),
      width,
      height,
    };
  }
  const placed = clamp_floating_geometry(output, rect);
  // No explicit options: a registered transition resolver may animate the
  // floating toggle like any other geometry change.
  window.setGeometry(placed.x, placed.y, placed.width, placed.height);
  floatingGeometry.set(window.id, { ...placed, hasPos: true });
  return true;
}

function apply_rules_for_window(ura, window, geometryOnly = false) {
  if (!geometryOnly) {
    if (ura_applied_rules.has(window.id)) return;
    ura_applied_rules.add(window.id);
  }
  for (const { rule } of rules.values())
    apply_rule(ura, window, rule, geometryOnly);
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

function deliverEvent(name, data) {
  for (const [id, entry] of [...listeners]) {
    if (entry.event !== name && entry.event !== "*") continue;
    if (entry.once) removeListener(id);
    try {
      entry.handler(data, name);
    } catch (error) {
      raw.log(`event handler failed: ${error && error.stack ? error.stack : error}`);
    }
  }
}

function dispatchEvent(event, payload) {
  const name = String(event);
  let data = payload;
  const hasId = data && typeof data === "object" && typeof data.id === "number";
  let cachedWindow;
  const getEventWindow = () => {
    if (cachedWindow === undefined)
      cachedWindow = hasId ? ura.window.get(data.id) : null;
    return cachedWindow;
  };
  let mutatedWindow = false;
  // Rules (including RegExp ones) run before user window.pre_map handlers so
  // handlers observe the final tags, floating, opacity, and border color.
  if (name === "window.pre_map" && hasId) {
    const window = getEventWindow();
    if (window) {
      apply_rules_for_window(ura, window);
      mutatedWindow = true;
    }
  }
  if (name === "window.map" && hasId && data.initial !== false) {
    // Clients may override pre_map geometry with their initial commit
    // size, and mapping resets the scene ZOrder; re-assert rule
    // geometry and z_index once the window is mapped.
    const window = getEventWindow();
    if (window) {
      // Remember the initial mapped size before layout.js retiles it, so the
      // first toggleFloating() can restore something meaningful.
      if (
        !floatingGeometry.has(window.id) && window.width > 0
        && window.height > 0
      ) {
        floatingGeometry.set(window.id, {
          x: window.x,
          y: window.y,
          width: window.width,
          height: window.height,
          hasPos: floatingWindows.has(window.id),
        });
      }
      // Mapping resets ZOrder to Normal: put a floating window back on top.
      // A matching rule with an explicit z_index re-asserts itself below.
      if (floatingWindows.has(window.id) && !window.fullscreen) {
        window.setZIndex(ura.layer.floating);
        mutatedWindow = true;
      }
      apply_rules_for_window(ura, window, ura_applied_rules.has(window.id));
      mutatedWindow = true;
    }
  }
  if (name === "idle.timeout" && data && typeof data === "object") {
    const stage = idle_stages.get(data.name);
    if (stage) {
      stage.fired = true;
      if (stage.onIdle) {
        try {
          stage.onIdle({ name: data.name, timeout: data.timeout });
        } catch (error) {
          raw.log(
            `idle onIdle handler failed: ${error && error.stack ? error.stack : error}`
          );
        }
      }
    }
  } else if (name === "idle.resume") {
    for (const stage of idle_stages.values()) {
      if (!stage.fired) continue;
      stage.fired = false;
      if (stage.onResume) {
        try {
          stage.onResume({ idle: data && typeof data === "object" ? data.idle : undefined });
        } catch (error) {
          raw.log(
            `idle onResume handler failed: ${error && error.stack ? error.stack : error}`
          );
        }
      }
    }
  }
  if (name === "window.floating" && hasId) {
    if (data.floating) floatingWindows.add(data.id);
    else floatingWindows.delete(data.id);
  }
  if ((name === "window.move" || name === "window.resize") && hasId) {
    const window = getEventWindow();
    if (window) remember_floating_geometry(window);
  }
  if (name === "window.fullscreen" && hasId) {
    // Leaving fullscreen returns a floating window to its own layer (C++
    // restores the pre-fullscreen layer; the JS set must agree).
    if (!data.fullscreen && floatingWindows.has(data.id)) {
      const window = getEventWindow();
      if (window && window.z_index !== ura.layer.floating) {
        window.setZIndex(ura.layer.floating);
        mutatedWindow = true;
      }
    }
  }
  if (name === "window.request_fullscreen" && hasId) {
    // Client-initiated fullscreen (video players, games) works without a
    // user handler; registerCommand/on overrides still run afterwards.
    const requested = data.requested_fullscreen ?? data.fullscreen;
    if (requested !== undefined) {
      const window = getEventWindow();
      if (window) {
        window.setFullscreen(Boolean(requested));
        mutatedWindow = true;
      }
    }
  }
  if (hasId) {
    if (name.startsWith("window.")) {
      // Refresh if built-in pre-handlers mutated the window synchronously.
      const window = mutatedWindow ? ura.window.get(data.id) : getEventWindow();
      data = { ...data, window };
    } else if (name.startsWith("output.")) {
      data = { ...data, output: ura.output.get(data.id) };
    }
  }
  deliverEvent(name, data);
  if (name === "window.close" && hasId) {
    ura_applied_rules.delete(data.id);
    floatingWindows.delete(data.id);
    floatingGeometry.delete(data.id);
  }
}

function registerCommand(scope, name, specOrHandler = {}) {
  const command = String(name);
  const spec =
    typeof specOrHandler === "function"
      ? { handler: specOrHandler }
      : specOrHandler;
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

function registerCommands(scope, bindings) {
  const disposables = [];
  for (const [name, spec] of Object.entries(bindings ?? {}))
    disposables.push(registerCommand(scope, name, spec));
  return {
    dispose() {
      for (const disposable of disposables) disposable.dispose();
    },
  };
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

function validate_chord(chord) {
  if (!raw.validateKeybind(String(chord)))
    throw new Error(`invalid keybind chord: ${chord}`);
}

function registerKeybind(scope, combo, handler, options = {}, sync = true) {
  if (typeof handler !== "function")
    throw new TypeError("keybind requires a handler");
  const chords = Array.isArray(combo) ? combo : [combo];
  if (chords.length === 0)
    throw new TypeError("keybind requires at least one chord");
  for (const chord of chords) validate_chord(chord);
  const parsed_chords = chords.map(parseChord);
  const flags = {
    repeat: !!(options && options.repeat),
    locked: !!(options && options.locked),
    release: !!(options && options.release),
  };
  const id = nextKeybind++;
  const command = `__ura_keybind_${scope}_${id}`;
  const token = Symbol(command);
  commands.set(command, {
    scope,
    token,
    description: "",
    handler,
  });
  const ids = [];
  for (let index = 0; index < parsed_chords.length; index++) {
    const parsed = parsed_chords[index];
    const keybindId = nextKeybind++;
    keybindMap.set(keybindId, {
      scope,
      combo: String(chords[index]),
      description: options?.description ?? "",
      mods: parsed.mods,
      key: parsed.key,
      command,
      repeat: flags.repeat,
      locked: flags.locked,
      release: flags.release,
    });
    ids.push(keybindId);
  }
  if (sync) syncKeybinds();
  return {
    dispose() {
      for (const keybindId of ids) removeKeybind(keybindId, false);
      syncKeybinds();
    },
  };
}

function removeKeybind(id, sync = true) {
  const entry = keybindMap.get(id);
  if (!entry) return;
  keybindMap.delete(id);
  if (![...keybindMap.values()].some((item) => item.command === entry.command))
    unregisterCommand(entry.scope, entry.command);
  if (sync) syncKeybinds();
}

function registerKeybinds(scope, bindings, options = {}) {
  const disposables = [];
  for (const [comboList, handler] of Object.entries(bindings ?? {})) {
    const chords = String(comboList)
      .split(",")
      .map((chord) => chord.trim())
      .filter((chord) => chord.length > 0);
    if (chords.length === 0)
      continue;
    disposables.push(registerKeybind(scope, chords, handler, options, false));
  }
  if (disposables.length > 0) syncKeybinds();
  return {
    dispose() {
      for (const disposable of disposables) disposable.dispose();
    },
  };
}

function registerRule(scope, rule) {
  const list = Array.isArray(rule) ? rule : [rule];
  const ids = [];
  for (const entry of list) {
    const id = nextRule++;
    ids.push(id);
    const normalized = { ...entry };
    if (Array.isArray(normalized.tags))
      normalized.tags = canonical_tags(normalized.tags);
    rules.set(id, { scope, rule: normalized });
  }
  return {
    dispose() {
      for (const id of ids) removeRule(id);
    },
  };
}

function removeRule(id) {
  rules.delete(id);
}

function registerTransition(scope, resolver) {
  if (typeof resolver !== "function")
    throw new TypeError("transition resolver must be a function");
  const token = Symbol("transition");
  transitions.push({ scope, token, resolver });
  return {
    dispose() {
      const index = transitions.findIndex((item) => item.token === token);
      if (index >= 0) transitions.splice(index, 1);
    },
  };
}

function addTimer(scope, ms, fn, repeat) {
  const delay = Number(ms);
  if (!Number.isFinite(delay) || delay < 0) {
    throw new RangeError(
      `timer delay must be a finite non-negative number: ${ms}`
    );
  }
  const interval = repeat ? Math.max(1, delay) : delay;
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
    ? globalThis.setInterval(callback, interval)
    : globalThis.setTimeout(callback, interval);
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

function addDisposeCallback(scope, fn) {
  if (typeof fn !== "function")
    throw new TypeError("onDispose requires a function");
  const entry = { fn };
  let entries = disposeCallbacks.get(scope);
  if (!entries) {
    entries = [];
    disposeCallbacks.set(scope, entries);
  }
  entries.push(entry);
  return {
    dispose() {
      const index = entries.indexOf(entry);
      if (index >= 0) entries.splice(index, 1);
    },
  };
}

function disposeScope(scopeId) {
  const scope = String(scopeId);
  layoutEngine.disposeScope(scope);
  animationEngine.disposeScope(scope);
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
  const callbacks = disposeCallbacks.get(scope) ?? [];
  disposeCallbacks.delete(scope);
  for (const entry of [...callbacks]) {
    try {
      entry.fn();
    } catch (error) {
      raw.log(`dispose failed: ${error && error.stack ? error.stack : error}`);
    }
  }
  for (const [id, entry] of [...listeners]) {
    if (entry.scope === scope) removeListener(id);
  }
  for (const [name, entry] of [...commands]) {
    if (entry.scope === scope)
      unregisterCommand(scope, name, entry.token);
  }
  let keybinds_changed = false;
  for (const [id, entry] of [...keybindMap]) {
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
  for (let i = transitions.length - 1; i >= 0; i--) {
    if (transitions[i].scope === scope) transitions.splice(i, 1);
  }
  for (const [name, stage] of [...idle_stages]) {
    if (stage.scope === scope) {
      idle_stages.delete(name);
      raw.idleRemoveTimeout(name);
    }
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
  const dispose = function () {
    disposeScope(scope);
    removeChildScope(parent, scope);
  };
  // A plugin may return a controller object; pass its methods through on
  // the handle (merged with Disposable) so callers get typed access
  // instead of stringly-typed runCommand calls. Plugins returning
  // nothing (or a Disposable) keep the plain { dispose } handle.
  if (result !== null && typeof result === "object")
    return { ...result, dispose };
  return { dispose };
}

function createExtensionApi(scopeId) {
  const scope = String(scopeId);
  return {
    window: ura.window,
    output: ura.output,
    tag: ura.tag,
    layer: ura.layer,
    input: ura.input,
    cursor: ura.cursor,
    env: ura.env,
    idle: {
      setInhibitor: ura.idle.setInhibitor,
      notifyActivity: ura.idle.notifyActivity,
      isIdle: ura.idle.isIdle,
      addTimeout(name, seconds, onIdle, onResume) {
        return add_idle_timeout(scope, name, seconds, onIdle, onResume);
      },
      removeTimeout(name) {
        remove_idle_timeout(scope, name);
      },
      clearTimeouts() {
        clear_idle_timeouts(scope);
      },
    },
    spawn: ura.spawn,
    shell: ura.shell,
    notify: ura.notify,
    emit: ura.emit,
    quit: ura.quit,
    reload: ura.reload,
    runCommand: ura.runCommand,
    log: ura.log,
    layout: layoutEngine.facade(scope),
    animation: animationEngine.facade(scope),
    on(event, handler, options) {
      const once = !!(options && options.once);
      if (Array.isArray(event)) {
        const disposables = event.map((name) =>
          addListener(scope, name, handler, once)
        );
        return {
          dispose() {
            for (const disposable of disposables) disposable.dispose();
          },
        };
      }
      return addListener(scope, event, handler, once);
    },
    onDispose(fn) {
      return addDisposeCallback(scope, fn);
    },
    registerCommand(name, spec) {
      return registerCommand(scope, name, spec);
    },
    registerCommands(bindings) {
      return registerCommands(scope, bindings);
    },
    keybinds: ura.keybinds,
    registerKeybind(combo, handler, options) {
      return registerKeybind(scope, combo, handler, options);
    },
    registerKeybinds(bindings, options) {
      return registerKeybinds(scope, bindings, options);
    },
    registerRule(rule) {
      return registerRule(scope, rule);
    },
    registerTransition(resolver) {
      return registerTransition(scope, resolver);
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

function invokeCommand(name, args) {
  const entry = commands.get(String(name));
  if (!entry) throw new Error(`unknown command: ${name}`);
  return entry.handler(args);
}

function window_summary(window) {
  return {
    id: window.id,
    app_id: window.app_id,
    title: window.title,
    output: window.output,
    x: window.x,
    y: window.y,
    width: window.width,
    height: window.height,
    focused: window.focused,
    fullscreen: window.fullscreen,
    maximized: window.maximized,
    floating: window.floating,
    tags: window.tags,
    opacity: window.opacity,
    z_index: window.z_index,
    corner_radius: window.corner_radius,
    border_color: window.border_color,
  };
}

function output_summary(output) {
  return {
    id: output.id,
    name: output.name,
    x: output.x,
    y: output.y,
    width: output.width,
    height: output.height,
    usable_x: output.usable_x,
    usable_y: output.usable_y,
    usable_width: output.usable_width,
    usable_height: output.usable_height,
    scale: output.scale,
    focused: output.focused,
    dpms: output.dpms,
    tags: output.tags,
  };
}

function command_window_id(args) {
  let raw;
  if (Array.isArray(args))
    raw = args[0];
  else if (args && typeof args === "object")
    raw = args.id;
  const id = Number(raw);
  return Number.isFinite(id) ? id : null;
}

function command_required_window(name, args) {
  const id = command_window_id(args);
  if (id == null)
    throw new Error(`${name}: missing window id`);
  const window = ura.window.get(id);
  if (!window)
    throw new Error(`${name}: window ${id} not found`);
  return window;
}

function command_target_window(name, args) {
  const id = command_window_id(args);
  const window = id != null ? ura.window.get(id) : ura.window.focused();
  if (!window) {
    throw new Error(
      id != null
        ? `${name}: window ${id} not found`
        : `${name}: no window specified and none focused`
    );
  }
  return window;
}

// Default out-of-the-box commands, registered under the "runtime"
// scope so user scripts can override any of them by name with a
// plain ura.registerCommand() call.
registerCommands("runtime", {
  "window.list": () => ura.window.all().map(window_summary),
  "window.focused": () => {
    const window = ura.window.focused();
    return window ? window_summary(window) : null;
  },
  "window.focus": (args) => {
    const window = command_required_window("window.focus", args);
    window.focus();
    return { ok: true, id: window.id };
  },
  "window.close": (args) => {
    const window = command_target_window("window.close", args);
    window.close();
    return { ok: true, id: window.id };
  },
  "window.toggle_fullscreen": (args) => {
    const window = command_target_window("window.toggle_fullscreen", args);
    const next = !window.fullscreen;
    window.toggleFullscreen();
    return { ok: true, id: window.id, fullscreen: next };
  },
  "window.toggle_floating": (args) => {
    const window = command_target_window("window.toggle_floating", args);
    window.toggleFloating();
    return { ok: true, id: window.id, floating: window.floating };
  },
  "window.set_tags": (args) => {
    let id;
    let tags;
    if (Array.isArray(args)) {
      id = Number(args[0]);
      tags = args.slice(1);
    } else if (args && typeof args === "object") {
      id = Number(args.id);
      tags = args.tags;
    }
    if (!Number.isFinite(id))
      throw new Error("window.set_tags: missing window id");
    if (!Array.isArray(tags) || tags.length === 0)
      throw new Error("window.set_tags: no tags given");
    const window = ura.window.get(id);
    if (!window)
      throw new Error(`window.set_tags: window ${id} not found`);
    const values = tags.map(String);
    window.setTags(values);
    return { ok: true, id: window.id, tags: values };
  },
  "output.list": () => ura.output.all().map(output_summary),
  "output.focused": () => {
    const output = ura.output.focused();
    return output ? output_summary(output) : null;
  },
  "output.set_tags": (args) => {
    const tags = Array.isArray(args) ? args : args?.tags;
    if (!Array.isArray(tags) || tags.length === 0)
      throw new Error("output.set_tags: no tags given");
    const output = ura.output.focused();
    if (!output)
      throw new Error("output.set_tags: no focused output");
    const values = tags.map(String);
    output.setTags(values);
    return { ok: true, tags: values };
  },
  "output.restore_tags": () => {
    const output = ura.output.focused();
    if (!output)
      throw new Error("output.restore_tags: no focused output");
    output.restoreTags();
    return { ok: true };
  },
  "compositor.quit": () => {
    ura.quit();
    return { ok: true };
  },
  "compositor.reload": () => {
    ura.reload();
    return { ok: true };
  },
  "compositor.keybinds": () => ura.keybinds(),
});

function hostOn(events, handler, options) {
  const once = !!(options && options.once);
  if (Array.isArray(events)) {
    const disposables = events.map((name) =>
      addListener("global", name, handler, once)
    );
    return {
      dispose() {
        for (const disposable of disposables) disposable.dispose();
      },
    };
  }
  return addListener("global", events, handler, once);
}

function apply_layout_placements(entries) {
  const payload = [];
  for (const entry of entries) {
    const window = entry.window;
    const rect = entry.rect;
    const to = {
      x: Number(rect.x),
      y: Number(rect.y),
      width: Number(rect.width),
      height: Number(rect.height),
    };
    const opts = entry.animation
      ? entry.animation
      : resolve_transition({ window, to, kind: "geometry" });
    if (opts === undefined || opts === null) {
      payload.push([
        window.id,
        to.x,
        to.y,
        to.width,
        to.height,
        null,
        null,
        null,
      ]);
      continue;
    }
    const value = typeof opts === "object" ? opts : {};
    payload.push([
      window.id,
      to.x,
      to.y,
      to.width,
      to.height,
      Number(value.duration ?? 0),
      easingPayload(value.easing),
      animation_extras(value),
    ]);
  }
  if (payload.length > 0) raw.windowApplyLayoutBatch(payload);
}

const layoutEngine = createLayoutEngine({
  ura,
  on: hostOn,
  emit: (event, data) =>
    deliverEvent(String(event), data === undefined ? null : data),
  registerCommand: (name, spec) => registerCommand("global", name, spec),
  registerKeybind: (combo, handler, options, scope) =>
    registerKeybind(scope ?? "global", combo, handler, options),
  applyLayoutBatch: apply_layout_placements,
});
ura.layout = layoutEngine.api;

const animationEngine = createAnimationEngine({
  ura,
  on: hostOn,
  registerCommand: (name, spec) => registerCommand("global", name, spec),
  registerKeybind: (combo, handler, options, scope) =>
    registerKeybind(scope ?? "global", combo, handler, options),
  registerTransition: (resolver) => registerTransition("global", resolver),
});
ura.animation = animationEngine.api;

globalThis.__ura_create_api = createExtensionApi;
globalThis.__ura_dispose_scope = disposeScope;
globalThis.__ura_dispatch_event = dispatchEvent;
globalThis.__ura_run_command = invokeCommand;

export const window = ura.window;
export const output = ura.output;
export const tag = ura.tag;
export const layer = ura.layer;
export const layout = ura.layout;
export const animation = ura.animation;
export const input = ura.input;
export const cursor = ura.cursor;
export const env = ura.env;
export const idle = ura.idle;
export const spawn = ura.spawn;
export const shell = ura.shell;
export const notify = ura.notify;
export const quit = ura.quit;
export const reload = ura.reload;
export const emit = ura.emit;
export const runCommand = ura.runCommand;
export const log = ura.log;
export const keybinds = ura.keybinds;
export const use = ura.use;
export { createExtensionApi };
export default ura;
