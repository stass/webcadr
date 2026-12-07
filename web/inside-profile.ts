// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// The Inside view's decayed counts (docs/inside-view.md 4.2), with no DOM
// and no core calls: one weight per control-store word and one for the
// PROM, from the micro-PC sampled at each chunk's BUDGET stop; one weight
// per Lisp function, and the missed weight, from each slice's tail call.
// Each sample adds 1. Weights decay by the machine's running time (host
// time inside slices), so a hold does not fade them and an unwatched
// stretch does: decay() multiplies every weight by one half to the power of
// the running time since the last decay over the half-life.

import { typeName, type FunctionReading } from "./inside-record.ts";

/* Control-store words; a micro-PC with this bit set is fetched from the PROM (lm_micro_pc). */
export const MICRO_WORDS = 16_384;
const PROM_BIT = 0x4000;
/* Provisional, set by eye on the page (docs/inside-view.md 4.2). */
export const HALF_LIFE_MS = 4_000;
/*
 * The most functions kept, the lightest dropped first; the share under
 * which one is dropped; and the weight under which one is dropped whatever
 * its share, so a long unwatched run empties the profile instead of keeping
 * its old shares at vanishing weights.
 */
export const FUNCTIONS_MAX = 4_096;
const DROP_SHARE = 1 / 1_000;
const DROP_WEIGHT = 1 / 1_000;

/*
 * One function's row as the page shows it: name null when absent, or when
 * not resident and the names table, if any, has none for the address.
 */
export interface FunctionRow {
  address: number;
  kind: string;
  name: string | null;
  weight: number;
}

/*
 * A function's address keys its weight; its kind, the name kept from its
 * samples, whether a sample found its name not resident, and its weight at
 * each macro PC a sample read, for the listing's bars.
 */
interface FunctionEntry {
  weight: number;
  kind: number;
  name: string | null;
  paged: boolean;
  pcs: Map<number, number>;
}

/* Names for the FEFs and the areas whose names the reading finds paged out (web/function-names.ts). */
export interface NameTable {
  find(address: number): string | null;
  area(number: number): string | null;
}

export class InsideProfile {
  /* Slices whose tail call sampled (a function or a miss) since this machine started. */
  samples = 0;
  missed = 0;
  prom = 0;
  readonly micro = new Float64Array(MICRO_WORDS);
  /* The address of the function of the latest sample, null after a miss or a run that was not sampled. */
  private nowAddress: number | null = null;
  /* The macro PC of the latest sample, null after a miss or when it read none. */
  private nowPc: number | null = null;
  private readonly functions = new Map<number, FunctionEntry>();
  private pendingMs = 0;
  /* Set once the worker has the release band's table; a row whose name is not resident is named from it. */
  names: NameTable | null = null;

  /* Running time passed: a slice of ms host time. */
  ran(ms: number): void {
    if (Number.isFinite(ms) && ms > 0) this.pendingMs += ms;
  }

  /* lm_micro_pc's answer at a chunk's BUDGET stop; -1 (no machine) adds nothing. */
  microSample(upc: number): void {
    if (upc < 0) return;
    if (upc & PROM_BIT) this.prom += 1;
    else this.micro[upc % MICRO_WORDS] += 1;
  }

  /*
   * A tail call that reached a boundary: the Function part read there, or
   * null when it was absent, which counts as missed. A name read replaces
   * the name kept for the address; a reading with no name keeps it, and
   * one whose name is not resident, or a list name with an element shown as
   * "...", marks the address for the names table, whose name then wins.
   */
  functionSample(reading: FunctionReading | null): void {
    this.samples += 1;
    if (reading === null) return this.miss();
    const read = reading.name.status === "text" ? reading.name.text : null;
    const entry = this.functions.get(reading.address) ?? this.admit(reading.address);
    entry.weight += 1;
    if (reading.pc !== null) entry.pcs.set(reading.pc, (entry.pcs.get(reading.pc) ?? 0) + 1);
    entry.kind = reading.kind;
    if (read !== null) entry.name = read;
    /* A list name read with an element it could not give ("..."), such as a paged-out symbol, is partial too. */
    entry.paged ||= reading.name.status === "not resident" || (read?.includes("...") ?? false);
    this.nowAddress = reading.address;
    this.nowPc = reading.pc;
  }

