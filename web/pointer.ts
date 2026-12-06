// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// Absolute pointer tracking (design.md 10.3; docs/device-contract.md 7.3):
// the guest's mouse is relative, with its own acceleration, so the host
// moves the arrow to the host pointer's place by closed loop. At every
// chunk boundary, between two lm_run calls (the evidence's "slice end"),
// the run loop (web/machine.ts) hands the tracker the words
// lm_mouse_observe reads (web/core.ts), and the tracker answers with at
// most one relative event, sized so no speed tier of the guest's scaling
// overshoots (profiles/100/evidence/mouse-position.md, Scaling and
// Reading between slices). It has no platform API and no core: the words
// in, an event out, so the Node tests drive it against a simulated guest.

/* The mouse sheet: the main screen, 768 by 939 pixels, origin its top left (the evidence's Results). */
export const SHEET_WIDTH = 768;
export const SHEET_HEIGHT = 939;

/*
 * The most counts one event may carry. The guest's division of the scaled
 * motion is exact only below 2^22, which a count of 1536 or more passes at
 * the top factor (the evidence's Results); 1024 keeps clear of it. Since a
 * step is 3/8 of an error within the sheet, the cap is a guard, not a limit
 * a step reaches.
 */
export const MAX_COUNTS = 1024;

/*
 * The host time without a current reading after which a drive no longer
 * holds back a switch change (busy): a few 60 Hz frames, while the guest
 * reads the counters every frame when it reads them at all. The drive
 * itself goes on, so a guest that reads the counters again, after a
 * host stall or a stretch without TRACK-MOUSE, is brought to the target
 * by its next current reading without the pointer moving.
 */
export const STALE_MS = 100;

/*
 * The current readings in a row whose error is no smaller than the least
 * seen in the drive, after which the arrow counts as held where it is (a
 * smaller mouse sheet, or a program confining the mouse) and the drive
 * ends. Near rest the slowest tier moves Y 0.3 pixels a count and the
 * one-pixel hysteresis holds the arrow until two pixels have built up,
 * about seven readings of 1 count with nothing visible, so twelve leave
 * a margin.
 */
export const STALL_READINGS = 12;

/* One relative event for the board, in counts. */
export interface Correction {
  dx: number;
  dy: number;
}

/* A position on the sheet, whole pixels. */
export interface SheetPoint {
  x: number;
  y: number;
}

/*
 * The words of lm_mouse_observe (src/host/wasm.c): [0] A-MOUSE-CURSOR-STATE,
 * [1] A-MOUSE-X, [2] A-MOUSE-Y, [3] and [4] the 764104 and 764106 words at
 * the guest's last reading (A-MOUSE-LAST-H1, -H2), [5] and [6] the words
 * the board holds now. Every value is the guest's, so untrusted: each is
 * read as a 32-bit word and decoded with integer operations only.
 */
export type MouseWords = ArrayLike<number>;
export const MOUSE_WORDS = 7;

/* A fixnum's value: the 25-bit pointer field, bit 24 its sign (word.dl; the evidence's Format and units). */
export const fixnum = (word: number): number => ((word & 0x1ffffff) << 7) >> 7;

const clamp = (value: number, low: number, high: number) => Math.min(Math.max(value, low), high);

/* A point clamped to the sheet. */
export const onSheet = (x: number, y: number): SheetPoint =>
  ({ x: clamp(x, 0, SHEET_WIDTH - 1), y: clamp(y, 0, SHEET_HEIGHT - 1) });

/*
 * The counts one reading sends for an error of `error` pixels: 3/8 of it
 * toward zero, so the guest's largest gain, 8/3, lands on the target at
 * most; at least one count once the error is over a pixel, so the slow
 * tiers still close it; and at most MAX_COUNTS.
 */
export function countsFor(error: number): number {
  const magnitude = Math.abs(error);
  if (magnitude <= 1) return 0;
  const counts = clamp(Math.trunc((magnitude * 3) / 8), 1, MAX_COUNTS);
  return error < 0 ? -counts : counts;
}

