// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// How fast the machine runs against a real CADR, for the who-line
// (web/page.ts): the microinstructions the worker reports, over a window
// of the page's own time, divided by a CADR's rate.

/*
 * A CADR's microinstructions per second: one each 180 ns, its nominal
 * microcycle at Normal speed (profiles/100/evidence/cycle-time.md). The
 * long cycle the ILONG bit asks for and memory waits made a real CADR
 * slower than this, so the ratio against it is a lower bound.
 */
export const CADR_STEPS_PER_SECOND = 1e9 / 180;

/* The figure covers about this much of the page's time, so it does not jitter with each status. */
export const SPEED_WINDOW_MS = 5000;
/* No figure until the samples span this much: an early figure would rest on a status or two. */
export const SPEED_MIN_SPAN_MS = 3000;

/* The tooltip of the figure; the page adds whether compiled microcode is on. */
export const SPEED_TITLE =
  "Microinstructions per second divided by a CADR's 5.56 M: its nominal 180 ns microcycle at Normal speed, " +
  "ignoring the ILONG bit and memory waits, so a real CADR was slower than this and the true ratio is likely higher.";

/* The machine's step count at a moment of the page's clock, in milliseconds. */
interface Sample {
  at: number;
  steps: bigint;
}

/*
 * The steps the machine ran over the last SPEED_WINDOW_MS against a
 * CADR's rate. The page samples it at each status while the machine runs
 * and resets it whenever the machine stops running steps (held, stopped,
 * a new machine), so a figure never spans a pause. On its own it drops a
 * sample at a time that does not advance, and starts the window again
 * after a gap longer than the window (a frozen tab, a stalled worker) or
 * a step count that goes backwards.
 */
export class SpeedMeter {
  private samples: Sample[] = [];

  sample(at: number, steps: bigint): void {
    const last = this.samples.at(-1);
    if (last !== undefined && at <= last.at) return;
    if (last !== undefined && (steps < last.steps || at - last.at > SPEED_WINDOW_MS)) this.samples = [];
    this.samples.push({ at, steps });
    /* Keep the newest sample at or before the window's start, so the window spans all of SPEED_WINDOW_MS. */
    while (this.samples.length > 2 && this.samples[1].at <= at - SPEED_WINDOW_MS) this.samples.shift();
  }

  reset(): void {
    this.samples = [];
  }

  /* The machine's speed as a multiple of a CADR's, or null until the samples span SPEED_MIN_SPAN_MS. */
  get ratio(): number | null {
    const first = this.samples[0];
    const last = this.samples.at(-1);
    if (first === undefined || last === undefined || last.at - first.at < SPEED_MIN_SPAN_MS) return null;
    const perSecond = (Number(last.steps - first.steps) * 1000) / (last.at - first.at);
    return perSecond / CADR_STEPS_PER_SECOND;
  }
}

/* The figure as the who-line shows it: one decimal. */
export const speedText = (ratio: number): string => `${ratio.toFixed(1)}x a CADR`;
