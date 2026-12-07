// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// The worker's side of the Inside view (docs/inside-view.md 3.2, 4): the
// sampler the run loop (web/machine.ts) calls while the page watches. It
// reads the core only through lm_micro_pc and lm_observe, which change
// nothing in the machine; keeps the decayed counts (web/inside-profile.ts)
// and the latest valid counter reading; and posts one inside message every
// 250 ms, or every second when the watch is slow. With a null watch the run
// loop calls none of it but sliceEnded, which only adds running time. On
// the release disk the first watch also starts fetching the function-name
// table (web/function-names.ts), which names the functions whose names the
// reading finds paged out.

import type { CoreExports } from "./core.ts";
import { InsideProfile, type NameTable } from "./inside-profile.ts";
import { COUNT_WORDS, decodeSnapshot, InsideRecordError, Part, type Snapshot } from "./inside-record.ts";
import type { Sampler, TailStatus } from "./machine.ts";
import { INSIDE_ROWS_MAX, INSIDE_ROWS_RAIL, type InsideMessage, type Watch } from "./protocol.ts";

export const MESSAGE_MS = 250;
export const SLOW_MESSAGE_MS = 1_000;

/* The record's room: its head and the Function and Counts sections (include/lm/observe.h), with spare. */
const RECORD_CAPACITY = 512;

/*
 * The counter block's words A 146 to A 214 by the names the note gives
 * (profiles/100/evidence/machine-observe.md, Counters); a word it does not
 * name is called by its A-memory address in octal. Not every word is a
 * counter: 170, 171, 204 and 210 are settings and pointers, which a rate
 * means nothing for.
 */
const COUNTER_NAMES: ReadonlyMap<number, string> = new Map([
  [0o146, "%COUNT-FIRST-LEVEL-MAP-RELOADS"], [0o147, "%COUNT-SECOND-LEVEL-MAP-RELOADS"],
  [0o150, "%COUNT-PDL-BUFFER-READ-FAULTS"], [0o151, "%COUNT-PDL-BUFFER-WRITE-FAULTS"],
  [0o152, "%COUNT-PDL-BUFFER-MEMORY-FAULTS"], [0o153, "%COUNT-DISK-PAGE-READS"], [0o154, "%COUNT-DISK-PAGE-WRITES"],
  [0o156, "%COUNT-FRESH-PAGES"], [0o157, "%COUNT-AGED-PAGES"], [0o160, "%COUNT-AGE-FLUSHED-PAGES"],
  [0o166, "%COUNT-CONS-WORK"], [0o167, "%COUNT-SCAVENGER-WORK"], [0o170, "%TV-CLOCK-RATE"], [0o171, "%AGING-DEPTH"],
  [0o173, "%COUNT-FINDCORE-STEPS"],
  [0o174, "%COUNT-FINDCORE-EMERGENCIES"], [0o176, "%COUNT-DISK-PAGE-READ-OPERATIONS"],
  [0o177, "%COUNT-DISK-PAGE-WRITE-OPERATIONS"], [0o204, "%DISK-ERROR-LOG-POINTER"], [0o205, "%DISK-WAIT-TIME"],
  [0o210, "%LOWEST-DIRECT-VIRTUAL-ADDRESS"],
]);
export const COUNTER_LABELS: readonly string[] = Object.freeze(Array.from({ length: COUNT_WORDS },
  (_, n) => COUNTER_NAMES.get(0o146 + n) ?? `A ${(0o146 + n).toString(8)}`));

export type InsideCore = Pick<CoreExports, "memory" | "lm_alloc" | "lm_micro_pc" | "lm_observe">;

