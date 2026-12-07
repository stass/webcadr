// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// The Inside view's pure parts (docs/inside-view.md 3.3, 4): the decoder of
// lm_observe's record over well-formed, truncated, cut and malformed
// records; the decayed counts (web/inside-profile.ts) by running time, with
// their bound and kept names; the timeline's counter rates modulo 2^32 and
// its breaks; and the checks of the watch and inside messages.
//
//   node --test tests/web/

import assert from "node:assert/strict";
import { readFileSync } from "node:fs";
import { test } from "node:test";
import { decodeSnapshot, InsideRecordError, Part, TYPE_NAMES } from "../../web/inside-record.ts";
import { FUNCTIONS_MAX, HALF_LIFE_MS, InsideProfile, MICRO_WORDS } from "../../web/inside-profile.ts";
import { Timeline } from "../../web/inside-timeline.ts";
import { checkInside, checkPageMessage } from "../../web/protocol.ts";
import { areasBody, countsBody, framesBody, functionBody, record } from "./inside-record.mjs";

const refused = (bytes, pattern) => assert.throws(() => decodeSnapshot(bytes), (e) => e instanceof InsideRecordError && pattern.test(e.message));

test("a record with the Function and Counts parts decodes field by field", () => {
  const s = decodeSnapshot(record({ 0: functionBody(), 1: countsBody() }));
  assert.equal(s.present, Part.FUNCTION | Part.COUNTS);
  assert.equal(s.probes, 3);
  assert.deepEqual(s.function, { kind: 16, address: 0o12330075, pc: 0o314,
    name: { status: "text", text: "LISTENER-LOOP", cut: false } });
  assert.deepEqual([...s.counts], Array.from({ length: 39 }, (_, n) => n + 1));
});

test("a name not resident, an absent name and an absent macro PC decode as such", () => {
  assert.deepEqual(decodeSnapshot(record({ 0: functionBody({ name: "not resident", pc: null }) })).function,
    { kind: 16, address: 0o12330075, pc: null, name: { status: "not resident" } });
  assert.deepEqual(decodeSnapshot(record({ 0: functionBody({ name: null }) })).function.name, { status: "absent" });
  assert.equal(decodeSnapshot(record({ 0: functionBody({ name: "X".repeat(64), nameCut: true }) })).function.name.cut, true);
});

test("a part the record does not hold, or holds cut, is null", () => {
  const s = decodeSnapshot(record({ 1: countsBody() }, { cut: Part.FUNCTION }));
  assert.equal(s.function, null);
  assert.equal(s.cut, Part.FUNCTION);
  assert.equal(decodeSnapshot(record({})).counts, null);
});

test("parts the decoder does not read are stepped over in their place", () => {
  const s = decodeSnapshot(record({ 1: countsBody(), 2: new Uint8Array(12), 4: new Uint8Array(4 * 41) }));
  assert.equal(s.counts.length, 39);
});

test("a truncated record is refused", () => {
  refused(new Uint8Array(12), /fewer than its head/);
  const whole = record({ 0: functionBody() });
  refused(whole.subarray(0, whole.length - 4), /not whole words within/);
  refused(record({ 0: functionBody() }, { length: 18 }), /not whole words/);
  refused(record({ 0: functionBody() }, { length: 20 }), /ends before part 0/);
});

