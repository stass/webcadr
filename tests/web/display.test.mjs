// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// The display's two sides without a core or a DOM: the worker's row diff
// and its one frame of credit (web/display.ts), the page's screen built
// from the frames and its pixels (web/screen.ts), the page's check of a
// frame (web/protocol.ts checkFrame) and the integer scale.

import assert from "node:assert/strict";
import { test } from "node:test";
import { ScreenRows } from "../../web/display.ts";
import { checkFrame, LINE_WORDS, SCREEN_HEIGHT, SCREEN_WIDTH, SCREEN_WORDS } from "../../web/protocol.ts";
import { CRISP_SHARE, Screen, screenScale } from "../../web/screen.ts";

const TV_WORDS = 0o100000; // the core's TV memory, rows below the screen included
const BLACK = 0xff000000;
const WHITE = 0xffffffff;

// A TV memory with the given words set.
function memory(words = {}) {
  const m = new Uint32Array(TV_WORDS);
  for (const [i, v] of Object.entries(words)) m[i] = v;
  return m;
}

// The page's side: each frame checked and applied, as web/main.ts does, then acknowledged.
function deliver(rows, screen) {
  const frame = rows.take();
  if (frame === null) return null;
  const sent = structuredClone(frame, { transfer: [frame.rows.buffer, frame.words.buffer] });
  const checked = checkFrame(sent, screen.next);
  assert.ok(checked.ok, checked.reason);
  const span = screen.apply(checked.frame);
  assert.ok(rows.acknowledge(frame.serial));
  return { frame: sent, span };
}

// The screen's bits as the page's pixels show them under its polarity.
function bitsOf(screen) {
  const rgba = new Uint32Array(screen.pixels.buffer);
  const one = screen.blackOnWhiteShown ? BLACK : WHITE;
  const words = new Uint32Array(SCREEN_WORDS);
  rgba.forEach((p, i) => { if (p === one) words[i >>> 5] |= 1 << (i & 31); });
  return words;
}

test("the first frame carries every row of the screen and none below it", () => {
  const rows = new ScreenRows();
  assert.ok(rows.note(memory({ 0: 1, [SCREEN_WORDS]: 7 }), 0));
  const frame = rows.take();
  assert.equal(frame.serial, 1);
  assert.equal(frame.rows.length, SCREEN_HEIGHT);
  assert.deepEqual([...frame.rows.subarray(0, 3)], [0, 1, 2]);
  assert.equal(frame.words.length, SCREEN_WORDS);
  assert.equal(frame.words[0], 1);
});

test("a later frame carries only the rows that changed, ascending, with their latest words", () => {
  const rows = new ScreenRows();
  const m = memory();
  rows.note(m, 0);
  rows.take();
  rows.acknowledge(1);
  assert.equal(rows.note(m, 0), false);
  assert.equal(rows.take(), null, "nothing changed");
  m[LINE_WORDS * 900 + 23] = 5;
  m[LINE_WORDS * 4] = 1;
  m[SCREEN_WORDS + 100] = 9; // below the screen: not shown, not a change
  assert.ok(rows.note(m, 0));
  m[LINE_WORDS * 4] = 2;
  rows.note(m, 0);
  const frame = rows.take();
  assert.deepEqual([...frame.rows], [4, 900]);
  assert.equal(frame.words[0], 2);
  assert.equal(frame.words[LINE_WORDS + 23], 5);
  assert.equal(frame.serial, 2);
});

test("no frame is built until the page acknowledges the last; the changes wait and none is lost", () => {
  const rows = new ScreenRows();
  const m = memory();
  rows.note(m, 0);
  assert.ok(rows.credit);
  rows.take();
  assert.equal(rows.credit, false);
  m[LINE_WORDS * 10] = 3;
  rows.note(m, 0);
  assert.ok(rows.pending);
  assert.equal(rows.take(), null, "the credit is out");
  assert.equal(rows.acknowledge(2), false, "frame 2 was never built");
  assert.ok(rows.acknowledge(1));
  assert.equal(rows.acknowledge(1), false, "frame 1 was acknowledged already");
  assert.deepEqual([...rows.take().rows], [10]);
});

