// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// The worker's side of the Inside view (docs/inside-view.md 3.2, 4): the
// sampler the run loop (web/machine.ts) calls while the page watches. It
// reads the core only through lm_micro_pc and lm_observe, which change
// nothing in the machine; keeps the decayed counts (web/inside-profile.ts)
// and the latest valid reading of each part; and posts one inside message
// every 250 ms, or every second when the watch is slow. A message's parts are
// read once, where it falls due: the Function, Counts and Collector parts
// (and the macro machine's registers while the Registers tab is open) at the
// slice's tail call when that reaches a boundary, the processor's registers at
// a chunk's BUDGET stop while the Registers tab is open. While the Lisp tab is
// open the Listing part is read too, of the function the watch selects or else
// the heaviest FEF, and its lines carry the weights of the samples at their PCs. A part that is absent
// carries over its latest valid reading, with the time it was read. With a
// null watch the run loop calls none of it but sliceEnded, which adds
// running time and drops the latest sample, no longer where the machine
// stands. On the release disk the first watch also starts fetching the function-name
// table (web/function-names.ts), which names the functions whose names the
// reading finds paged out.

import type { CoreExports } from "./core.ts";
import { collectorView, spaceName, spaceType } from "./inside-collector.ts";
import { InsideProfile, type NameTable } from "./inside-profile.ts";
import {
  type AreasReading, COUNT_WORDS, type FramesReading, type CollectorReading, decodeSnapshot, InsideRecordError, type ListingReading, Part,
  type ProcessorReading, type Register, type Snapshot, TYPE_NAMES,
} from "./inside-record.ts";
import type { Sampler, TailStatus } from "./machine.ts";
import {
  INSIDE_ROWS_MAX, INSIDE_ROWS_RAIL, type InsideListing, type InsideMessage, type InsideRegion, type InsideRegisters, type Watch,
} from "./protocol.ts";

export const MESSAGE_MS = 250;
export const SLOW_MESSAGE_MS = 1_000;

/*
 * The record's room (include/lm/observe.h): its head, the Function and
 * Counts sections, a Collector section of all 256 regions (3 + 256 * 5
 * words) and both register parts, about 5.6 KB, with spare. A reading
 * with the Frames and Areas parts has room besides for a row a frame of up
 * to 16,384 frames (64 KB) and the areas of all 256 regions (about 21 KB);
 * a larger memory's rows are cut. A reading with the Listing part is given
 * the same room (it is read only on the Lisp tab, the Memory parts only on
 * the Memory tab): 512 rows of the usual 40 to 60 characters, each with
 * its PC, next PC and length, take about 37 KB; only a listing of unusually long
 * lines is cut at what fits.
 */
const RECORD_CAPACITY = 8192;
const MEMORY_RECORD_CAPACITY = 96 * 1024;
const LARGE_PARTS = Part.FRAMES | Part.AREAS | Part.LISTING;

/* The Frames and Areas parts are read at most this often while the Memory tab is open (docs/inside-view.md 3.3). */
export const MEMORY_READ_MS = 1_000;

/*
 * Whether the note's flip-time findings are confirmed (I8,
 * docs/inside-view.md 3.5, 15). They are: the view shows the flip marks
 * and the progress figure. When false, it shows the collector's state, the
 * regions and the rates only; the worker still derives both, and a flip
 * still clears the kept names.
 */
export const FLIP_CONFIRMED = true;

/* A part's latest valid reading and the worker's clock when it was read. */
type Kept<T> = { value: T; at: number };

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

/* The kind of a function the Listing part can read: a FEF pointer. */
const FEF_KIND = TYPE_NAMES[16];

export class InsideSampler implements Sampler {
  readonly profile = new InsideProfile();
  private readonly core: InsideCore;
  private readonly now: () => number;
  private readonly post: (message: InsideMessage) => void;
  private readonly notice: (text: string) => void;
  private watch: Watch | null = null;
  private lastPost = -Infinity;
  private counts: Kept<Uint32Array> | null = null;
  private collector: Kept<CollectorReading> | null = null;
  /* The Collector reading the last message was derived from, to tell what changed since. */
  private derivedFrom: CollectorReading | null = null;
  private macro: Kept<Register[]> | null = null;
  private processor: Kept<ProcessorReading> | null = null;
  private frames: Kept<FramesReading> | null = null;
  private areas: Kept<AreasReading> | null = null;
  private listing: Kept<ListingReading> | null = null;
  /*
   * The worker's clock when a reading last returned the Frames part and
   * the Areas part, each throttled on its own; off a boundary a part is
   * absent and asked for again at the next message.
   */
  private framesRead = -Infinity;
  private areasRead = -Infinity;
  /* The reading taken at the tail call's boundary for the message falling due. */
  private pending: Snapshot | null = null;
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

