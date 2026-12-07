// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// The Inside view's timeline (docs/inside-view.md 4.4), with no DOM: the
// rates of the guest's own counters, and the values the page reads from the
// run statuses (point), over the last five minutes, on one time axis. The
// counters are raw 32-bit words that wrap, so a rate is the
// difference of two readings modulo 2^32 over the time between them. A
// series is broken, never joined, across a time with no readings (a hold, a
// hidden document, nothing watched): gap() says so, and the first reading
// after it gives a level to difference from and no point. The flips seen are
// kept as times on the same axis, so every graph can mark them. The timeline
// is cleared only when a new machine starts.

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
  private last: { at: number; values: Map<string, number> } | null = null;
  private broken = false;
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
    this.began = null;
    this.last = null;
    this.broken = false;
  }

  /*
   * The counters as read at `at` (ms, the clock that read them): a point for
   * each counter read at the last reading too, its rate over the readings'
   * own interval, drawn at `drawAt` on the timeline's axis.
   */
  reading(at: number, counts: readonly CounterReading[], drawAt = at): void {
    const last = this.last;
    if (last !== null && at <= last.at) return;
    this.began ??= drawAt;
    const values = new Map(counts.map((c) => [c.name, c.value >>> 0]));
    if (last !== null) {
      const seconds = (at - last.at) / 1000;
      for (const [name, value] of values) {
        const before = last.values.get(name);
        if (before === undefined) continue;
        const points = this.pointsOf(name);
        points.push({ at: drawAt, rate: ((value - before) >>> 0) / seconds, joined: !this.broken && points.length > 0 });
      }
      this.broken = false;
    }
    this.last = { at, values };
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
