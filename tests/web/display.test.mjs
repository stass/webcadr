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
import { MAX_BACKING, Screen, screenScale, sizeInForce, storedRendering, storedScreenSize } from "../../web/screen.ts";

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
  const one = screen.blackOnWhite ? BLACK : WHITE;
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

test("the page's pixels show the polarity mode bit 2 selects: a 1 bit white on black with it clear, black on white with it set", () => {
  const rows = new ScreenRows();
  const screen = new Screen();
  const rgba = new Uint32Array(screen.pixels.buffer);
  assert.ok(rgba.every((p) => p === BLACK), "before the first frame the screen shows 0 bits, black");
  assert.equal(screen.blackOnWhite, false);
  const m = memory({ 0: 0b101, [LINE_WORDS * 962 + 23]: 0x80000000 });
  rows.note(m, 0);
  deliver(rows, screen);
  assert.equal(screen.blackOnWhite, false);
  assert.deepEqual([...rgba.subarray(0, 4)], [WHITE, BLACK, WHITE, BLACK]);
  assert.equal(rgba[SCREEN_WIDTH * SCREEN_HEIGHT - 1], WHITE);
  rows.note(m, 0o4);
  const { span } = deliver(rows, screen);
  assert.deepEqual(span, { top: 0, bottom: SCREEN_HEIGHT }, "a new polarity repaints every row");
  assert.equal(screen.blackOnWhite, true);
  assert.deepEqual([...rgba.subarray(0, 4)], [BLACK, WHITE, BLACK, WHITE]);
  assert.equal(rgba[SCREEN_WIDTH * SCREEN_HEIGHT - 1], BLACK);
  assert.equal(rgba[SCREEN_WIDTH * 500], WHITE, "a row no frame changed is repainted in the new polarity");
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

/* The Scale screenScale returns for scale CSS pixels a screen pixel. */
const shown = (scale, backing, smooth) => ({ scale, backing, smooth, cssWidth: 768 * scale, cssHeight: 963 * scale });

test("a whole number of device pixels a pixel is shown pixelated at one canvas pixel a pixel, in either rendering", () => {
  for (const rendering of ["smooth", "sharp"]) {
    /* Two device pixels at DPR 1; 1.5 CSS pixels (3 device pixels) at DPR 2. */
    assert.deepEqual(screenScale(1536, 1926, 1, rendering), shown(2, 1, false));
    assert.deepEqual(screenScale(1152, 1444.5, 2, rendering), shown(1.5, 1, false));
    /* 4/3 CSS pixels at DPR 1.5, which multiplies out just under two device pixels. */
    const third = screenScale(1024, 1284, 1.5, rendering);
    assert.equal(third.backing, 1);
    assert.equal(third.smooth, false);
    assert.ok(Math.abs(third.scale * 1.5 - 2) < 1e-9, "two device pixels a pixel");
    /* A ratio a zoom reports, whose reciprocal does not multiply back to one exactly: still 1:1, not a reduction. */
    const zoomed = 0.8999999761581421;
    assert.deepEqual(screenScale(768 / zoomed, 963 / zoomed, zoomed, rendering), shown(1 / zoomed, 1, false));
    /* No usable space or ratio: one device pixel a pixel. */
    assert.deepEqual(screenScale(-5, NaN, 1, rendering), shown(1, 1, false));
    assert.deepEqual(screenScale(0, 0, 2, rendering), shown(0.5, 1, false));
  }
});

test("smooth rendering fills the space and draws a fractional scale at the next whole multiple above it, reduced smoothly", () => {
  /* 1300 / 963 = 1.35 device pixels a pixel at DPR 1, 2.70 at DPR 2: drawn at 2 and at 3. */
  assert.deepEqual(screenScale(2000, 1300, 1, "smooth"), shown(1300 / 963, 2, true));
  assert.deepEqual(screenScale(2000, 1300, 2, "smooth"), shown(1300 / 963, 3, true));
  /* The ratio it is given is the one it uses: no ratio is the same as DPR 1. */
  assert.deepEqual(screenScale(800, 1000, NaN, "smooth"), shown(1000 / 963, 2, true));
  /* Less than one device pixel a pixel: one canvas pixel a pixel, reduced. */
  assert.deepEqual(screenScale(1440, 800, 1, "smooth"), shown(800 / 963, 1, true));
  /* A scale above MAX_BACKING is drawn at MAX_BACKING and enlarged smoothly. */
  assert.deepEqual(screenScale(10000, 5000, 1, "smooth"), shown(5000 / 963, MAX_BACKING, true));
});

test("sharp rendering shows the most whole device pixels a pixel that fit, smoothly only below one", () => {
  assert.deepEqual(screenScale(2000, 1300, 1, "sharp"), shown(1, 1, false));
  assert.deepEqual(screenScale(2000, 1300, 2, "sharp"), shown(1, 1, false));
  assert.deepEqual(screenScale(10000, 5000, 1, "sharp"), shown(5, 1, false));
  assert.deepEqual(screenScale(1440, 800, 1, "sharp"), shown(800 / 963, 1, true));
});

/*
 * Device pixel ratios a browser reports, its zoom among them: zooming to 150% on a DPR 1 display reports 1.5 and
 * shrinks the CSS viewport by as much; 0.9 is a zoom out, 1.25 and 1.75 fractional laptop displays.
 */
const RATIOS = [0.5, 0.8999999761581421, 1, 1.25, 1.5, 1.75, 2, 3];

test("actual size never draws the screen under one CSS pixel a pixel, at any ratio, rendering or space", () => {
  for (const ratio of RATIOS) {
    for (const rendering of ["smooth", "sharp"]) {
      for (const [w, h] of [[0, 0], [-5, NaN], [375, 600], [1440, 800], [768, 963]]) {
        const shownAt = screenScale(w, h, ratio, rendering, "actual");
        assert.ok(shownAt.scale >= 1 - 1e-9, `${ratio} ${rendering} ${w}x${h}: ${shownAt.scale}`);
        assert.ok(shownAt.backing >= 1 && shownAt.backing <= MAX_BACKING);
        /* Shown pixelated only at a whole number of device pixels a pixel, which sharp keeps wherever one fits. */
        const devicePixels = shownAt.scale * ratio;
        if (!shownAt.smooth) assert.ok(Math.abs(devicePixels - Math.round(devicePixels)) < 1e-9, `${ratio} ${rendering}`);
        if (rendering === "sharp" && ratio >= 1) assert.equal(shownAt.smooth, false, `${ratio} sharp`);
      }
    }
  }
});

test("actual size in too small a space is one CSS pixel a pixel, so a zoom enlarges the screen in device pixels", () => {
  const small = (ratio, rendering) => screenScale(1440, 800, ratio, rendering, "actual");
  /* One CSS pixel a pixel: exact at whole ratios, drawn at the next whole multiple and reduced smoothly between them. */
  assert.deepEqual(small(1, "smooth"), shown(1, 1, false));
  assert.deepEqual(small(2, "smooth"), shown(1, 1, false));
  assert.deepEqual(small(1.5, "smooth"), shown(1, 2, true));
  assert.deepEqual(small(1.25, "smooth"), shown(1, 2, true));
  /* Zoomed out below one device pixel a CSS pixel: still one CSS pixel a pixel, reduced smoothly. */
  assert.deepEqual(small(0.5, "smooth"), shown(1, 1, true));
  /* Sharp: the whole device pixels one CSS pixel spans, rounded up. */
  assert.deepEqual(small(1.5, "sharp"), shown(2 / 1.5, 1, false));
  assert.deepEqual(small(1.25, "sharp"), shown(2 / 1.25, 1, false));
  assert.deepEqual(small(2, "sharp"), shown(1, 1, false));
  assert.deepEqual(small(0.5, "sharp"), shown(1, 1, true));
  /* The device pixels the screen covers grow with the zoom: 1.5 times as many at 150%. */
  const at = (ratio) => small(ratio, "smooth").cssWidth * ratio;
  assert.equal(at(1.5) / at(1), 1.5);
  /* No space at all is the same floor. */
  for (const ratio of RATIOS) {
    for (const rendering of ["smooth", "sharp"])
      assert.deepEqual(screenScale(0, 0, ratio, rendering, "actual"), small(ratio, rendering), `${ratio} ${rendering}`);
  }
});

test("actual size shows the screen exactly as fit the window does wherever fit already shows one CSS pixel a pixel or more", () => {
  for (const ratio of RATIOS.filter((r) => r >= 1)) {
    for (const rendering of ["smooth", "sharp"]) {
      for (const [w, h] of [[2000, 1300], [1536, 1926], [10000, 5000], [1024 * 1.2, 1284 * 1.2]]) {
        const fitted = screenScale(w, h, ratio, rendering);
        if (fitted.scale < 1) continue;
        assert.deepEqual(screenScale(w, h, ratio, rendering, "actual"), fitted, `${ratio} ${rendering} ${w}x${h}`);
      }
    }
  }
});

test("a stored screen size is actual only when it says exactly actual, and fit otherwise", () => {
  assert.equal(storedScreenSize("actual"), "actual");
  assert.equal(storedScreenSize("fit"), "fit");
  for (const value of [null, "", "Actual", "zoom"]) assert.equal(storedScreenSize(value), "fit");
});

test("full screen fits the display whatever the screen size; out of it the user's size is in force", () => {
  for (const size of ["fit", "actual"]) {
    assert.equal(sizeInForce(size, false), size);
    assert.equal(sizeInForce(size, true), "fit");
  }
  /* A 1366 by 768 display, shorter than the screen: in full screen the screen is the display's height, not 963 rows. */
  const shown = screenScale(1366, 768, 1, "smooth", sizeInForce("actual", true));
  assert.equal(shown.cssHeight, 768);
  assert.ok(shown.cssWidth < 1366);
});

test("a stored rendering is sharp only when it says exactly sharp, and smooth otherwise", () => {
  assert.equal(storedRendering("sharp"), "sharp");
  assert.equal(storedRendering("smooth"), "smooth");
  for (const value of [null, "", "Sharp", "pixelated"]) assert.equal(storedRendering(value), "smooth");
});
