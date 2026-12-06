// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// The pointer tracker (web/pointer.ts) against a simulated guest that
// scales the counts as profiles/100/evidence/mouse-position.md (Scaling)
// gives it: a speed per axis, the default factor tables (gains 1/3 to
// 8/3 in X, 0.3 to 2.4 in Y), the kept fraction, the one-pixel
// hysteresis, and Lisp's clamp of the position to the sheet. The guest
// reads the board's counters once a 60 Hz frame, between the slices the
// tracker observes.

import assert from "node:assert/strict";
import { test } from "node:test";
import { MAX_COUNTS, PointerTracker, STALE_MS, STALL_READINGS, countsFor, fixnum } from "../../web/pointer.ts";

const X_FACTORS = [[80, 341], [120, 682], [180, 1024], [320, 1706], [16777215, 2730]];
const Y_FACTORS = [[80, 307], [120, 614], [180, 921], [320, 1536], [16777215, 2457]];
const signed12 = (v) => ((v & 0xfff) << 20) >> 20;
/* A fixnum word with tag bits set above the 25-bit pointer field, which the tracker must ignore. */
const word = (value) => ((0x5 << 27) | (value & 0x1ffffff)) >>> 0;

/* One axis of TRACK-MOUSE: the speed, the internal position and its fraction, and the external position. */
function axis(position, factors) {
  return { speed: 0, internal: 0, previous: 0, fraction: 0, position, factors };
}

function readAxis(a, d) {
  a.speed = (a.speed === 0 ? 0 : a.speed - Math.floor(a.speed / 16) - 1) + 4 * Math.abs(d);
  const factor = a.factors.find(([limit]) => limit > a.speed)[1];
  const total = d * factor + a.fraction;
  const move = Math.floor(total / 1024);
  a.fraction = total - move * 1024;
  a.internal += move;
  const change = a.internal - a.previous;
  if (Math.abs(change) >= 2) {
    a.position += change;
    a.previous = a.internal;
  }
}

/* A guest on a sheet of [0, width) by [0, height) (Lisp's clamp), its arrow at (x, y). */
function guest(x, y, { width = 768, height = 939, state = 1 } = {}) {
  const g = {
    x: axis(x, X_FACTORS), y: axis(y, Y_FACTORS), state, width, height,
    board: [0, 0], last: [0, 0], offered: [],
    offer(dx, dy) {
      g.offered.push([dx, dy]);
      g.board = [(g.board[0] + dy) & 0xfff, (g.board[1] + dx) & 0xfff];
    },
    /* TRACK-MOUSE's reading, then Lisp's clamp. */
    read() {
      const dy = signed12(g.board[0] - g.last[0]);
      const dx = signed12(g.board[1] - g.last[1]);
      g.last = [...g.board];
      readAxis(g.x, dx);
      readAxis(g.y, dy);
      g.x.position = Math.min(Math.max(g.x.position, 0), g.width - 1);
      g.y.position = Math.min(Math.max(g.y.position, 0), g.height - 1);
    },
    words: () => [word(g.state), word(g.x.position), word(g.y.position), g.last[0], g.last[1], g.board[0], g.board[1]],
    at: () => [g.x.position, g.y.position],
  };
  return g;
}

/*
 * Runs `slices` slices of 4 ms: at each slice end the tracker observes and
 * its correction is offered; the guest reads the counters once each 60 Hz
 * frame. Calls each(error) with the arrow's error after every slice.
 */
function run(tracker, g, { slices, from = 0, each = () => {} }) {
  let t = from;
  for (let n = 0; n < slices; n++) {
    const correction = tracker.observe(g.words(), t);
    if (correction !== null) g.offer(correction.dx, correction.dy);
    const tick = Math.floor(t / 16.667);
    t += 4;
    if (Math.floor(t / 16.667) !== tick && g.state !== 0) g.read();
    each(g.at());
  }
  return t;
}

