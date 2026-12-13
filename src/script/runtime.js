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

function snapshot() {
  return JSON.parse(raw.snapshot());
}

function windowFrom(data) {
  return new WindowHandle(data);
}

function outputFrom(data) {
  return new OutputHandle(data);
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

function easingJson(easing) {
  return JSON.stringify(easingPayload(easing));
}

function animation_extras(options) {
  return JSON.stringify({
    from: rect_payload(options.from),
    from_opacity: finite_or_null(options.from_opacity),
    opacity: finite_or_null(options.opacity),
    rotation: finite_or_null(options.rotation),
  });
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
  const data = snapshot();
  const tags = [];
  for (const output of data.outputs)
    for (const tag of output.tags) tags.push(tag);
  for (const window of data.windows) {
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
    return snapshot()
      .windows.filter((window) => window.mapped && window.tags.includes(wanted))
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
    return this._data.floating;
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
      easingJson(value.easing),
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
      easingJson(value.easing),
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
      easingJson(value.easing),
      animation_extras(value)
    );
  }
  setRotation(degrees, opts = {}) {
    raw.windowSetRotation(
      this.id,
      Number(degrees),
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
    raw.windowSetFloating(this.id, Boolean(flag));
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
    return snapshot()
      .windows.filter(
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
    atCursor() {
      const data = snapshot();
      const px = data.cursor_x ?? 0;
      const py = data.cursor_y ?? 0;
      let best = null;
      for (const item of data.windows) {
        if (!item.mapped) continue;
        if (
          px < item.x || px >= item.x + item.width
          || py < item.y || py >= item.y + item.height
        )
          continue;
        if (!best || item.z_index > best.z_index) best = item;
      }
      return best ? windowFrom(best) : null;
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
    byName(name) {
      const found = snapshot().outputs.find(
        (item) => item.name === String(name)
      );
      return found ? outputFrom(found) : null;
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
  },
  cursor: {
    pos() {
      const data = snapshot();
      return { x: data.cursor_x ?? 0, y: data.cursor_y ?? 0 };
    },
    setTheme(name, size) {
      raw.cursorSetTheme(String(name), Number(size ?? 24));
    },
    setVisible(visible) {
      raw.cursorSetVisible(Boolean(visible));
    },
    isVisible() {
      return snapshot().cursor_visible ?? true;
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
      return Boolean(snapshot().idle);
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
    return invokeCommand(String(name), JSON.stringify(args ?? {}));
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
    JSON.stringify(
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

function rule_has_string_patterns(rule) {
  return (
    typeof rule.app_id !== "object"
    && typeof rule.title !== "object"
    && typeof rule.output !== "object"
  );
}

// The native (C++) side applies string-pattern rules synchronously at
// window.open, so state fields (tags/floating/fullscreen) are already in
// effect before window.map -- layout engines must be able to rely on
// that. JS-only fields (opacity/border_color/geometry/z_index/focus)
// are stripped from the native copy and applied in the realm instead.
function native_rule_copy(rule) {
  if (!rule_has_string_patterns(rule))
    return null;
  // Pure-JS rules (only opacity/border/geometry/z_index/focus) must not
  // push no-op entries into the native table.
  if (
    rule.tags === undefined && rule.floating === undefined
    && rule.fullscreen === undefined
  )
    return null;
  const copy = { ...rule };
  delete copy.opacity;
  delete copy.border_color;
  delete copy.width;
  delete copy.height;
  delete copy.center;
  delete copy.z_index;
  delete copy.focus;
  return copy;
}

function rule_dimension(value, usable) {
  const size = Number(value);
  if (!Number.isFinite(size) || size <= 0)
    return null;
  // Convention: values in (0, 1] are fractions of the usable dimension,
  // values > 1 are pixels.
  return Math.round(size <= 1 ? usable * size : size);
}

function apply_rule(ura, window, rule, mode = "full") {
  if (!rule_matches(rule.app_id, window.app_id)) return;
  if (!rule_matches(rule.title, window.title)) return;
  const output = ura.output.get(window.output);
  if (!rule_matches(rule.output, output ? output.name : "")) return;
  if (mode === "full") {
    if (Array.isArray(rule.tags))
      window.setTags(rule.tags);
    if (rule.floating !== undefined) window.setFloating(!!rule.floating);
    if (rule.fullscreen !== undefined) window.setFullscreen(!!rule.fullscreen);
  }
  if (mode === "full" || mode === "js") {
    if (rule.opacity !== undefined) window.setOpacity(Number(rule.opacity));
    if (rule.border_color !== undefined)
      window.setBorderColor(String(rule.border_color));
  }
  if (
    rule.width !== undefined || rule.height !== undefined || rule.center
  ) {
    const output = ura.output.get(window.output) ?? ura.output.focused();
    let x = window.x;
    let y = window.y;
    let width = window.width;
    let height = window.height;
    if (output) {
      const resolved_width = rule.width !== undefined
        ? rule_dimension(rule.width, output.usable_width)
        : null;
      const resolved_height = rule.height !== undefined
        ? rule_dimension(rule.height, output.usable_height)
        : null;
      if (resolved_width !== null) width = resolved_width;
      if (resolved_height !== null) height = resolved_height;
      if (rule.center) {
        x = Math.round(output.usable_x + (output.usable_width - width) / 2);
        y = Math.round(output.usable_y + (output.usable_height - height) / 2);
      }
      x = Math.min(
        Math.max(x, output.usable_x),
        Math.max(output.usable_x, output.usable_x + output.usable_width - width)
      );
      y = Math.min(
        Math.max(y, output.usable_y),
        Math.max(output.usable_y, output.usable_y + output.usable_height - height)
      );
    }
    window.setGeometry({ x, y, width, height });
  }
  // z_index is re-asserted in every mode: mapping a window resets its
  // scene ZOrder to Normal, which would drop a pre_map-only value.
  if (rule.z_index !== undefined) window.setZIndex(Number(rule.z_index));
  if (mode !== "geometry" && rule.focus === true) window.focus();
}

const ura_applied_rules = new Set();

function apply_rules_for_window(ura, window, geometryOnly = false) {
  if (!geometryOnly) {
    if (ura_applied_rules.has(window.id)) return;
    ura_applied_rules.add(window.id);
  }
  for (const { rule } of rules.values()) {
    const mode = geometryOnly
      ? "geometry"
      : rule_has_string_patterns(rule) ? "js" : "full";
    apply_rule(ura, window, rule, mode);
  }
}

function syncRules() {
  // String-pattern rules also reach the compositor (stripped to the
  // native fields) so state fields apply synchronously at window.open;
  // RegExp-pattern rules stay realm-only, evaluated on window.pre_map
  // ahead of user handlers, so RegExp support never needs a C++ engine.
  const native = [];
  for (const { rule } of rules.values()) {
    const native_rule = native_rule_copy(rule);
    if (native_rule)
      native.push(native_rule);
  }
  raw.replaceRules(JSON.stringify(native));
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

function dispatchEvent(event, dataJson) {
  const name = String(event);
  let data = JSON.parse(dataJson);
  // Rules (including RegExp ones) run before user window.pre_map handlers so
  // handlers observe the final tags, floating, opacity, and border color.
  if (name === "window.pre_map" && data && typeof data === "object") {
    const window = windowFrom(snapshot().windows.find((w) => w.id === data.id));
    if (window) apply_rules_for_window(ura, window);
  }
  if (
    name === "window.map" && data && typeof data === "object"
    && data.initial !== false
  ) {
    // Clients may override pre_map geometry with their initial commit
    // size, and mapping resets the scene ZOrder; re-assert rule
    // geometry and z_index once the window is mapped.
    const window = windowFrom(snapshot().windows.find((w) => w.id === data.id));
    if (window) apply_rules_for_window(ura, window, true);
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
  if (data && typeof data === "object" && typeof data.id === "number") {
    if (name.startsWith("window."))
      data = { ...data, window: ura.window.get(data.id) };
    else if (name.startsWith("output."))
      data = { ...data, output: ura.output.get(data.id) };
  }
  deliverEvent(name, data);
  if (name === "window.close" && data && typeof data.id === "number")
    ura_applied_rules.delete(data.id);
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

function registerKeybind(scope, combo, handler, options = {}) {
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
  raw.registerCommand(command);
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
  syncKeybinds();
  return {
    dispose() {
      for (const keybindId of ids) removeKeybind(keybindId, false);
      syncKeybinds();
      if (![...keybindMap.values()].some((entry) => entry.command === command))
        unregisterCommand(scope, command, token);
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
    disposables.push(registerKeybind(scope, chords, handler, options));
  }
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
  syncRules();
  return {
    dispose() {
      for (const id of ids) removeRule(id);
    },
  };
}

function removeRule(id) {
  if (rules.delete(id)) syncRules();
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
    notify: ura.notify,
    emit: ura.emit,
    quit: ura.quit,
    reload: ura.reload,
    runCommand: ura.runCommand,
    log: ura.log,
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
export const tag = ura.tag;
export const layer = ura.layer;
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
