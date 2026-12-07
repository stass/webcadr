// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// What the Inside view says of the garbage collector (docs/inside-view.md
// 3.5), derived in one pure function from two Collector readings, the
// latest valid one and the one before it: the state, whether a flip came
// between them, the scavenger's progress and the words consed. The region
// fields follow the note (profiles/100/evidence/machine-observe.md 4a):
// bits 12-9 of a region's bits word are its space type, bit 8 enables
// scavenging, and the GC pointer is the scavenger's offset from the origin.

import type { CollectorReading, RegionReading } from "./inside-record.ts";

/* The space types by number (the note, 4a): 0 free slot, 1 old, 2 new, 3-10 octal the temporary new levels, then static, fixed, extra PDL, copy. */
export const SPACE_NAMES: readonly string[] = Object.freeze([
  "free", "old", "new", "new 1", "new 2", "new 3", "new 4", "new 5", "new 6", "static", "fixed", "extra PDL", "copy",
]);
const OLD_SPACE = 1;

export const spaceType = (bits: number): number => (bits >>> 9) & 0o17;
export const spaceName = (bits: number): string => SPACE_NAMES[spaceType(bits)] ?? `type ${spaceType(bits).toString(8)}`;
const scavengeEnabled = (region: RegionReading): boolean => (region.bits & 0o400) !== 0;

export type CollectorState = "unknown" | "off" | "idle" | "scavenging";

export interface CollectorView {
  state: CollectorState;
  /* 0 to 1 while a collection is in progress and the regions give a whole; else null. */
  progress: number | null;
  /* A flip came between the two readings. */
  flipped: boolean;
  /* Words allocated between the two readings. */
  consed: number;
}

/* A collection is in progress: no flip is ready (oldspace remains), or a region is of old space. */
const inProgress = (reading: CollectorReading): boolean =>
  !reading.flipReady || reading.regions.some((r) => spaceType(r.bits) === OLD_SPACE);

function progressOf(reading: CollectorReading): number | null {
  const enabled = reading.regions.filter(scavengeEnabled);
  const whole = enabled.reduce((sum, r) => sum + r.free, 0);
  if (whole === 0) return null;
  return Math.min(1, enabled.reduce((sum, r) => sum + Math.min(r.gcPointer, r.free), 0) / whole);
}

/*
 * The sum of the regions' free-pointer increases from `before` to `after`, a
 * decrease counting as nothing; none when either reading was cut, whose
 * missing rows would count as no change.
 */
function consedBetween(before: CollectorReading, after: CollectorReading): number {
  if (before.cut || after.cut) return 0;
  const was = new Map(before.regions.map((r) => [r.number, r.free]));
  return after.regions.reduce((sum, r) => sum + Math.max(0, r.free - (was.get(r.number) ?? r.free)), 0);
}

/*
 * The collector as the view shows it, from the latest valid reading
 * `after` and the one before it, `before` (null when there was none; the
 * same object when no new reading came). A flip is the generation number
 * changing between the two; only when either reading has no generation
 * number does a collection coming to be in progress stand in for it. The
 * number alone marks each flip once: a reading can still show the last
 * flip's old space with the next flip ready, or fall between `%GC-FLIP` and
 * the increment, already in progress. A region's type changing, such as a
 * free slot becoming new on ordinary consing, is not a flip.
 */
export function collectorView(before: CollectorReading | null, after: CollectorReading | null): CollectorView {
  if (after === null) return { state: "unknown", progress: null, flipped: false, consed: 0 };
  const busy = inProgress(after);
  const numbered = before !== null && before.generation !== null && after.generation !== null;
  const flipped = numbered ? before.generation !== after.generation : before !== null && !inProgress(before) && busy;
  return {
    state: after.inhibited ? "off" : busy ? "scavenging" : "idle",
    progress: busy ? progressOf(after) : null,
    flipped,
    consed: before === null ? 0 : consedBetween(before, after),
  };
}