test("a change of polarity is a frame even with no row changed", () => {
  const rows = new ScreenRows();
  rows.note(memory(), 0o20);
  assert.equal(rows.take().blackOnWhite, false);
  rows.acknowledge(1);
  assert.ok(rows.note(memory(), 0o24));
  const frame = rows.take();
  assert.equal(frame.blackOnWhite, true);
  assert.equal(frame.rows.length, 0);
});

test("a TV memory smaller than the screen is refused", () => {
  assert.throws(() => new ScreenRows().note(new Uint32Array(SCREEN_WORDS - 1), 0), RangeError);
});

test("the page's pixels show the frames' bits with mode bit 2 inverted: a 1 bit black on white with it clear, white on black with it set", () => {
  const rows = new ScreenRows();
  const screen = new Screen();
  const rgba = new Uint32Array(screen.pixels.buffer);
  assert.ok(rgba.every((p) => p === WHITE), "before the first frame the screen shows 0 bits, white");
  assert.equal(screen.blackOnWhiteShown, true);
  const m = memory({ 0: 0b101, [LINE_WORDS * 962 + 23]: 0x80000000 });
  rows.note(m, 0);
  deliver(rows, screen);
  assert.equal(screen.blackOnWhiteShown, true);
  assert.deepEqual([...rgba.subarray(0, 4)], [BLACK, WHITE, BLACK, WHITE]);
  assert.equal(rgba[SCREEN_WIDTH * SCREEN_HEIGHT - 1], BLACK);
  rows.note(m, 0o4);
  const { span } = deliver(rows, screen);
  assert.deepEqual(span, { top: 0, bottom: SCREEN_HEIGHT }, "a new polarity repaints every row");
  assert.equal(screen.blackOnWhiteShown, false);
  assert.deepEqual([...rgba.subarray(0, 4)], [WHITE, BLACK, WHITE, BLACK]);
  m[LINE_WORDS * 3] = 1;
  m[LINE_WORDS * 8] = 1;
  rows.note(m, 0o4);
  assert.deepEqual(deliver(rows, screen).span, { top: 3, bottom: 9 });
  assert.deepEqual(bitsOf(screen), m.subarray(0, SCREEN_WORDS));
});

test("the screen built from many frames of random changes equals the memory, bit for bit", () => {
  const rows = new ScreenRows();
  const screen = new Screen();
  const m = memory();
  let seed = 1;
  const random = () => (seed = (Math.imul(seed, 1103515245) + 12345) >>> 0);
  for (let round = 0; round < 50; round++) {
    for (let k = random() % 40; k > 0; k--) m[random() % TV_WORDS] = random();
    rows.note(m, round % 7 === 0 ? 0o4 : 0);
    if (round % 3 !== 1) deliver(rows, screen); // a third of the rounds the page takes no frame, so the changes accumulate
  }
  rows.note(m, 0);
  deliver(rows, screen);
  assert.deepEqual(bitsOf(screen), m.subarray(0, SCREEN_WORDS));
});

