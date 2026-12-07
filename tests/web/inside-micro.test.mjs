// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// The Microcode tab's parts with no DOM (web/inside-micro.ts,
// docs/inside-view.md 6, 7.2, 8, 9): binning the control store for the
// rail's map, the logarithmic heat scale and its ramp, the image with a
// selected routine, the heaviest routines with and without names, the
// cell under a point, the map's cursor keys and axes, and the tab row's
// keys (web/inside-view.ts tabAfter).
//
//   node --test tests/web/

import assert from "node:assert/strict";
import { test } from "node:test";
import { binWords, cellAt, cellOrigin, columnLabels, cursorAfter, declinedList, declinedWords, DECLINED_SHOWN, heatColour, heatImage, heatLevel, hotRoutines,
  MAP_SIDE, rowLabels, tierCount, tierText } from "../../web/inside-micro.ts";
import { T1_WORDS_BYTES, T1_WORDS_MAGIC, T1Words } from "../../web/t1-words.ts";
import { tabAfter, VIEW_TABS } from "../../web/inside-view.ts";
import { CONTROL_WORDS, LABELS_IDENTITY, MicroLabels } from "../../web/micro-labels.ts";

const luminance = ([r, g, b]) => 0.2126 * r + 0.7152 * g + 0.0722 * b;

test("the rail's map sums four adjacent words a cell", () => {
  const words = new Float32Array(CONTROL_WORDS);
  words[0] = 1;
  words[3] = 2;
  words[4] = 5;
  words[CONTROL_WORDS - 1] = 7;
  const cells = binWords(words, 4);
  assert.equal(cells.length, 64 * 64);
  assert.deepEqual([cells[0], cells[1], cells[2], cells.at(-1)], [3, 5, 0, 7]);
  assert.equal(cells.reduce((a, b) => a + b), 15, "no weight is lost or doubled");
});

test("the heat scale is logarithmic over three decades, zero only for no weight", () => {
  assert.equal(heatLevel(0, 100), 0);
  assert.equal(heatLevel(5, 0), 0);
  assert.equal(heatLevel(100, 100), 1);
  assert.ok(Math.abs(heatLevel(10, 100) - 2 / 3) < 1e-9, "a tenth of the heaviest is a third down");
  assert.ok(Math.abs(heatLevel(1, 100) - 1 / 3) < 1e-9);
  assert.equal(heatLevel(1e-9, 100), heatLevel(1e-6, 100), "far under the scale both sit at its floor");
  assert.ok(heatLevel(1e-9, 100) > 0, "any weight is seen");
});

test("the ramp runs from the paper to the latched key's ink, darker at every step", () => {
  assert.deepEqual(heatColour(0), [0xf6, 0xf4, 0xec]);
  assert.deepEqual(heatColour(1), [0x3b, 0x2a, 0x10]);
  const levels = Array.from({ length: 101 }, (_, n) => n / 100);
  const lums = levels.map((l) => luminance(heatColour(l)));
  assert.ok(lums.every((l, n) => n === 0 || l <= lums[n - 1]), "luminance never rises with heat");
});

test("the image is one opaque pixel a cell; a selected routine keeps its heat and the rest fades", () => {
  const cells = [0, 10, 100, 0];
  const plain = new Uint8ClampedArray(16);
  heatImage(cells, plain, null);
  assert.deepEqual([...plain.subarray(0, 4)], [0xf6, 0xf4, 0xec, 255]);
  assert.deepEqual([...plain.subarray(8, 12)], [0x3b, 0x2a, 0x10, 255]);
  assert.ok([3, 7, 11, 15].every((n) => plain[n] === 255));
  const selected = new Uint8ClampedArray(16);
  heatImage(cells, selected, { from: 1, to: 2 });
  assert.deepEqual([...selected.subarray(4, 8)], [...plain.subarray(4, 8)], "the routine's cell keeps its colour");
  assert.notDeepEqual([...selected.subarray(8, 12)], [...plain.subarray(8, 12)], "a cell outside it fades");
});

const labels = MicroLabels.parse(new TextEncoder().encode(
  [LABELS_IDENTITY, "00000 ZERO", "00010 HOT", "00020 WARM", "00100 COLD", ""].join("\n")));

test("the heaviest routines sum their words, heaviest first, named from the labels", () => {
  const words = new Float32Array(CONTROL_WORDS);
  words[0o10] = 3;
  words[0o17] = 4;
  words[0o20] = 5;
  words[0o200] = 1;
  assert.deepEqual(hotRoutines(words, labels, 16), [
    { label: "HOT", start: 0o10, end: 0o20, weight: 7 },
    { label: "WARM", start: 0o20, end: 0o100, weight: 5 },
    { label: "COLD", start: 0o100, end: CONTROL_WORDS, weight: 1 },
  ]);
  assert.equal(hotRoutines(words, labels, 1).length, 1, "the list is cut at n");
});

test("without names the heaviest routines are runs of adjacent words with weight, named by their addresses", () => {
  const words = new Float32Array(CONTROL_WORDS);
  words[0o10] = 1;
  words[0o11] = 1;
  words[0o12] = 1;
  words[0o40] = 2;
  words[CONTROL_WORDS - 1] = 0.5;
  assert.deepEqual(hotRoutines(words, null, 16), [
    { label: "00010-00012", start: 0o10, end: 0o13, weight: 3 },
    { label: "00040", start: 0o40, end: 0o41, weight: 2 },
    { label: "37777", start: CONTROL_WORDS - 1, end: CONTROL_WORDS, weight: 0.5 },
  ]);
  assert.deepEqual(hotRoutines(new Float32Array(CONTROL_WORDS), null, 16), [], "no samples, no routines");
});