test("malformed sections and fields are refused", () => {
  refused(record({ 0: functionBody() }, { present: Part.COUNTS }), /part 0's section stands where part 1's belongs/);
  refused(record({ 0: functionBody() }, { present: 1 << 7 }), /parts that do not exist/);
  refused(record({ 0: countsBody() }), /Function part holds 156 bytes/);
  refused(record({ 1: functionBody() }), /Counts part holds 88 bytes/);
  refused(record({ 1: countsBody() }, { present: Part.FUNCTION | Part.COUNTS }), /stands where part 0's belongs/);
  const long = record({ 0: functionBody() });
  new DataView(long.buffer).setUint32(16 + 8 + 20, 65, true);
  refused(long, /name's length 65/);
  const status = record({ 0: functionBody() });
  new DataView(status.buffer).setUint32(16 + 8 + 16, 3, true);
  refused(status, /name status 3/);
  const overrun = record({ 0: functionBody() });
  new DataView(overrun.buffer).setUint32(16 + 4, 4096, true);
  refused(overrun, /overruns the record/);
  const trailing = new Uint8Array(record({ 1: countsBody() }).length + 8);
  trailing.set(record({ 1: countsBody() }));
  new DataView(trailing.buffer).setUint32(0, trailing.length, true);
  refused(trailing, /past its last section/);
  refused(record({ 0: functionBody({ kind: 32 }) }), /5-bit type/);
});

test("the Frames part decodes a row per frame, and a cut part says so", () => {
  const rows = [0, 0o12330000 | 0o100 | 1, (0o177777 << 8) | 0o100 | 0o40, (0o777 << 8) | 0o100 | 0o20 | 5];
  const s = decodeSnapshot(record({ 5: framesBody(rows) }));
  assert.equal(s.present, Part.FRAMES);
  assert.deepEqual([...s.frames.rows], rows);
  assert.equal(s.frames.cut, false);
  assert.equal(decodeSnapshot(record({ 5: framesBody([]) }, { cut: Part.FRAMES })).frames.cut, true);
});

test("a truncated or malformed Frames part is refused", () => {
  refused(record({ 5: new Uint8Array(0) }), /fewer than its head/);
  refused(record({ 5: framesBody([1 << 6, 1 << 6]).slice(0, 8) }), /not its 2 rows/);
  refused(record({ 5: framesBody(Array(0o170001).fill(0)) }), /more than 61440/);
  refused(record({ 5: framesBody([1 << 7 | 1 << 6]) }), /frame 0's row/);
  refused(record({ 5: framesBody([1 << 24 | 1 << 6]) }), /frame 0's row/);
  refused(record({ 5: framesBody([1]) }), /frame 0's row/); /* a status without the valid bit */
});

test("the Areas part decodes each region's area and the areas' names", () => {
  const s = decodeSnapshot(record({ 6: areasBody({ regions: [0, 1, null, 0, 2],
    areas: [{ area: 0, name: "WORKING-STORAGE-AREA" }, { area: 1, name: "not resident" }, { area: 2, name: "X".repeat(64), cut: true }] }) }));
  assert.equal(s.present, Part.AREAS);
  assert.deepEqual(s.areas.regions, [0, 1, null, 0, 2]);
  assert.deepEqual([...s.areas.names], [[0, { status: "text", text: "WORKING-STORAGE-AREA", cut: false }],
    [1, { status: "not resident" }], [2, { status: "text", text: "X".repeat(64), cut: true }]]);
  assert.equal(decodeSnapshot(record({ 6: areasBody() }, { cut: Part.AREAS })).areas.cut, true);
});

test("a truncated or malformed Areas part is refused", () => {
  refused(record({ 6: new Uint8Array(4) }), /fewer than its head/);
  refused(record({ 6: areasBody().slice(0, 12) }), /fewer than its 4 rows/);
  refused(record({ 6: areasBody().slice(0, areasBody().length - 80) }), /not its 2 area rows/);
  refused(record({ 6: areasBody({ regions: Array(257).fill(null), areas: [] }) }), /more than 256/);
  refused(record({ 6: areasBody({ regions: [256], areas: [] }) }), /past the 256 areas/);
  refused(record({ 6: areasBody({ regions: [0], areas: [{ area: 1, name: null }] }) }), /area row 0 names area 1/);
  refused(record({ 6: areasBody({ regions: [0], areas: [{ area: 0, name: null }, { area: 0, name: null }] }) }), /area row 1 names area 0/);
  const flags = areasBody({ regions: [0], areas: [{ area: 0, name: null }] });
  new DataView(flags.buffer).setUint32(12 + 4, 2, true);
  refused(record({ 6: flags }), /flags 2 are not known/);
  const length = areasBody({ regions: [0], areas: [{ area: 0, name: null }] });
  new DataView(length.buffer).setUint32(12 + 12, 3, true);
  refused(record({ 6: length }), /does not fit its status/);
});

test("the type names follow the generated word table", () => {
  const table = readFileSync("include/lm/word_table.h", "utf8");
  const defined = [...table.matchAll(/^#define LM_DTP_(\w+) (\d+)$/gm)].map((m) => [Number(m[2]), m[1].toLowerCase().replaceAll("_", "-")]);
  assert.equal(defined.length, TYPE_NAMES.length);
  for (const [n, name] of defined) assert.equal(TYPE_NAMES[n], name);
});

const fn = (address, name = null) => ({ kind: 16, address, pc: 0, name: name === null ? { status: "absent" } : { status: "text", text: name, cut: false } });

test("weights decay by running time and not across a hold, and a function under a thousandth of the sum is dropped", () => {
  const p = new InsideProfile();
  p.functionSample(fn(1, "OLD"));
  for (let n = 0; n < 2000; n++) p.functionSample(fn(2, "HOT"));
  p.decay(); /* no running time: a hold */
  p.decay();
  assert.deepEqual(p.top(5).map((r) => [r.name, r.weight]), [["HOT", 2000], ["OLD", 1]]);
  p.ran(HALF_LIFE_MS);
  p.decay();
  assert.equal(p.top(5)[0].weight, 1000);
  /* OLD's half is under a thousandth of the sum: dropped. */
  assert.deepEqual(p.top(5).map((r) => r.name), ["HOT"]);
  assert.equal(p.samples, 2001);
  /* Ten minutes' running time: HOT's weight falls under the floor and the profile empties. */
  p.ran(600_000);
  p.decay();
  assert.deepEqual([p.top(5).length, p.now], [0, null]);
});

test("the function map holds at most its bound, dropping the lightest", () => {
  const p = new InsideProfile();
  p.functionSample(fn(0));
  p.functionSample(fn(0));
  for (let a = 1; a < 10_000; a++) p.functionSample(fn(a));
  assert.equal(p.functionCount, FUNCTIONS_MAX);
  assert.equal(p.top(1)[0].address, 0, "the heaviest stays");
});

test("a kept name stays for a reading with none and is replaced by a different one", () => {
  const p = new InsideProfile();
  p.functionSample(fn(7, "FIRST"));
  p.functionSample(fn(7));
  assert.equal(p.now.name, "FIRST");
  p.functionSample(fn(7, "SECOND"));
  assert.deepEqual(p.top(1).map((r) => [r.name, r.kind, r.weight]), [["SECOND", "fef-pointer", 3]]);
});

test("a missed slice and an absent Function part add to missed and to no function", () => {
  const p = new InsideProfile();
  p.functionSample(fn(7, "F"));
  p.missedSample();
  p.functionSample(null);
  assert.deepEqual([p.samples, p.missed, p.now, p.top(5).length], [3, 2, null, 1]);
});

test("micro-PC samples count by control-store word, the PROM apart, and none with no machine", () => {
  const p = new InsideProfile();
  p.microSample(0o1234);
  p.microSample(0o1234);
  p.microSample(0x4000 | 0o17);
  p.microSample(-1);
  assert.equal(p.micro[0o1234], 2);
  assert.equal(p.prom, 1);
  assert.equal(p.microWeights().length, MICRO_WORDS);
});

const counts = (value) => [{ name: "%COUNT-DISK-PAGE-READS", value }];

test("a counter that wraps between two readings gives the small positive rate", () => {
  const t = new Timeline();
  t.reading(0, counts(0xffff_fff0));
  t.reading(1000, counts(0x10));
  assert.deepEqual(t.series.get("%COUNT-DISK-PAGE-READS"), [{ at: 1000, rate: 0x20, joined: false }]);
});

test("the timeline keeps its points across a break, joins none over it, and takes the first reading after it as a level", () => {
  const t = new Timeline();
  t.reading(0, counts(0));
  t.reading(500, counts(10));
  t.reading(1000, counts(20));
  t.gap();
  t.reading(9000, counts(500));
  t.reading(9500, counts(510));
  assert.deepEqual(t.series.get("%COUNT-DISK-PAGE-READS").map((p) => [p.at, p.rate, p.joined]),
    [[500, 20, false], [1000, 20, true], [9500, 20, false]]);
  t.clear();
  assert.equal(t.series.size, 0);
});

test("the watch checker takes a null watch and a whole one, and refuses an unknown tab and a selection that is not a number", () => {
  assert.equal(checkPageMessage({ type: "watch", watch: null }).ok, true);
  assert.deepEqual(checkPageMessage({ type: "watch", watch: { tab: "lisp", selected: 0o12330075, slow: false } }),
    { ok: true, message: { type: "watch", watch: { tab: "lisp", selected: 0o12330075, slow: false } } });
  assert.equal(checkPageMessage({ type: "watch", watch: { tab: "hacks", selected: null, slow: false } }).ok, false);
  assert.equal(checkPageMessage({ type: "watch", watch: { tab: null, selected: "1", slow: false } }).ok, false);
  assert.equal(checkPageMessage({ type: "watch", watch: { tab: null, selected: 2 ** 32, slow: false } }).ok, false);
  assert.equal(checkPageMessage({ type: "watch", watch: { tab: null, selected: null } }).ok, false);
});

const inside = (more = {}) => ({ type: "inside", at: 1, samples: 3, weight: 1.5, missed: 0.5, micro: new Float32Array(MICRO_WORDS), prom: 0,
  now: null, functions: [{ address: 7, kind: "fef-pointer", name: "F", weight: 1 }], counts: counts(5), countsAt: 1,
  collector: { state: "unknown", progress: null, flipped: false, consed: 0, at: null, generation: null }, ...more });

test("the inside checker takes a well-formed message and refuses wrong weights, too many rows and bad counters", () => {
  assert.equal(checkInside(inside()), null);
  assert.match(checkInside(inside({ micro: new Float32Array(MICRO_WORDS - 1) })), /micro-PC weights/);
  assert.match(checkInside(inside({ micro: new Float32Array(MICRO_WORDS).fill(NaN) })), /not a weight/);
  assert.match(checkInside(inside({ functions: Array(33).fill(inside().functions[0]) })), /at most 32/);
  assert.match(checkInside(inside({ functions: [{ address: 7, kind: "x", name: 5, weight: 1 }] })), /at most 32/);
  assert.match(checkInside(inside({ counts: counts(-1) })), /counters/);
  assert.match(checkInside(inside({ collector: { state: "on" } })), /collector/);
  assert.match(checkInside(inside({ samples: 1.5 })), /sample count/);
});