test("the page refuses a frame that is out of turn or out of the screen", () => {
  const frame = (more = {}) => ({
    type: "frame", serial: 1, blackOnWhite: false, rows: new Uint16Array([0, 5]),
    words: new Uint32Array(2 * LINE_WORDS), ...more,
  });
  assert.ok(checkFrame(frame(), 1).ok);
  const refused = (data, reason) => {
    const checked = checkFrame(data, 1);
    assert.equal(checked.ok, false);
    assert.match(checked.reason, reason);
  };
  refused(null, /not a frame message/);
  refused(frame({ type: "notice" }), /not a frame message/);
  refused(frame({ serial: 2 }), /serial is not 1/);
  refused(frame({ blackOnWhite: 1 }), /polarity/);
  refused(frame({ rows: [0, 5] }), /rows are not row numbers/);
  refused(frame({ rows: new Uint16Array(SCREEN_HEIGHT + 1), words: new Uint32Array((SCREEN_HEIGHT + 1) * LINE_WORDS) }),
    /rows are not row numbers/);
  refused(frame({ words: new Uint32Array(2 * LINE_WORDS + 1) }), /words are not 24 a row/);
  refused(frame({ words: new Int32Array(2 * LINE_WORDS) }), /words are not 24 a row/);
  refused(frame({ rows: new Uint16Array(new SharedArrayBuffer(4)) }), /rows are not row numbers/);
  refused(frame({ words: new Uint32Array(new SharedArrayBuffer(2 * LINE_WORDS * 4)) }), /words are not 24 a row/);
  refused(frame({ rows: new Uint16Array([5, 5]) }), /ascending/);
  refused(frame({ rows: new Uint16Array([5, 0]) }), /ascending/);
  refused(frame({ rows: new Uint16Array([0, SCREEN_HEIGHT]) }), /below 963/);
  assert.throws(() => new Screen().apply({ ...frame(), serial: 2 }), RangeError);
});

test("the screen scale is the most whole device pixels a pixel that fit, or the exact fit when that wastes the space", () => {
  /* Whole device pixels: 2 at DPR 1; 1.5 CSS pixels (3 device pixels) at DPR 2; 4/3 at DPR 1.5. */
  assert.deepEqual(screenScale(1600, 2000, 1), { scale: 2, crisp: true, smooth: false, cssWidth: 1536, cssHeight: 1926 });
  assert.deepEqual(screenScale(1200, 1500, 2), { scale: 1.5, crisp: true, smooth: false, cssWidth: 1152, cssHeight: 1444.5 });
  assert.deepEqual(screenScale(1600, 1000, 2), { scale: 1, crisp: true, smooth: false, cssWidth: 768, cssHeight: 963 });
  const third = screenScale(1100, 1300, 1.5);
  assert.equal(third.crisp, true);
  assert.ok(Math.abs(third.scale * 1.5 - 2) < 1e-9, "two device pixels a pixel");
  /* At DPR 1, 1300 CSS pixels of height fit 1.35 a pixel: one whole pixel is under CRISP_SHARE of it, so the exact fit. */
  assert.ok(1 < CRISP_SHARE * (1300 / 963));
  assert.deepEqual(screenScale(2000, 1300, 1), { scale: 1300 / 963, crisp: false, smooth: false, cssWidth: 768 * (1300 / 963), cssHeight: 1300 });
  /* Less than one device pixel a pixel fits: the exact fit, reduced with smoothing. */
  assert.deepEqual(screenScale(1440, 800, 1), { scale: 800 / 963, crisp: false, smooth: true, cssWidth: 768 * (800 / 963), cssHeight: 800 });
  /* No usable space or ratio: one device pixel a pixel. */
  assert.deepEqual(screenScale(800, 1000, NaN), { scale: 1, crisp: true, smooth: false, cssWidth: 768, cssHeight: 963 });
  assert.deepEqual(screenScale(-5, NaN, 1), { scale: 1, crisp: true, smooth: false, cssWidth: 768, cssHeight: 963 });
  /* A ratio a zoom reports, whose reciprocal does not multiply back to one exactly: still 1:1, not a reduction. */
  const zoomed = 0.8999999761581421;
  assert.deepEqual(screenScale(768 / zoomed, 963 / zoomed, zoomed), { scale: 1 / zoomed, crisp: true, smooth: false,
    cssWidth: 768 / zoomed, cssHeight: 963 / zoomed });
  assert.deepEqual(screenScale(0, 0, 2), { scale: 0.5, crisp: true, smooth: false, cssWidth: 384, cssHeight: 481.5 });
});