test("a point names the cell under it, and none outside the map", () => {
  assert.equal(cellAt(0, 0, 512, 512, MAP_SIDE), 0);
  assert.equal(cellAt(511.9, 0, 512, 512, MAP_SIDE), 127);
  assert.equal(cellAt(4, 4, 512, 512, MAP_SIDE), 129);
  assert.equal(cellAt(511.9, 511.9, 512, 512, MAP_SIDE), CONTROL_WORDS - 1);
  assert.equal(cellAt(-1, 0, 512, 512, MAP_SIDE), null);
  assert.equal(cellAt(0, 512, 512, 512, MAP_SIDE), null);
});

test("the map's cursor moves a word or a row and stops at the store's ends", () => {
  assert.equal(cursorAfter(5, "ArrowRight"), 6);
  assert.equal(cursorAfter(5, "ArrowDown"), 5 + MAP_SIDE);
  assert.equal(cursorAfter(5, "ArrowUp"), 0);
  assert.equal(cursorAfter(0, "ArrowLeft"), 0);
  assert.equal(cursorAfter(CONTROL_WORDS - 2, "ArrowDown"), CONTROL_WORDS - 1);
  assert.equal(cursorAfter(77, "Home"), 0);
  assert.equal(cursorAfter(77, "End"), CONTROL_WORDS - 1);
  assert.equal(cursorAfter(77, "a"), null);
});

test("the map's axes label every 16th row by its octal first address and every 32nd column by its offset", () => {
  assert.deepEqual(rowLabels().map((l) => l.text), ["00000", "04000", "10000", "14000", "20000", "24000", "30000", "34000"]);
  assert.deepEqual(rowLabels().map((l) => l.at), [0, 0.125, 0.25, 0.375, 0.5, 0.625, 0.75, 0.875]);
  assert.deepEqual(columnLabels().map((l) => l.text), ["+0", "+40", "+100", "+140"]);
});

test("the tab row's keys: Left and Right move and wrap, Home and End go to the ends, others do nothing", () => {
  assert.deepEqual(VIEW_TABS, ["lisp", "microcode", "registers", "memory", "speed"]);
  assert.equal(tabAfter("lisp", "ArrowRight"), "microcode");
  assert.equal(tabAfter("microcode", "ArrowRight"), "registers");
  assert.equal(tabAfter("memory", "ArrowRight"), "speed");
  assert.equal(tabAfter("speed", "ArrowRight"), "lisp");
  assert.equal(tabAfter("lisp", "ArrowLeft"), "speed");
  assert.equal(tabAfter("microcode", "Home"), "lisp");
  assert.equal(tabAfter("lisp", "End"), "speed");
  assert.equal(tabAfter("lisp", "Enter"), null);
});

/* A compiled-word set for an all-zero digest with the given words compiled. */
function compiledSet(words) {
  const bytes = new Uint8Array(T1_WORDS_BYTES);
  bytes.set(Array.from(T1_WORDS_MAGIC, (c) => c.charCodeAt(0)));
  for (const word of words) bytes[T1_WORDS_MAGIC.length + 32 + (word >>> 3)] |= 1 << (word & 7);
  return T1Words.parse(bytes, "0".repeat(64));
}

/* A compiled-word set with every word compiled but the given ones. */
const allBut = (declined) =>
  compiledSet(Array.from({ length: 16384 }, (_, word) => word).filter((word) => !declined.includes(word)));

test("the declined words are those the set does not hold, in address order", () => {
  assert.deepEqual(declinedWords(allBut([0o37777, 5, 0o1234])), [5, 0o1234, 0o37777]);
  assert.deepEqual(declinedWords(allBut([])), []);
  assert.equal(declinedWords(compiledSet([])).length, 16384);
});

test("a word's outline stands at its cell's corner as percentages of the map", () => {
  assert.deepEqual(cellOrigin(0), { left: 0, top: 0 });
  assert.deepEqual(cellOrigin(0o200 * 3 + 0o17), { left: (15 / 128) * 100, top: (3 / 128) * 100 });
  assert.deepEqual(cellOrigin(0o37777), { left: (127 / 128) * 100, top: (127 / 128) * 100 });
});

test("the list names the declined words with their routines when the labels are loaded, and caps its length", () => {
  const labels = MicroLabels.parse(new TextEncoder().encode([LABELS_IDENTITY, "00000 START", "00010 NEXT", ""].join("\n")));
  assert.equal(declinedList([], null), "Run by the emulator: no words.");
  assert.equal(declinedList([0o5], null), "Run by the emulator: 1 word: 00005");
  assert.equal(declinedList([0o5, 0o13], labels), "Run by the emulator: 2 words: 00005 START+5, 00013 NEXT+3");
  const many = Array.from({ length: DECLINED_SHOWN + 3 }, (_, n) => n);
  const text = declinedList(many, null);
  assert.match(text, new RegExp(`^Run by the emulator: ${many.length} words: `));
  assert.ok(text.endsWith(", and 3 more"), text);
});

test("the readout names a word's tier and the count line counts the compiled words", () => {
  const words = compiledSet([3, 4, 0o37777]);
  assert.equal(tierText(words, 3), "compiled by T1");
  assert.equal(tierText(words, 5), "run by the emulator");
  assert.equal(tierCount(words), "T1 compiles 3 of 16384 words.");
});