  /* A flip: a collection can move a function, so every kept name goes. */
  flipped(): void {
    for (const entry of this.functions.values()) {
      entry.name = null;
      entry.paged = false;
    }
  }

  /* A tail call that worked past its steps without reaching a boundary. */
  missedSample(): void {
    this.samples += 1;
    this.miss();
  }

  /* Applies the decay for the running time since the last, then drops the functions under their share. */
  decay(): void {
    const factor = 0.5 ** (this.pendingMs / HALF_LIFE_MS);
    this.pendingMs = 0;
    if (factor === 1) return;
    for (let n = 0; n < MICRO_WORDS; n++) this.micro[n]! *= factor;
    this.prom *= factor;
    this.missed *= factor;
    let sum = this.missed;
    for (const entry of this.functions.values()) {
      sum += (entry.weight *= factor);
      for (const [pc, weight] of entry.pcs) {
        if (weight * factor < DROP_WEIGHT) entry.pcs.delete(pc);
        else entry.pcs.set(pc, weight * factor);
      }
    }
    const floor = Math.max(sum * DROP_SHARE, DROP_WEIGHT);
    for (const [address, entry] of this.functions) if (entry.weight < floor) this.functions.delete(address);
  }

  /* The weight at each macro PC of the function at `address`, empty when it has none. */
  pcWeights(address: number): ReadonlyMap<number, number> {
    return this.functions.get(address)?.pcs ?? new Map();
  }

  /* The weight of the function at `address`, its samples with no macro PC and its dropped PC weights included; 0 when it has none. */
  weightOf(address: number): number {
    return this.functions.get(address)?.weight ?? 0;
  }

  /* The latest sample's function and macro PC, null after a miss or a run that was not sampled. */
  get nowAt(): { address: number; pc: number | null } | null {
    return this.nowAddress === null ? null : { address: this.nowAddress, pc: this.nowPc };
  }

  /* The machine ran without samples: the latest sample no longer says where it stands. The weights stay. */
  unsampled(): void {
    this.nowAddress = null;
    this.nowPc = null;
  }

  /* The heaviest n functions, heaviest first. */
  top(n: number): FunctionRow[] {
    return [...this.functions].sort((a, b) => b[1].weight - a[1].weight).slice(0, n).map(([address, e]) => this.row(address, e));
  }

  /* The heaviest function of the kind (as `typeName` says it), whatever its rank in the table; null when there is none. */
  heaviestOfKind(kind: string): FunctionRow | null {
    let best: [number, FunctionEntry] | null = null;
    for (const item of this.functions)
      if (typeName(item[1].kind) === kind && (best === null || item[1].weight > best[1].weight)) best = item;
    return best === null ? null : this.row(best[0], best[1]);
  }

  /* The function of the latest sample with its weight now, null after a miss, a run that was not sampled, or once it is dropped. */
  get now(): FunctionRow | null {
    const entry = this.nowAddress === null ? undefined : this.functions.get(this.nowAddress);
    return entry === undefined ? null : this.row(this.nowAddress!, entry);
  }

  /* The sum of the Lisp profile's weights, the missed weight included: what a function's share is a share of. */
  get weight(): number {
    let sum = this.missed;
    for (const entry of this.functions.values()) sum += entry.weight;
    return sum;
  }

  get functionCount(): number {
    return this.functions.size;
  }

  /* The micro map's weights for a message, as the 32-bit floats it carries. */
  microWeights(): Float32Array<ArrayBuffer> {
    const weights = new Float32Array(MICRO_WORDS);
    weights.set(this.micro);
    return weights;
  }

  private miss(): void {
    this.missed += 1;
    this.nowAddress = null;
    this.nowPc = null;
  }

  /* A new entry, after dropping the lightest when the map is full. */
  private admit(address: number): FunctionEntry {
    if (this.functions.size >= FUNCTIONS_MAX) {
      let lightest: number | undefined;
      let least = Infinity;
      for (const [a, e] of this.functions) if (e.weight < least) [lightest, least] = [a, e.weight];
      this.functions.delete(lightest!);
    }
    const entry: FunctionEntry = { weight: 0, kind: 0, name: null, paged: false, pcs: new Map() };
    this.functions.set(address, entry);
    return entry;
  }

  private row(address: number, entry: FunctionEntry): FunctionRow {
    const name = (entry.paged ? this.names?.find(address) : null) ?? entry.name;
    return { address, kind: typeName(entry.kind), name, weight: entry.weight };
  }
}
