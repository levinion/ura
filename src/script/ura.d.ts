declare module "ura" {
  export interface AnimationOptions {
    duration?: number;
    easing?: string;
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
    z_index: number;
    tags: string[];
    userdata: unknown;
  }

  export interface WindowHandle extends Readonly<WindowData> {
    close(): void;
    focus(): void;
    move(x: number, y: number, options?: AnimationOptions): void;
    resize(width: number, height: number, options?: AnimationOptions): void;
    setOpacity(value: number, options?: AnimationOptions): void;
    setTags(tags: string[]): void;
    setFloating(flag: boolean): void;
    setFullscreen(flag: boolean): void;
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
    select(tags: string[]): void;
  }

  export interface WindowRule {
    app_id?: string;
    title?: string;
    output?: string;
    tags?: string[];
    floating?: boolean;
    fullscreen?: boolean;
  }

  export interface CommandSpec {
    description?: string;
    handler: (args: unknown) => unknown;
  }

  export interface KeybindHandle {
    id: number;
    dispose(): void;
  }

  export interface RuleHandle {
    id: number;
    dispose(): void;
  }

  export interface TimerHandle {
    id: number;
    cancel(): void;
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
    "window.request_fullscreen": {
      id: number;
      requested_fullscreen?: boolean;
      fullscreen?: boolean;
      output_id?: number;
    };
    "window.request_maximize": { id: number };
    "output.add": { id: number };
    "output.resume": { id: number };
    "output.tags": { id: number; from: string[]; to: string[] };
    "output.usable_geometry": { id: number };
    "seat.input_add": { name: string };
    "seat.key": { id: number; state: "pressed" | "released" };
    "seat.mouse_button": { id: number; state: "pressed" | "released" };
    "seat.mouse_axis": { id: number };
    "session.lock": null;
    "session.unlock": null;
    "idle.timeout": { name: string; timeout: number };
    "idle.resume": { idle: number };
    "cursor.move": { x: number; y: number; dx: number; dy: number };
    "compositor.notify": { summary: string; body: string };
  }

  export interface ExtensionAPI {
    on<K extends keyof UraEventMap>(
      event: K,
      handler: (data: UraEventMap[K]) => void
    ): number;
    on(event: string, handler: (data: unknown) => void): number;
    once<K extends keyof UraEventMap>(
      event: K,
      handler: (data: UraEventMap[K]) => void
    ): number;
    once(event: string, handler: (data: unknown) => void): number;
    off(id: number): boolean;
    registerCommand(name: string, spec: CommandSpec): string;
    registerKeybind(
      mods: string,
      key: string,
      handler: (args: unknown) => unknown
    ): KeybindHandle;
    registerRule(rule: WindowRule): RuleHandle;
    timer: {
      after(ms: number, fn: () => void): TimerHandle;
      every(ms: number, fn: () => void): TimerHandle;
    };
    dispose(): void;
  }

  export interface UraApi {
    window: {
      all(): WindowHandle[];
      focused(): WindowHandle | null;
      get(id: number): WindowHandle | null;
    };
    output: {
      all(): OutputHandle[];
      focused(): OutputHandle | null;
      get(id: number): OutputHandle | null;
    };
    spawn(argv: string[] | string): void;
    notify(summary: string, body: string): void;
    quit(): void;
    log(...args: unknown[]): void;
  }

  export function createExtensionApi(scopeId: string | number): ExtensionAPI;

  export const window: UraApi["window"];
  export const output: UraApi["output"];
  export const spawn: UraApi["spawn"];
  export const notify: UraApi["notify"];
  export const quit: UraApi["quit"];
  export const log: UraApi["log"];

  const ura: UraApi;
  export default ura;
}
