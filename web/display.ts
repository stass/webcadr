// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// The worker's side of the display (design.md 10.3): it notes the screen
// the TV memory holds after each slice, remembers which rows changed since
// the page was last sent them, and builds the frame that carries those
// rows, with one frame of credit: the next frame is built only once the
// page has acknowledged the last. It holds no DOM and no clock; the run
// loop (web/machine.ts) decides when to note and when to post.

import { LINE_WORDS, MODE_BLACK_ON_WHITE, SCREEN_HEIGHT, SCREEN_WORDS, type FrameMessage } from "./protocol.ts";

export class ScreenRows {
  /* The screen's words as last noted, and the rows noted since the last frame was built. */
  private readonly seen = new Uint32Array(SCREEN_WORDS);
  private readonly changed = new Uint8Array(SCREEN_HEIGHT).fill(1);
  private changedRows = SCREEN_HEIGHT;
  private blackOnWhite = false;
  private sentBlackOnWhite: boolean | null = null;
  /* The last frame built, and the last the page acknowledged: equal when every frame is acknowledged, so the next may be built. */
  private serial = 0;
  private acknowledged = 0;

  /*
   * Notes the TV memory (at least SCREEN_WORDS words; the rows below the
   * screen are not shown) and the TV mode; returns whether a row or the
   * polarity differs from the last note.
   */
  note(memory: Uint32Array, mode: number): boolean {
    if (memory.length < SCREEN_WORDS) throw new RangeError(`the TV memory holds fewer than ${SCREEN_WORDS} words`);
    let differs = false;
    for (let row = 0, base = 0; row < SCREEN_HEIGHT; row++, base += LINE_WORDS) {
      if (sameRow(memory, this.seen, base)) continue;
      this.seen.set(memory.subarray(base, base + LINE_WORDS), base);
      if (this.changed[row] === 0) {
        this.changed[row] = 1;
        this.changedRows++;
      }
      differs = true;
    }
    const blackOnWhite = (mode & MODE_BLACK_ON_WHITE) !== 0;
    if (blackOnWhite !== this.blackOnWhite) {
      this.blackOnWhite = blackOnWhite;
      differs = true;
    }
    return differs;
  }

  /* Something noted is not yet in a frame: a row, or a polarity the page was not sent. */
  get pending(): boolean {
    return this.changedRows > 0 || this.sentBlackOnWhite !== this.blackOnWhite;
  }

  /* The page has acknowledged every frame built, so the next may be. */
  get credit(): boolean {
    return this.serial === this.acknowledged;
  }

  /* The next frame, its buffers the caller's to give away; null with nothing pending or no credit. */
  take(): FrameMessage | null {
    if (!this.pending || !this.credit) return null;
    const rows = new Uint16Array(this.changedRows);
    const words = new Uint32Array(this.changedRows * LINE_WORDS);
    for (let row = 0, n = 0; row < SCREEN_HEIGHT; row++) {
      if (this.changed[row] === 0) continue;
      this.changed[row] = 0;
      rows[n] = row;
      words.set(this.seen.subarray(row * LINE_WORDS, (row + 1) * LINE_WORDS), n * LINE_WORDS);
      n++;
    }
    this.changedRows = 0;
    this.sentBlackOnWhite = this.blackOnWhite;
    return { type: "frame", serial: ++this.serial, blackOnWhite: this.blackOnWhite, rows, words };
  }

  /* The page has shown frame serial; false, changing nothing, unless it is the one outstanding. */
  acknowledge(serial: number): boolean {
    if (this.credit || serial !== this.serial) return false;
    this.acknowledged = serial;
    return true;
  }
}

function sameRow(a: Uint32Array, b: Uint32Array, base: number): boolean {
  for (let i = base; i < base + LINE_WORDS; i++) if (a[i] !== b[i]) return false;
  return true;
}
