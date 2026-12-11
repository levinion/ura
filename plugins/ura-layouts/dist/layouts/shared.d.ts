import type { LayoutContext, OuterEdges, Rect } from "../types.js";
/**
 * Lazily create and return the named per-instance state slot for a
 * strategy. The slot lives on `ctx.state`, which the orchestrator owns
 * per `layouts()` mount and clears on dispose.
 */
export declare function strategyState<T>(ctx: LayoutContext, name: string, create: () => T): T;
export interface Edges {
    top: number;
    right: number;
    bottom: number;
    left: number;
}
export declare function outerEdges(outer: number | OuterEdges | undefined): Edges;
export declare function areaFor(usable: Rect, outer: number | OuterEdges | undefined): Rect;
/** Per-scope normalized fraction assignments with even rebalancing. */
export declare class FractionStore {
    private scopes;
    private mapFor;
    fractions(key: string, ids: number[]): Map<number, number>;
    /** Transfer fraction between the focused entry and its next neighbor. */
    transfer(key: string, ids: number[], focusedId: number, delta: number, minFraction: number): boolean;
}
