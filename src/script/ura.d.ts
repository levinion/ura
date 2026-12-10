declare module "ura" {
  export type EasingSpec =
    | "linear"
    | [number, number, number, number]
    | number[]
    | ((t: number) => number);

  export interface AnimationOptions {
    duration?: number;
    easing?: EasingSpec;
  }

  export interface Disposable {
    dispose(): void;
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
  }

  export interface WindowHandle extends Readonly<WindowData> {
    close(): void;
    focus(): void;
    move(x: number, y: number, options?: AnimationOptions): void;
    resize(width: number, height: number, options?: AnimationOptions): void;
    setGeometry(
      x: number,
      y: number,
      width: number,
      height: number,
      options?: AnimationOptions
    ): void;
    setOpacity(value: number, options?: AnimationOptions): void;
    setZIndex(z: number): void;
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
    reload(): void;
    runCommand(name: string, args?: unknown): unknown;
    log(...args: unknown[]): void;
    use<Options = undefined>(
      plugin: (ura: ExtensionAPI, options: Options) => void | Disposable,
      options?: Options
    ): Disposable;
  }

  export interface ExtensionAPI extends UraApi {
    on<K extends keyof UraEventMap>(
      event: K,
      handler: (data: UraEventMap[K]) => void
    ): Disposable;
    on(event: string, handler: (data: unknown) => void): Disposable;
    once<K extends keyof UraEventMap>(
      event: K,
      handler: (data: UraEventMap[K]) => void
    ): Disposable;
    once(event: string, handler: (data: unknown) => void): Disposable;
    registerCommand(name: string, spec: CommandSpec): Disposable;
    registerKeybind(
      combo: string | string[],
      handler: (args: unknown) => unknown
    ): Disposable;
    registerRule(rule: WindowRule): Disposable;
    timer: {
      after(ms: number, fn: () => void): Disposable;
      every(ms: number, fn: () => void): Disposable;
    };
    dispose(): void;
  }

  export function createExtensionApi(scopeId: string | number): ExtensionAPI;

  export const window: UraApi["window"];
  export const output: UraApi["output"];
  export const spawn: UraApi["spawn"];
  export const notify: UraApi["notify"];
  export const quit: UraApi["quit"];
  export const reload: UraApi["reload"];
  export const runCommand: UraApi["runCommand"];
  export const log: UraApi["log"];
  export const use: UraApi["use"];

  const ura: UraApi;
  export default ura;
}

declare module "ura/animations" {
  import type {
    AnimationOptions,
    Disposable,
    EasingSpec,
    ExtensionAPI,
  } from "ura";

  export type BezierEasing = [number, number, number, number];

  export interface SpringOptions {
    stiffness?: number;
    damping?: number;
  }

  export interface Easings {
    readonly linear: "linear";
    readonly easeInQuad: BezierEasing;
    readonly easeOutQuad: BezierEasing;
    readonly easeInOutQuad: BezierEasing;
    readonly easeInCubic: BezierEasing;
    readonly easeOutCubic: BezierEasing;
    readonly easeInOutCubic: BezierEasing;
    readonly easeOutExpo: BezierEasing;
    readonly easeInOutSine: BezierEasing;
    cubicBezier(
      x1: number,
      y1: number,
      x2: number,
      y2: number
    ): BezierEasing;
    spring(options?: SpringOptions): (t: number) => number;
  }

  export const easings: Easings;

  export interface AnimationsOptions extends AnimationOptions {
    open?: boolean;
    close?: boolean;
    easing?: EasingSpec;
  }

  export default function animations(
    ura: ExtensionAPI,
    options?: AnimationsOptions
  ): void | Disposable;
}

declare module "ura/layouts" {
  import type {
    AnimationOptions,
    Disposable,
    ExtensionAPI,
  } from "ura";

  export interface OuterEdges {
    top?: number;
    right?: number;
    bottom?: number;
    left?: number;
  }

  export interface TilingOptions {
    inner?: number;
    outer?: number | OuterEdges;
    animation?: AnimationOptions;
  }

  export interface MonocleOptions {
    animation?: AnimationOptions;
  }

  export function tiling(
    ura: ExtensionAPI,
    options?: TilingOptions
  ): void | Disposable;
  export function monocle(
    ura: ExtensionAPI,
    options?: MonocleOptions
  ): void | Disposable;
  export function floating(ura: ExtensionAPI): void | Disposable;
  export default tiling;
}
