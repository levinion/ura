declare module "ura" {
  export type EasingSpec =
    | "linear"
    | [number, number, number, number]
    | number[]
    | ((t: number) => number);

  export interface Rect {
    x: number;
    y: number;
    width: number;
    height: number;
  }

  export interface AnimationOptions {
    duration?: number;
    easing?: EasingSpec;
    from?: Rect;
    from_opacity?: number;
    opacity?: number;
    rotation?: number;
  }

  export interface Disposable {
    dispose(): void;
  }

  export interface TagInfo {
    namespace: string;
    index: number;
    name: string;
  }

  export interface TagApi {
    parse(value: string): TagInfo | null;
    format(namespace: string, index: number): string;
    all(): string[];
    namespaces(): string[];
    byNamespace(namespace: string): string[];
    windows(tag: string): WindowHandle[];
  }

  export interface WindowData {
    id: number;
    app_id: string;
    title: string;
    output: number;
    x: number;
    y: number;
    width: number;
    height: number;
    focused: boolean;
    fullscreen: boolean;
    maximized: boolean;
    floating: boolean;
    mapped: boolean;
    opacity: number;
    border_color: string;
    z_index: number;
    tags: string[];
  }

  export interface WindowHandle extends Readonly<WindowData> {
    close(): void;
    focus(): void;
    move(x: number, y: number, options?: AnimationOptions): void;
    resize(width: number, height: number, options?: AnimationOptions): void;
    readonly rect: Rect;
    setGeometry(
      x: number,
      y: number,
      width: number,
      height: number,
      options?: AnimationOptions
    ): void;
    setGeometry(rect: Rect, options?: AnimationOptions): void;
    setOpacity(value: number, options?: AnimationOptions): void;
    setZIndex(z: number): void;
    setTags(tags: string[]): void;
    addTag(tag: string): void;
    removeTag(tag: string): void;
    toggleTag(tag: string): void;
    setFloating(flag: boolean): void;
    setFullscreen(flag: boolean): void;
    toggleFloating(): void;
    toggleFullscreen(): void;
    setBorderColor(color: string): void;
    center(options?: AnimationOptions): void;
    beginMove(): void;
    beginResize(): void;
  }

  export interface OutputData {
    id: number;
    name: string;
    x: number;
    y: number;
    width: number;
    height: number;
    usable_x: number;
    usable_y: number;
    usable_width: number;
    usable_height: number;
    scale: number;
    focused: boolean;
    tags: string[];
  }

  export interface OutputHandle extends Readonly<OutputData> {
    readonly usable: Rect;
    select(tags: string[]): void;
    toggleTag(tag: string): void;
    selectPrevious(): void;
    selectNamespace(namespace: string, index?: number): void;
    nextIndex(step?: number): void;
    prevIndex(step?: number): void;
    nextNamespace(): void;
    prevNamespace(): void;
    windows(): WindowHandle[];
  }

  export interface WindowRule {
    app_id?: string | RegExp;
    title?: string | RegExp;
    output?: string | RegExp;
    tags?: string[];
    floating?: boolean;
    fullscreen?: boolean;
    opacity?: number;
    border_color?: string;
  }

  export interface KeybindOptions {
    description?: string;
    repeat?: boolean;
    locked?: boolean;
    release?: boolean;
  }

  export interface KeybindInfo {
    combo: string;
    description: string;
    repeat: boolean;
    locked: boolean;
    release: boolean;
  }

  export interface KeyboardConfig {
    repeat_rate?: number;
    repeat_delay?: number;
    layout?: string;
    variant?: string;
    options?: string;
  }

  export interface PointerConfig {
    accel_speed?: number;
    accel_profile?: "flat" | "adaptive";
    natural_scroll?: boolean;
  }

  export interface TouchpadConfig {
    tap_to_click?: boolean;
    natural_scroll?: boolean;
    disable_while_typing?: boolean;
    accel_speed?: number;
  }

  export interface CursorApi {
    pos(): { x: number; y: number };
    setTheme(name: string, size: number): void;
    setVisible(visible: boolean): void;
    setShape(name: string): void;
  }

  export interface InputApi {
    setKeyboard(config: KeyboardConfig): void;
    setPointer(config: PointerConfig): void;
    setTouchpad(config: TouchpadConfig): void;
  }

  export interface EnvApi {
    get(name: string): string | null;
    set(name: string, value: string): void;
    set(entries: Record<string, string>): void;
    unset(name: string): void;
  }

  export interface IdleApi {
    setInhibitor(enabled: boolean): void;
    notifyActivity(): void;
  }

  export interface CommandSpec {
    description?: string;
    handler: (args: unknown) => unknown;
  }

  export interface TransitionContext {
    window: WindowHandle;
    to: Rect;
    kind: "geometry" | "move" | "resize";
  }

  export interface UraEventMap {
    "window.open": { id: number; pid?: number };
    "window.close": { id: number };
    "window.focus": { id: number };
    "window.unfocus": { id: number };
    "window.pre_activate": { id: number };
    "window.activate": { id: number };
    "window.pre_map": { id: number; initial?: boolean; pid?: number };
    "window.map": { id: number; initial?: boolean; pid?: number };
    "window.pre_unmap": { id: number };
    "window.unmap": { id: number };
    "window.move": { id: number };
    "window.resize": { id: number };
    "window.title": { id: number };
    "window.app_id": { id: number };
    "window.icon": { id: number };
    "window.tags": { id: number; from: string[]; to: string[] };
    "window.floating": { id: number; floating: boolean };
    "window.fullscreen": { id: number; fullscreen: boolean };
    "window.request_fullscreen": {
      id: number;
      requested_fullscreen?: boolean;
      fullscreen?: boolean;
      output_id?: number;
    };
    "window.request_maximize": { id: number; maximized?: boolean };
    "window.request_minimize": { id: number; minimized: boolean };
    "window.drag_start": {
      id: number;
      kind: "move" | "resize";
      x: number;
      y: number;
    };
    "window.drag_end": {
      id: number;
      kind: "move" | "resize";
      x: number;
      y: number;
    };
    "output.add": { id: number };
    "output.resume": { id: number };
    "output.tags": { id: number; from: string[]; to: string[] };
    "output.usable_geometry": { id: number };
    "seat.input_add": { name: string };
    "seat.key": { id: number; state: "pressed" | "released" };
    "seat.mouse_button": { id: number; state: "pressed" | "released" };
    "seat.mouse_axis": { id: number };
    "seat.swipe_begin": { fingers: number };
    "seat.swipe_update": { fingers: number; dx: number; dy: number };
    "seat.swipe_end": { cancelled: boolean };
    "session.lock": null;
    "session.unlock": null;
    "idle.timeout": { name: string; timeout: number };
    "idle.resume": { idle: number };
    "cursor.move": { x: number; y: number; dx: number; dy: number };
    "compositor.notify": { summary: string; body: string };
    "compositor.ready": null;
    "compositor.shutdown": null;
  }

  export interface ListenerOptions {
    once?: boolean;
  }

  export interface UraApi {
    window: {
      all(): WindowHandle[];
      focused(): WindowHandle | null;
      get(id: number): WindowHandle | null;
      atCursor(): WindowHandle | null;
    };
    output: {
      all(): OutputHandle[];
      focused(): OutputHandle | null;
      get(id: number): OutputHandle | null;
    };
    tag: TagApi;
    input: InputApi;
    cursor: CursorApi;
    env: EnvApi;
    idle: IdleApi;
    spawn(argv: string[] | string): void;
    notify(summary: string, body: string): void;
    emit(event: string, data?: unknown): void;
    quit(): void;
    reload(): void;
    runCommand(name: string, args?: unknown): unknown;
    log(...args: unknown[]): void;
    use<Options = undefined, Result extends object | void = void>(
      plugin: (ura: ExtensionAPI, options: Options) => Result,
      options?: Options,
    ): Result extends object ? Omit<Result, "dispose"> & Disposable : Disposable;
  }

  export interface ExtensionAPI extends UraApi {
    on<K extends keyof UraEventMap>(
      event: K,
      handler: (data: UraEventMap[K], event: K) => void,
      options?: ListenerOptions
    ): Disposable;
    on(
      event: string,
      handler: (data: unknown, event: string) => void,
      options?: ListenerOptions
    ): Disposable;
    on<K extends keyof UraEventMap>(
      events: readonly K[],
      handler: (data: UraEventMap[K], event: K) => void,
      options?: ListenerOptions
    ): Disposable;
    on(
      events: readonly string[],
      handler: (data: unknown, event: string) => void,
      options?: ListenerOptions
    ): Disposable;
    onDispose(fn: () => void): Disposable;
    registerCommand(name: string, spec: CommandSpec): Disposable;
    registerKeybind(
      combo: string | string[],
      handler: (args: unknown) => unknown,
      options?: KeybindOptions
    ): Disposable;
    keybinds(): KeybindInfo[];
    registerRule(rule: WindowRule): Disposable;
    registerTransition(
      resolver: (ctx: TransitionContext) => AnimationOptions | null | undefined
    ): Disposable;
    timer: {
      after(ms: number, fn: () => void): Disposable;
      every(ms: number, fn: () => void): Disposable;
    };
    dispose(): void;
  }

  export function createExtensionApi(scopeId: string | number): ExtensionAPI;

  export const window: UraApi["window"];
  export const output: UraApi["output"];
  export const tag: UraApi["tag"];
  export const input: UraApi["input"];
  export const cursor: UraApi["cursor"];
  export const env: UraApi["env"];
  export const idle: UraApi["idle"];
  export const spawn: UraApi["spawn"];
  export const notify: UraApi["notify"];
  export const quit: UraApi["quit"];
  export const reload: UraApi["reload"];
  export const emit: UraApi["emit"];
  export const runCommand: UraApi["runCommand"];
  export const log: UraApi["log"];
  export const keybinds: UraApi["keybinds"];
  export const use: UraApi["use"];

  const ura: UraApi;
  export default ura;
}