export class InsideSampler implements Sampler {
  readonly profile = new InsideProfile();
  private readonly core: InsideCore;
  private readonly now: () => number;
  private readonly post: (message: InsideMessage) => void;
  private readonly notice: (text: string) => void;
  private watch: Watch | null = null;
  private lastPost = -Infinity;
  private counts: { values: Uint32Array; at: number } | null = null;
  /* The record's buffer in the core's memory, made at the first reading. */
  private out = 0;
  private refused = false;
  /* Fetches and checks the release band's names table; undefined for another disk, and once called. */
  private names: (() => Promise<NameTable>) | undefined;

  constructor(core: InsideCore, now: () => number, post: (message: InsideMessage) => void, notice: (text: string) => void,
    names?: () => Promise<NameTable>) {
    this.core = core;
    this.now = now;
    this.post = post;
    this.notice = notice;
    this.names = names;
  }

  get watching(): boolean {
    return this.watch !== null;
  }

  /*
   * The page's watch. One that is not null is answered with a message at
   * once, read where the machine stands, so a view opened on a held machine
   * is filled and the first message after a null watch carries the count
   * the last one before it did. The first starts fetching the names table;
   * a table that fails to load or to pass its checks is said once and not used.
   */
  setWatch(watch: Watch | null): void {
    this.watch = watch;
    if (watch === null) return;
    const names = this.names;
    this.names = undefined;
    names?.().then((table) => { this.profile.names = table; },
      (error: unknown) => this.notice(`the function-name table is not used: ${error instanceof Error ? error.message : String(error)}`));
    this.postMessage();
  }

  /* A chunk's BUDGET stop: one sample of the micro-PC of the next step. */
  chunkEnded(): void {
    this.profile.microSample(this.core.lm_micro_pc());
  }

  /* The slice's tail call ended: at a boundary, one function sample; past its steps, a miss. */
  tailEnded(status: TailStatus): void {
    if (status === "boundary") this.profile.functionSample(this.read(Part.FUNCTION)?.function ?? null);
    else this.profile.missedSample();
  }

  /* A slice of ms host time ran; a message falls due while watched. */
  sliceEnded(ms: number): void {
    this.profile.ran(ms);
    const watch = this.watch;
    if (watch !== null && this.now() - this.lastPost >= (watch.slow ? SLOW_MESSAGE_MS : MESSAGE_MS)) this.postMessage();
  }

  private postMessage(): void {
    const at = this.now();
    const values = this.read(Part.COUNTS)?.counts ?? null;
    if (values !== null) this.counts = { values, at };
    const profile = this.profile;
    profile.decay();
    const micro = profile.microWeights();
    const counts = this.counts === null ? [] : Array.from(this.counts.values, (value, n) => ({ name: COUNTER_LABELS[n]!, value }));
    this.post({
      type: "inside", at, samples: profile.samples, weight: profile.weight, missed: profile.missed, micro, prom: profile.prom,
      now: profile.now, functions: profile.top(this.watch?.tab === "lisp" ? INSIDE_ROWS_MAX : INSIDE_ROWS_RAIL),
      counts, countsAt: this.counts?.at ?? null,
      /* The Collector part is not read, so its state is unknown (docs/inside-view.md 3.5, 11). */
      collector: { state: "unknown", progress: null, flipped: false, consed: 0 },
    });
    this.lastPost = at;
  }

  /* The snapshot of `parts` where the machine stands, or null when the core refuses it or the record is malformed (said once). */
  private read(parts: number): Snapshot | null {
    if (this.out === 0) this.out = this.core.lm_alloc(RECORD_CAPACITY) >>> 0;
    const length = this.out === 0 ? 0 : this.core.lm_observe(parts, 0, this.out, RECORD_CAPACITY) >>> 0;
    try {
      if (length === 0) throw new InsideRecordError("the core refused the reading");
      return decodeSnapshot(new Uint8Array(this.core.memory.buffer, this.out, Math.min(length, RECORD_CAPACITY)).slice());
    } catch (error) {
      if (!(error instanceof InsideRecordError)) throw error;
      if (!this.refused) this.notice(`the Inside view's reading is refused: ${error.message}`);
      this.refused = true;
      return null;
    }
  }
}
