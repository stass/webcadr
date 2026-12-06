// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// The Inside view's timeline (docs/inside-view.md 4.4), with no DOM: the
// rates of the guest's own counters over the last five minutes, on one time
// axis. The counters are raw 32-bit words that wrap, so a rate is the
// difference of two readings modulo 2^32 over the time between them. A
// series is broken, never joined, across a time with no readings (a hold, a
// hidden document, nothing watched): gap() says so, and the first reading
// after it gives a level to difference from and no point. The timeline is
// cleared only when a new machine starts.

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
  private last: { at: number; values: Map<string, number> } | null = null;
  private broken = false;

  /* A time with no readings ends here: the next reading only sets the level. */
  gap(): void {
    this.last = null;
    this.broken = true;
  }

  /* A new machine: every point and the level go. */
  clear(): void {
    this.series.clear();
    this.last = null;
    this.broken = false;
  }

  /* The counters as read at `at` (ms): a point for each counter read at the last reading too. */
  reading(at: number, counts: readonly CounterReading[]): void {
    const last = this.last;
    if (last !== null && at <= last.at) return;
    const values = new Map(counts.map((c) => [c.name, c.value >>> 0]));
    if (last !== null) {
      const seconds = (at - last.at) / 1000;
      for (const [name, value] of values) {
        const before = last.values.get(name);
        if (before === undefined) continue;
        const points = this.series.get(name) ?? this.series.set(name, []).get(name)!;
        points.push({ at, rate: ((value - before) >>> 0) / seconds, joined: !this.broken && points.length > 0 });
      }
      this.broken = false;
    }
    this.last = { at, values };
    this.prune(at);
  }

  private prune(now: number): void {
    for (const points of this.series.values()) {
      const keep = points.findIndex((p) => p.at >= now - TIMELINE_MS);
      points.splice(0, keep < 0 ? points.length : keep);
      if (points[0] !== undefined) points[0].joined = false;
    }
  }
}