test("fixnums are read by their 25-bit pointer field, bit 24 the sign, whatever the tag bits", () => {
  assert.equal(fixnum(word(767)), 767);
  assert.equal(fixnum(word(-3600)), -3600);
  assert.equal(fixnum(0xffffffff), -1);
  assert.equal(fixnum(0x01000000), -(2 ** 24));
});

test("a step is 3/8 of the error toward zero, at least a count past a pixel, at most MAX_COUNTS", () => {
  assert.deepEqual([0, 1, -1, 2, -2, 3, 8, -9, 700].map(countsFor), [0, 0, 0, 1, -1, 1, 3, -3, 262]);
  assert.equal(countsFor(5000), MAX_COUNTS);
  assert.equal(countsFor(-5000), -MAX_COUNTS);
});

for (const [name, start, goal] of [
  ["far, across the sheet", [760, 923], [5, 5]],
  ["far, to the far corner", [0, 0], [767, 938]],
  ["near", [400, 300], [403, 298]],
  ["near, two pixels on one axis", [400, 300], [402, 300]],
]) {
  test(`the arrow converges without overshoot from ${name}`, () => {
    const g = guest(...start);
    const tracker = new PointerTracker();
    tracker.target(...goal, 0);
    const signs = [Math.sign(goal[0] - start[0]), Math.sign(goal[1] - start[1])];
    const t = run(tracker, g, {
      slices: 400,
      each: ([x, y]) => {
        assert.ok(signs[0] * (goal[0] - x) >= -1 && signs[1] * (goal[1] - y) >= -1, `no overshoot: at ${x}, ${y}`);
      },
    });
    const [x, y] = g.at();
    assert.ok(Math.abs(goal[0] - x) <= 1 && Math.abs(goal[1] - y) <= 1, `within a pixel of ${goal}: at ${x}, ${y}`);
    assert.equal(tracker.busy(t), false, "the drive ended");
    assert.ok(g.offered.every(([dx, dy]) => Math.abs(dx) <= MAX_COUNTS && Math.abs(dy) <= MAX_COUNTS));
  });
}

test("from far the arrow closes most of the distance in a few frames", () => {
  const g = guest(760, 923);
  const tracker = new PointerTracker();
  tracker.target(5, 5, 0);
  run(tracker, g, { slices: 50 }); /* 200 ms */
  const [x, y] = g.at();
  assert.ok(x < 40 && y < 40, `near the target after 200 ms: at ${x}, ${y}`);
});

test("only a reading current at two chunk boundaries, the board's words the same at both, drives", () => {
  const tracker = new PointerTracker();
  tracker.target(500, 500, 0);
  const g = guest(100, 100);
  /* The first observation has no boundary before it. */
  assert.equal(tracker.observe(g.words(), 0), null);
  /* Outstanding counts: 552 and 553 differ from the board, so nothing is current. */
  g.offer(5, 0);
  for (let t = 1; t < 50; t++) assert.equal(tracker.observe(g.words(), t), null);
  g.read();
  assert.equal(tracker.observe(g.words(), 50), null, "matching at one boundary only");
  /* An event the guest has read between two matching boundaries changed the board's words: the later one is not current. */
  g.offer(1, 0);
  g.read();
  assert.equal(tracker.observe(g.words(), 51), null);
  assert.notEqual(tracker.observe(g.words(), 52), null, "matching at two boundaries, the words unchanged");
});

test("an event that leaves the board's words as they were is no event: nothing is outstanding", () => {
  const tracker = new PointerTracker();
  tracker.target(500, 100, 0);
  const g = guest(100, 100);
  tracker.observe(g.words(), 0);
  /* No motion and the same switches between two boundaries: the reading is current. */
  g.offer(0, 0);
  assert.deepEqual(tracker.observe(g.words(), 1), { dx: 150, dy: 0 });
});

