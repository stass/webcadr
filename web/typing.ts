// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// The page's own typing: text the page types into the machine for the
// user, the automatic login's form (web/login.ts) and the Help and Demos
// panels' Type it and Run (web/help.ts), as keys through the soft
// keyboard's text path (web/input.ts Input.type). The page has one
// queue for all of it, so its texts go in the order they were added, the
// pacing holds across them, and none of the page's own keys is taken for
// the user's. The guest loses keys of a long line typed at one boundary
// (tests/web/peer-session.mjs, whose pacing this is), so text goes in
// pieces, one piece a status, SPACING boundaries apart.

/* The most characters of one piece. */
export const PIECE = 24;
/* The macroinstruction boundaries between one piece and the next. */
export const SPACING = 1_000_000n;

/* text cut into pieces of at most PIECE characters, in order. */
export const piecesOf = (text: string) =>
  Array.from({ length: Math.ceil(text.length / PIECE) }, (_, i) => text.slice(i * PIECE, (i + 1) * PIECE));

/*
 * How one text is typed: its first piece waits wait boundaries from the
 * status at which it comes to the head of the queue; typed is called once
 * its last piece is typed, dropped if a user's key drops it first.
 */
export interface TypingOptions {
  wait?: bigint;
  typed?: () => void;
  dropped?: () => void;
}

interface Text { pieces: string[]; wait: bigint | null; typed?: () => void; dropped?: () => void }

/*
 * The page's queue of text to type. Each status types at most one piece,
 * so two never reach the guest at one boundary however far the count
 * jumped, and never sooner than SPACING after the piece before. cancel,
 * called for every key that reaches the page, drops every text not yet
 * typed unless the key is the queue's own.
 */
export class PacedTyping {
  private readonly type: (text: string) => void;
  private texts: Text[] = [];
  /* The count from which the next piece may go. */
  private next = 0n;
  /* True while the queue's own keys reach the page, which cancel leaves alone. */
  private typing = false;

  /* The key reaching the page now is the queue's own. */
  get own(): boolean {
    return this.typing;
  }

  constructor(type: (text: string) => void) {
    this.type = type;
  }

  /* Whether text is queued and not yet typed. */
  get pending(): boolean {
    return this.texts.length > 0;
  }

  add(text: string, { wait = 0n, typed, dropped }: TypingOptions = {}): void {
    const pieces = piecesOf(text);
    if (pieces.length > 0) this.texts.push({ pieces, wait, typed, dropped });
  }

  /* The machine's macroinstruction count at a status. */
  status(icount: bigint): void {
    const head = this.texts[0];
    if (head === undefined) return;
    if (head.wait !== null) {
      const first = icount + head.wait;
      if (first > this.next) this.next = first;
      head.wait = null;
    }
    if (icount < this.next) return;
    this.typing = true;
    try {
      this.type(head.pieces.shift()!);
    } finally {
      this.typing = false;
    }
    this.next = icount + SPACING;
    if (head.pieces.length === 0) {
      this.texts.shift();
      head.typed?.();
    }
  }

  /* A key reached the page: unless it is the queue's own, every text not yet typed is dropped. */
  cancel(): void {
    if (this.typing || !this.pending) return;
    const dropped = this.texts;
    this.texts = [];
    for (const text of dropped) text.dropped?.();
  }
}