  /* A chunk's BUDGET stop: one sample of the micro-PC of the next step, and the processor's registers when a message is due. */
  chunkEnded(): void {
    this.profile.microSample(this.core.lm_micro_pc());
    if (this.watch?.tab === "registers" && this.due()) this.keep(this.read(Part.PROCESSOR_REGISTERS), this.now());
  }

  /*
   * The slice's tail call ended: at a boundary, one function sample, and when
   * a message is due the reading for it, taken in the same call; past its
   * steps, a miss.
   */
  tailEnded(status: TailStatus): void {
    if (status !== "boundary") return this.profile.missedSample();
    const due = this.due();
    const snapshot = this.read(due ? Part.FUNCTION | this.messageParts() : Part.FUNCTION);
    if (due) this.pending = snapshot;
    this.profile.functionSample(snapshot?.function ?? null);
  }

  /*
   * A slice of ms host time ran; a message falls due while watched. A slice
   * run with no watch took no sample, so the latest sample is not where the
   * machine stands and no longer marks a current function or line.
   */
  sliceEnded(ms: number): void {
    this.profile.ran(ms);
    if (this.watch === null) this.profile.unsampled();
    if (this.due()) this.postMessage();
  }

  private due(): boolean {
    const watch = this.watch;
    return watch !== null && this.now() - this.lastPost >= (watch.slow ? SLOW_MESSAGE_MS : MESSAGE_MS);
  }

  /* The parts a message carries besides the Function part: the counters, the collector, and the open tab's. */
  private messageParts(): number {
    const tab = this.watch?.tab;
    return Part.COUNTS | Part.COLLECTOR | (tab === "registers" ? Part.MACRO_REGISTERS : 0) | this.memoryParts() |
      (tab === "lisp" && this.listed() !== null ? Part.LISTING : 0);
  }

  /* The function the Lisp tab lists: the watch's selection, else the heaviest FEF; null when there is none. */
  private listed(): number | null {
    if (this.watch?.selected != null) return this.watch.selected;
    return this.profile.heaviestOfKind(FEF_KIND)?.address ?? null;
  }

  /* The Frames and Areas parts while the Memory tab is open, each when a second has passed since a reading returned it. */
  private memoryParts(): number {
    if (this.watch?.tab !== "memory") return 0;
    const now = this.now();
    return (now - this.framesRead >= MEMORY_READ_MS ? Part.FRAMES : 0) | (now - this.areasRead >= MEMORY_READ_MS ? Part.AREAS : 0);
  }

  /* The parts `snapshot` holds become their latest valid readings, read at `at`. */
  private keep(snapshot: Snapshot | null, at: number): void {
    if (snapshot?.counts) this.counts = { value: snapshot.counts, at };
    if (snapshot?.collector) this.collector = { value: snapshot.collector, at };
    if (snapshot?.macro) this.macro = { value: snapshot.macro, at };
    if (snapshot?.processor) this.processor = { value: snapshot.processor, at };
    if (snapshot?.frames) {
      this.frames = { value: snapshot.frames, at };
      this.framesRead = at;
    }
    if (snapshot?.areas) {
      this.areas = { value: snapshot.areas, at };
      this.areasRead = at;
    }
    if (snapshot?.listing) this.listing = { value: snapshot.listing, at };
  }

  /*
   * The message, from the tail call's reading when there was one; else (a
   * missed slice, or a new watch) from a reading where the machine stands,
   * where the core leaves out what is not valid there. The processor's
   * registers are read there only before any chunk gave them.
   */
  private postMessage(): void {
    const at = this.now();
    const tab = this.watch?.tab ?? null;
    const processor = tab === "registers" && this.processor === null ? Part.PROCESSOR_REGISTERS : 0;
    this.keep(this.pending ?? this.read(this.messageParts() | processor), at);
    this.pending = null;
    const profile = this.profile;
    const after = this.collector?.value ?? null;
    const collector = collectorView(this.derivedFrom, after);
    this.derivedFrom = after;
    if (collector.flipped) profile.flipped();
    profile.decay();
    const micro = profile.microWeights();
    const counts = this.counts === null ? [] : Array.from(this.counts.value, (value, n) => ({ name: COUNTER_LABELS[n]!, value }));
    this.post({
      type: "inside", at, samples: profile.samples, weight: profile.weight, missed: profile.missed, micro, prom: profile.prom,
      now: profile.now, functions: profile.top(tab === "lisp" ? INSIDE_ROWS_MAX : INSIDE_ROWS_RAIL),
      counts, countsAt: this.counts?.at ?? null,
      collector: {
        ...collector, progress: FLIP_CONFIRMED ? collector.progress : null, flipped: FLIP_CONFIRMED && collector.flipped,
        at: this.collector?.at ?? null, generation: after?.generation ?? null,
      },
      ...(tab === "registers" ? { registers: this.registers() } : {}),
      ...(tab === "memory" && this.frames !== null
        ? { frames: this.frames.value.rows, framesAt: this.frames.at, framesCut: this.frames.value.cut } : {}),
      ...(tab === "memory" && after !== null ? { regions: regionsOf(after, this.areas?.value ?? null, profile.names) } : {}),
      ...(tab === "memory" && after !== null && this.areas !== null ? { areasAt: this.areas.at } : {}),
      ...(tab === "lisp" ? this.listingMessage() : {}),
    });
    this.lastPost = at;
  }