test("an event cancelled after the guest read it is not taken for a current reading", () => {
  const tracker = new PointerTracker();
  tracker.target(500, 100, 0);
  const g = guest(100, 100);
  tracker.observe(g.words(), 0);
  const correction = tracker.observe(g.words(), 1);
  assert.notEqual(correction, null);
  g.offer(correction.dx, correction.dy);
  g.read();
  /* A queued relative event before the next boundary brings the board's words back. */
  g.offer(-correction.dx, -correction.dy);
  assert.equal(tracker.observe(g.words(), 2), null, "552 holds the words the guest read, not the board's");
});

test("a drive with no current reading for STALE_MS frees a waiting click and resumes with the next current reading", () => {
  const tracker = new PointerTracker();
  const g = guest(100, 100);
  tracker.target(500, 500, 0);
  g.offer(1, 0); /* not read while the host stalls */
  assert.equal(tracker.observe(g.words(), 0), null);
  assert.equal(tracker.busy(STALE_MS - 1), true);
  assert.equal(tracker.observe(g.words(), STALE_MS + 50), null);
  assert.equal(tracker.busy(STALE_MS + 50), false, "a click no longer waits for the arrow");
  g.read();
  assert.equal(tracker.observe(g.words(), STALE_MS + 60), null);
  assert.notEqual(tracker.observe(g.words(), STALE_MS + 61), null, "the drive resumes with no new place");
  assert.equal(tracker.busy(STALE_MS + 61), true);
  const t = run(tracker, g, { slices: 400, from: STALE_MS + 62 });
  assert.ok(Math.abs(g.at()[0] - 500) <= 1 && Math.abs(g.at()[1] - 500) <= 1, `at ${g.at()}`);
  assert.equal(tracker.busy(t), false);
});

test("while the guest tracks no cursor (state 0) nothing is sent", () => {
  const g = guest(100, 100, { state: 0 });
  const tracker = new PointerTracker();
  tracker.target(600, 600, 0);
  const t = run(tracker, g, { slices: 50 });
  assert.deepEqual(g.offered, []);
  assert.equal(tracker.busy(t), false);
});

test("a resting pointer does not undo the guest's warp", () => {
  const g = guest(100, 100);
  const tracker = new PointerTracker();
  tracker.target(300, 200, 0);
  const t = run(tracker, g, { slices: 300 });
  assert.equal(tracker.busy(t), false);
  const sent = g.offered.length;
  g.x.position = 700; /* MOUSE-WARP */
  g.y.position = 20;
  tracker.target(300, 200, t); /* the same place again */
  run(tracker, g, { slices: 100, from: t });
  assert.equal(g.offered.length, sent, "nothing sent");
  assert.deepEqual(g.at(), [700, 20]);
  assert.deepEqual(tracker.arrow, { x: 700, y: 20 }, "the arrow is still read");
});

test("an arrow held short of the target ends the drive after STALL_READINGS readings without progress", () => {
  /* A mouse sheet 400 wide: Lisp holds the arrow at 399 whatever is sent. */
  const g = guest(390, 100, { width: 400 });
  const tracker = new PointerTracker();
  tracker.target(700, 100, 0);
  const t = run(tracker, g, { slices: 600 });
  assert.equal(tracker.busy(t), false);
  assert.equal(g.at()[0], 399);
  assert.ok(g.offered.length <= STALL_READINGS + 3, `${g.offered.length} events sent`);
});

test("target and reading are clamped to the sheet before their difference", () => {
  const tracker = new PointerTracker();
  tracker.target(5000, -20, 0);
  /* A reading past the sheet's edge that Lisp has not clamped yet: 790 counts as 767. */
  const words = [word(1), word(790), word(0), 0, 0, 0, 0];
  tracker.observe(words, 0);
  assert.equal(tracker.observe(words, 1), null, "767 is the target's 767");
  assert.deepEqual(tracker.arrow, { x: 767, y: 0 });
});

test("malformed words drive nothing", () => {
  const tracker = new PointerTracker();
  tracker.target(10, 10, 0);
  for (const words of [null, [], [1, 2, 3]]) assert.equal(tracker.observe(words, 1), null);
});
