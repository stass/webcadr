// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// The Inside view's timeline (docs/inside-view.md 4.4), with no DOM: the
// rates of the guest's own counters, and the values the page reads from the
// run statuses (point), over the last five minutes, on one time axis. The
// counters are raw 32-bit words that wrap, so a rate is the
// difference of two readings modulo 2^32 over the time between them; the
// collector's two work counters do not wrap: some intervals give them no rate (noGcWorkRate). A
// series is broken, never joined, across a time with no readings (a hold, a
// hidden document, nothing watched): gap() says so, and the first reading
// after it gives a level to difference from and no point. The flips seen are
// kept as times on the same axis, so every graph can mark them. The timeline
// is cleared only when a new machine starts.

/*
 * The collector's work counters, A 166 and A 167 (docs/inside-view.md 3.5;
 * profiles/100/evidence/machine-observe.md 4a): a flip sets both to 0, and
 * the scavenger sets its own to 2^31 - 1 when it has nothing left. Across a
 * fall, across a flip (the generation number differs at the two ends, so
 * the counters restarted even if they climbed past where they were), or
 * with that value at either end, the difference is no rate.
 */
export const GC_WORK = ["%COUNT-CONS-WORK", "%COUNT-SCAVENGER-WORK"] as const;
const [CONS_WORK, SCAVENGER_WORK] = GC_WORK;
const SCAVENGER_DONE = 2 ** 31 - 1;
const isGcWork = (name: string): boolean => name === CONS_WORK || name === SCAVENGER_WORK;
const noGcWorkRate = (name: string, before: number, value: number, flipped: boolean): boolean =>
  (isGcWork(name) && (value < before || flipped)) ||
  (name === SCAVENGER_WORK && (before === SCAVENGER_DONE || value === SCAVENGER_DONE));

/* How far back the timeline keeps points. */
export const TIMELINE_MS = 5 * 60_000;

/* One point: per second at `at`; `joined` false when no segment is drawn from the point before. */
export interface TimelinePoint {
  at: number;
  rate: number;
  joined: boolean;
}

export interface CounterReading {
  name: string;
  value: number;
}

export class Timeline {
  readonly series = new Map<string, TimelinePoint[]>();
  /* The times of the flips seen (ms), oldest first. */
  readonly flips: number[] = [];
  /* When the machine's first reading or point came (ms): the one start every graph's time axis shares. */
  began: number | null = null;
  private last: { at: number; values: Map<string, number>; generation: number | null } | null = null;
  private broken = false;
  /* The counters whose last interval drew no point (noGcWorkRate): their next point is not joined. */
  private readonly holes = new Set<string>();
  /* Counts the gaps; a point joins the point before it only when no gap came between them. */
  private epoch = 0;
  private readonly epochs = new Map<string, number>();

  /* A time with no readings ends here: the next reading only sets the level, and the next point is not joined. */
  gap(): void {
    this.unwatched();
    this.epoch += 1;
  }

  /* Nothing was watched, so no counters were read: only the counters' series break, not the points'. */
  unwatched(): void {
    this.last = null;
    this.broken = true;
  }

  /* A value read directly at `at` (ms), such as a run status's steps per second. */
  point(name: string, at: number, rate: number): void {
    this.began ??= at;
    const points = this.pointsOf(name);
    const before = points.at(-1);
    if (before !== undefined && at <= before.at) return;
    points.push({ at, rate, joined: before !== undefined && this.epochs.get(name) === this.epoch });
    this.epochs.set(name, this.epoch);
    this.prune(at);
  }

  /* A flip was first seen at `at` (ms). */
  flip(at: number): void {
    this.began ??= at;
    this.flips.push(at);
    this.prune(at);
  }

  /* A new machine: every point, flip and the level go. */
  clear(): void {
    this.series.clear();
    this.flips.length = 0;
    this.epochs.clear();
    this.holes.clear();
    this.began = null;
    this.last = null;
    this.broken = false;
  }

  /*
   * The counters as read at `at` (ms, the clock that read them): a point for
   * each counter read at the last reading too, its rate over the readings'
   * own interval, drawn at `drawAt` on the timeline's axis. `generation` is
   * the collector's generation number read with them, null when not read.
   */
  reading(at: number, counts: readonly CounterReading[], { drawAt = at, generation = null as number | null } = {}): void {
    const last = this.last;
    if (last !== null && at <= last.at) return;
    this.began ??= drawAt;
    const values = new Map(counts.map((c) => [c.name, c.value >>> 0]));
    if (last !== null) {
      const seconds = (at - last.at) / 1000;
      const flipped = last.generation !== null && generation !== null && last.generation !== generation;
      for (const [name, value] of values) {
        const before = last.values.get(name);
        if (before === undefined) continue;
        if (noGcWorkRate(name, before, value, flipped)) {
          this.holes.add(name);
          continue;
        }
        const afterHole = this.holes.delete(name);
        const points = this.pointsOf(name);
        points.push({ at: drawAt, rate: ((value - before) >>> 0) / seconds, joined: !this.broken && !afterHole && points.length > 0 });
      }
      this.broken = false;
    }
    /* A reading without the generation keeps the last one read, so a flip across it still shows at the next. */
    this.last = { at, values, generation: generation ?? last?.generation ?? null };
    this.prune(drawAt);
  }

  private pointsOf(name: string): TimelinePoint[] {
    return this.series.get(name) ?? this.series.set(name, []).get(name)!;
  }

  private prune(now: number): void {
    const keepFlips = this.flips.findIndex((at) => at >= now - TIMELINE_MS);
    this.flips.splice(0, keepFlips < 0 ? this.flips.length : keepFlips);
    for (const points of this.series.values()) {
      const keep = points.findIndex((p) => p.at >= now - TIMELINE_MS);
      points.splice(0, keep < 0 ? points.length : keep);
      if (points[0] !== undefined) points[0].joined = false;
    }
  }
}