/*
 * The closed loop. target() takes the host pointer's place; observe() is
 * called at every chunk boundary, after the queue's events for that
 * boundary are offered, and answers the event to offer now, if any.
 *
 * A reading at chunk boundary N is current when 552 and 553 equal the
 * board's words at N-1 and at N and the board's words are the same at
 * both; X and Y at N are then where the guest put the arrow. Only a
 * current reading drives, so with no reading nothing is sent, and nothing
 * is ever outstanding but the one event the last current reading sent.
 *
* The evidence's rule asks that no event was offered between N-1 and N.
* The tracker's own correction is the only event offered after an
* observation, so it forgets the words it matched when it answers one,
* and the next reading cannot be current. The queue's events reach the
* board just before an observation, with no guest run between, so the
* comparison of the board's words with the last observation's finds
* them: each changes a word, or leaves both as they were (no motion and
* the same switches, or counts that cancel) and then carries nothing the
* guest has not read, the comparison's own "nothing outstanding"
* (profiles/100/evidence/mouse-position.md). The caller reports nothing.
 *
 * A drive starts when the target moves and ends when the arrow is within
 * a pixel of it, when STALL_READINGS readings make no progress, or when
 * the guest tracks no cursor (state 0). Between drives the tracker sends
 * nothing, so a guest that warps the mouse keeps it there until the host
 * pointer moves. A drive with no current reading for STALE_MS goes on,
 * but no longer holds back a switch change (busy); a warp the guest makes
 * before its readings resume is undone by them.
 */
export class PointerTracker {
  private goal: SheetPoint | null = null;
  private driving = false;
  /* The board's words at the last observation, when 552 and 553 equal them; else null. */
  private matched: readonly [number, number] | null = null;
  private lastCurrentAt = 0;
  private best = Infinity;
  private stalled = 0;
  /* The arrow at the last current reading, clamped to the sheet; null before one. */
  private seen: SheetPoint | null = null;

  /*
   * Whether a switch change waits for the drive at host time `now`
   * (web/machine.ts): while a drive is under way and has had a current
   * reading, or its target, within STALE_MS.
   */
  busy(now: number): boolean {
    return this.driving && now - this.lastCurrentAt < STALE_MS;
  }

  /* The guest's arrow at the last current reading. */
  get arrow(): SheetPoint | null {
    return this.seen;
  }

  /* The host pointer is at (x, y) in sheet pixels: a new place starts a drive. */
  target(x: number, y: number, now: number): void {
    const goal = onSheet(Math.trunc(x), Math.trunc(y));
    if (this.goal !== null && goal.x === this.goal.x && goal.y === this.goal.y) return;
    this.goal = goal;
    this.driving = true;
    this.lastCurrentAt = now;
    this.best = Infinity;
    this.stalled = 0;
  }

  /*
   * The words at a chunk boundary (null with no machine) and the host
   * time: the correction to offer now, or null.
   */
  observe(words: MouseWords | null, now: number): Correction | null {
    const previous = this.matched;
    this.matched = null;
    if (words === null || words.length < MOUSE_WORDS) return null;
    const h1 = words[5] >>> 0;
    const h2 = words[6] >>> 0;
    if ((words[3] >>> 0) !== h1 || (words[4] >>> 0) !== h2) return null;
    this.matched = [h1, h2];
    if (previous === null || previous[0] !== h1 || previous[1] !== h2) return null;
    this.lastCurrentAt = now;
    this.seen = onSheet(fixnum(words[1]), fixnum(words[2]));
    if (fixnum(words[0]) === 0) this.driving = false;
    if (!this.driving || this.goal === null) return null;
    const correction = this.step(this.goal.x - this.seen.x, this.goal.y - this.seen.y);
    if (correction !== null) this.matched = null;
    return correction;
  }

  /* One current reading's error: the event that closes part of it, or null once the drive ends. */
  private step(ex: number, ey: number): Correction | null {
    const error = Math.abs(ex) + Math.abs(ey);
    if (Math.abs(ex) <= 1 && Math.abs(ey) <= 1) {
      this.driving = false;
      return null;
    }
    if (error < this.best) {
      this.best = error;
      this.stalled = 0;
    }
    else if (++this.stalled >= STALL_READINGS) {
      this.driving = false;
      return null;
    }
    return { dx: countsFor(ex), dy: countsFor(ey) };
  }
}