  /*
   * The listing of the listed function, when the latest Listing reading is
   * of it: the function's whole weight, each line with the weight of the
   * samples at the PCs of its instruction, and the line the latest sample
   * falls on. A reading of another address is not shown.
   */
  private listingMessage(): { listing?: InsideListing } {
    const kept = this.listing;
    if (kept === null) return {};
    const reading = kept.value;
    /* Without a selection the reading's own address: the heaviest FEF when it was read, which one sample since may have changed. */
    const address = this.watch?.selected ?? reading.address;
    if (reading.address !== address) return {};
    const weights = this.profile.pcWeights(address);
    const lines = reading.lines.map((line) => {
      let weight = 0;
      for (const [pc, w] of weights) if (pc >= line.pc && pc < line.next) weight += w;
      return { pc: line.pc, text: line.text, weight };
    });
    const now = this.profile.nowAt;
    const pc = now?.address === address ? now.pc : null;
    const current = pc === null ? undefined : reading.lines.find((line) => pc >= line.pc && pc < line.next);
    const name = reading.name.status === "text" ? reading.name.text :
      reading.name.status === "not resident" ? this.profile.names?.find(address) ?? null : null;
    const end = reading.cut ? "cut" : reading.end === "complete" ? null : reading.end;
    return { listing: { address, name, weight: this.profile.weightOf(address), lines, currentPc: current?.pc ?? null, readAt: kept.at, end } };
  }

  private registers(): InsideRegisters {
    const macro = this.macro;
    const processor = this.processor;
    return {
      macro: macro === null ? null : { at: macro.at, rows: macro.value },
      processor: processor === null ? null : { at: processor.at, rows: processor.value.registers, stack: processor.value.stack },
    };
  }

  /* The snapshot of `parts` where the machine stands, or null when the core refuses it or the record is malformed (said once). */
  private read(parts: number): Snapshot | null {
    const selected = parts & Part.LISTING ? this.listed() ?? 0 : 0;
    if (this.out === 0) this.out = this.core.lm_alloc(MEMORY_RECORD_CAPACITY) >>> 0;
    /* The core clears the room it is given, so a reading without the large parts is given less. */
    const capacity = parts & LARGE_PARTS ? MEMORY_RECORD_CAPACITY : RECORD_CAPACITY;
    const length = this.out === 0 ? 0 : this.core.lm_observe(parts, selected, this.out, capacity) >>> 0;
    try {
      if (length === 0) throw new InsideRecordError("the core refused the reading");
      return decodeSnapshot(new Uint8Array(this.core.memory.buffer, this.out, Math.min(length, capacity)).slice());
    } catch (error) {
      if (!(error instanceof InsideRecordError)) throw error;
      if (!this.refused) this.notice(`the Monitor's reading is refused: ${error.message}`);
      this.refused = true;
      return null;
    }
  }
}

/*
 * The regions that are not free slots, as the Memory tab draws them, each
 * with the area its chain ends in where the Areas part read it, and the
 * area's name: the reading's, else the names table's (whose band is the
 * machine's, or the table is not fetched).
 */
const regionsOf = (reading: CollectorReading, areas: AreasReading | null, table: NameTable | null): InsideRegion[] =>
  reading.regions.filter((r) => spaceType(r.bits) !== 0).map((r) => {
    const area = areas?.regions[r.number] ?? null;
    return {
      number: r.number, origin: r.origin, length: r.length, free: r.free, scavenged: Math.min(r.gcPointer, r.free),
      space: spaceName(r.bits), area, areaName: area === null ? null : readName(areas, area) ?? table?.area(area) ?? null,
    };
  });

/* An area's name as the reading gave it, or null when it is not resident or could not be read. */
function readName(areas: AreasReading | null, area: number): string | null {
  const name = areas?.names.get(area);
  return name?.status === "text" ? name.text : null;
}
