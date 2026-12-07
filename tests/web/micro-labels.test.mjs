// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// The microcode's routine names (web/micro-labels.ts, docs/inside-view.md
// 7.2): the shipped profile table parses and names a micro-PC by the label
// with the greatest address not above it; a table that is not microcode
// 323's, not ASCII, out of order, beyond the control store, malformed or
// over its bound is refused whole.
//
//   node --test tests/web/

import assert from "node:assert/strict";
import { readFileSync } from "node:fs";
import { test } from "node:test";
import { CONTROL_WORDS, LABELS_BYTES_MAX, LABELS_IDENTITY, MicroLabels, MicroLabelsError, octal } from "../../web/micro-labels.ts";

const shipped = readFileSync(new URL("../../profiles/100/ucode-labels.txt", import.meta.url));
const table = (...lines) => new TextEncoder().encode([LABELS_IDENTITY, "# a comment", ...lines, ""].join("\n"));

test("the shipped table parses and names words by the greatest label not above them", () => {
  const labels = MicroLabels.parse(shipped);
  assert.ok(labels.size > 2000, `${labels.size} labels`);
  assert.deepEqual(labels.routine(0), { name: "ZERO", start: 0, end: 1 });
  assert.equal(labels.nameOf(0o1), "BEG");
  assert.equal(labels.nameOf(0o5), "BEG+4");
  assert.equal(labels.nameOf(0o6), "PROM");
  assert.equal(labels.nameOf(0o24), "XWIPM");
  assert.equal(labels.nameOf(0o37), "XWIPM+13", "the offset is octal");
  /* The last label runs to the end of the control store. */
  assert.equal(labels.routine(CONTROL_WORDS - 1).end, CONTROL_WORDS);
  const routines = labels.routines();
  assert.equal(routines.length, labels.size);
  assert.ok(routines.every((r, n) => r.start < r.end && (n === 0 || r.start === routines[n - 1].end)), "the routines tile the store");
});

test("a small table names each word of its routines and the store's end", () => {
  const labels = MicroLabels.parse(table("00000 A", "00010 B-C", "37776 LAST"));
  assert.deepEqual([0, 7, 8, 9, 0o37775, 0o37776, 0o37777].map((pc) => labels.nameOf(pc)),
    ["A", "A+7", "B-C", "B-C+1", "B-C+37765", "LAST", "LAST+1"]);
});

test("a table that fails any check is refused whole", () => {
  const refused = (bytes, why) => assert.throws(() => MicroLabels.parse(bytes), MicroLabelsError, why);
  refused(new TextEncoder().encode("# Control-store labels of microcode 324:\n00000 A\n"), "another microload");
  refused(table(), "no labels");
  refused(table("00001 A"), "the first label is not at 0");
  refused(table("00000 A", "00010 B", "00010 C"), "a repeated address");
  refused(table("00000 A", "00010 B", "00004 C"), "a descending address");
  refused(table("00000 A", "40000 B"), "beyond the control store");
  refused(table("00000 A", "0010 B"), "four digits");
  refused(table("00000 A", "00010 B C"), "a space in a name");
  refused(table("00000 A", "00010 " + "N".repeat(65)), "a name over 64 characters");
  refused(table("00000 A", `00010 B${String.fromCharCode(0xe9)}`), "not ASCII");
  refused(table("00000 A", "00010 B\r"), "a control character");
  refused(table("00000 A", "# late", "00010 B"), "a comment among the labels");
  refused(table("00000 A", "00010 B", "", "00020 C"), "a blank line");
  refused(new Uint8Array(LABELS_BYTES_MAX + 1).fill(0x23), "over the bound");
});

test("a name that is markup is kept as its characters", () => {
  assert.equal(MicroLabels.parse(table("00000 <img/src=x>")).nameOf(1), "<img/src=x>+1");
});

test("addresses are written as five octal digits", () => {
  assert.deepEqual([0, 8, 0o37777].map(octal), ["00000", "00010", "37777"]);
});
