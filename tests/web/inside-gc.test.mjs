// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// The Inside view's Registers and Memory parts (docs/inside-view.md 3.3,
// 3.5, 7.3, 7.4, 13): the Collector and register decoders over well-formed,
// truncated and malformed records; the collector's derived state, flips,
// progress and consing; the flips on the timeline; the checks of the
// registers and regions in an inside message; the sampler's reading at the
// tail call's boundary; and Type it, which only its click types.
//
//   node --test tests/web/

import assert from "node:assert/strict";
import { readFileSync } from "node:fs";
import { test } from "node:test";
import { collectorView, spaceName } from "../../web/inside-collector.ts";
import { collectorText, frameCounts, frameText, GC_ON_FORM, MemoryView, regionGroups, spaceTotals } from "../../web/inside-memory.ts";
import { MICRO_WORDS } from "../../web/inside-profile.ts";
import { decodeSnapshot, InsideRecordError, Part } from "../../web/inside-record.ts";
import { bitDuty, octalOf, stackTopFirst } from "../../web/inside-regs.ts";
import { GC_WORK, Timeline, TIMELINE_MS } from "../../web/inside-timeline.ts";
import { COUNTER_LABELS } from "../../web/inside.ts";
import { flipsPath } from "../../web/inside-view.ts";
import { InsideSampler } from "../../web/inside.ts";
import { checkInside } from "../../web/protocol.ts";
import { areasBody, collectorBody, countsBody, framesBody, functionBody, macroBody, processorBody, record, regionBits } from "./inside-record.mjs";

const refused = (bytes, pattern) => assert.throws(() => decodeSnapshot(bytes), (e) => e instanceof InsideRecordError && pattern.test(e.message));

test("the Collector part decodes its flags, generation and rows", () => {
  const s = decodeSnapshot(record({ 2: collectorBody({ inhibited: true, flipReady: true, generation: 3,
    regions: [{ origin: 0, length: 0o400, bits: regionBits(0o12), free: 0o12, gc: 0 }, { origin: 0o1000, bits: regionBits(2, true), free: 5, gc: 2 }] }) }));
  assert.equal(s.present, Part.COLLECTOR);
  assert.deepEqual(s.collector, { inhibited: true, flipReady: true, generation: 3, regions: [
    { number: 0, origin: 0, length: 0o400, bits: regionBits(0o12), free: 0o12, gcPointer: 0 },
    { number: 1, origin: 0o1000, length: 0o400, bits: regionBits(2, true), free: 5, gcPointer: 2 }], cut: false });
  assert.equal(decodeSnapshot(record({ 2: collectorBody() }, { cut: Part.COLLECTOR })).collector.cut, true);
  assert.equal(spaceName(s.collector.regions[0].bits), "fixed");
  assert.equal(decodeSnapshot(record({ 2: collectorBody({ generation: null }) })).collector.generation, null);
});

test("a malformed Collector part is refused: short, wrong length, unknown flags, too many rows, wide fields", () => {
  refused(record({ 2: new Uint8Array(8) }), /fewer than its head/);
  refused(record({ 2: collectorBody({ regions: [{}] }).slice(0, 12 + 16) }), /not its 1 rows/);
  const flags = collectorBody();
  flags[0] = 8;
  refused(record({ 2: flags }), /flags/);
  const rows = collectorBody();
  new DataView(rows.buffer).setUint32(8, 257, true);
  refused(record({ 2: rows }), /more than 256/);
  refused(record({ 2: collectorBody({ regions: [{ free: 2 ** 25 }] }) }), /25-bit/);
  refused(record({ 2: collectorBody({ generation: 2 ** 25 }) }), /generation/);
});

test("the register parts decode by name and refuse a short body or a value wider than its register", () => {
  const s = decodeSnapshot(record({ 3: macroBody(), 4: processorBody() }));
  assert.deepEqual(s.macro.map((r) => r.name), ["LC", "interrupt control", "PDL pointer", "M-AP", "M-INST-BUFFER", "M-FLAGS", "A-QCSTKG", "frame"]);
  assert.equal(s.macro[0].value, 0o1002);
  assert.deepEqual(s.processor.registers.map((r) => [r.name, r.bits]).slice(0, 3), [["upc", 14], ["LC", 26], ["interrupt control", 32]]);
  assert.equal(s.processor.stack.length, 32);
  assert.equal(s.processor.stack[31], 31);
  refused(record({ 3: macroBody().slice(0, 28) }), /Macro registers part holds 28/);
  refused(record({ 4: processorBody().slice(0, 40) }), /Processor registers part/);
  refused(record({ 4: processorBody([0o40000, 0, 0, 0, 0, 0, 0, 0, 0]) }), /upc .* wider than 14 bits/);
  refused(record({ 3: macroBody([2 ** 26, 0, 0, 0, 0, 0, 0, 0]) }), /LC .* wider than 26/);
  refused(record({ 4: processorBody(undefined, Array(32).fill(2 ** 19)) }), /micro stack/);
});

test("a record with every part decodes, and one cut short of its last section is refused", () => {
  const whole = record({ 0: functionBody(), 1: countsBody(), 2: collectorBody({ regions: [{}] }), 3: macroBody(), 4: processorBody() });
  const s = decodeSnapshot(whole);
  assert.ok(s.function && s.counts && s.collector && s.macro && s.processor);
  refused(whole.slice(0, whole.length - 4), /length/);
});

/* A Collector reading for collectorView. */
const reading = ({ inhibited = false, flipReady = true, generation = 0, regions = [] } = {}) => ({
  inhibited, flipReady, generation, cut: false,
  regions: regions.map(({ type = 2, scavenge = false, free = 0, gc = 0, length = 0o1000 }, number) =>
    ({ number, origin: number * 0o1000, length, bits: regionBits(type, scavenge), free, gcPointer: gc })),
});

test("the collector's state is unknown with no reading, else off, idle or scavenging", () => {
  assert.equal(collectorView(null, null).state, "unknown", "no default to idle");
  assert.equal(collectorView(null, reading({ inhibited: true })).state, "off");
  assert.equal(collectorView(null, reading()).state, "idle");
  assert.equal(collectorView(null, reading({ flipReady: false })).state, "scavenging");
  assert.equal(collectorView(null, reading({ regions: [{ type: 1 }] })).state, "scavenging", "an old region is a collection in progress");
});

test("a flip is marked once when the generation changes, also with no change of state, never on consing", () => {
  const idle = reading({ regions: [{ type: 2, free: 10 }] });
  const busy = reading({ flipReady: false, generation: 1, regions: [{ type: 1, free: 10 }] });
  assert.equal(collectorView(idle, busy).flipped, true, "A 73 falls and an old region appears");
  assert.equal(collectorView(busy, busy).flipped, false, "the same reading again is not a second flip");
  assert.equal(collectorView(busy, reading({ flipReady: false, generation: 1, regions: [{ type: 1, free: 12 }] })).flipped, false);
  assert.equal(collectorView(idle, reading({ generation: 1, regions: [{ type: 2, free: 10 }] })).flipped, true, "the generation alone");
  const consing = reading({ regions: [{ type: 2, free: 10 }, { type: 2, free: 4 }] });
  assert.equal(collectorView(reading({ regions: [{ type: 2, free: 10 }, { type: 0 }] }), consing).flipped, false,
    "a free slot becoming new is not a flip");
  assert.equal(collectorView(null, busy).flipped, false, "a first reading has nothing to flip from");
});

test("progress counts the scavenge-enabled regions only, and consing ignores a free pointer that falls", () => {
  const view = collectorView(null, reading({ flipReady: false, regions: [
    { scavenge: true, free: 100, gc: 25 }, { scavenge: true, free: 100, gc: 75 }, { scavenge: false, free: 1000, gc: 0 }] }));
  assert.equal(view.progress, 0.5);
  assert.equal(collectorView(null, reading()).progress, null, "no progress while idle");
  const before = reading({ regions: [{ free: 10 }, { free: 50 }] });
  assert.equal(collectorView(before, reading({ regions: [{ free: 30 }, { free: 0 }] })).consed, 20);
  assert.equal(collectorView({ ...before, cut: true }, reading({ regions: [{ free: 30 }] })).consed, 0, "a cut reading conses nothing");
});

// Readings from the collector's flip run, I8 (profiles/100/evidence/
// machine-observe.md 4a), cut to the fields the flip and counter rules use:
// the flags, the generation number, the number of old-space regions and
// A 166/167. `from` names the run's file and line.
const I8 = new Map(JSON.parse(readFileSync(new URL("./i8-collector.json", import.meta.url), "utf8")).map((r) => [r.from, r]));
const i8 = (from, { generation = I8.get(from).generation, regions = [] } = {}) => {
  const r = I8.get(from);
  return reading({ inhibited: r.inhibited, flipReady: r.flipReady, generation,
    regions: [...Array.from({ length: r.old }, () => ({ type: 1 })), ...regions] });
};
const flipsOver = (readings) => readings.slice(1).filter((after, i) => collectorView(readings[i], after).flipped).length;

test("I8's flips are each marked once, the second also after a reading with a flip ready and old space remaining", () => {
  assert.equal(flipsOver(["p3.jsonl:2", "p3.jsonl:3", "p3.jsonl:4"].map((f) => i8(f))), 1);
  const second = ["p4.jsonl:16", "p4.jsonl:17", "p4.jsonl:18", "p4.jsonl:19"].map((f) => i8(f));
  assert.equal(second[1].flipReady && second[1].regions.length > 0, true, "A 73 is T and old space remains before the flip");
  assert.deepEqual(second.slice(1).map((after, i) => collectorView(second[i], after).flipped), [false, true, false]);
});

test("a reading between %GC-FLIP and the generation's increment does not mark the flip twice", () => {
  const window = i8("p3.jsonl:3", { generation: 0 });
  assert.equal(flipsOver([i8("p3.jsonl:2"), window, i8("p3.jsonl:3")]), 1);
  const unnumbered = (f) => i8(f, { generation: null });
  assert.equal(flipsOver([unnumbered("p3.jsonl:2"), unnumbered("p3.jsonl:3"), unnumbered("p3.jsonl:4")]), 1,
    "without a generation number, a collection coming to be in progress stands in");
  assert.equal(flipsOver([i8("p3.jsonl:2"), unnumbered("p3.jsonl:3")]), 1, "nor when one reading has none");
});

test("I8's free region becoming new between two readings of one generation is not a flip", () => {
  assert.deepEqual(I8.get("p4.jsonl:24").changes, ["107:free->new"]);
  assert.equal(collectorView(i8("p4.jsonl:23", { regions: [{ type: 0 }] }), i8("p4.jsonl:24", { regions: [{ type: 2, free: 4 }] })).flipped,
    false);
});

test("the GC work counters draw no point across I8's flip reset or the scavenger's 2^31 - 1, and none is joined over the hole", () => {
  const run = ["p4.jsonl:16", "p4.jsonl:17", "p4.jsonl:18", "p4.jsonl:19"].map((f) => I8.get(f));
  const t = new Timeline();
  for (const r of run) t.reading(r.ms, [{ name: "%COUNT-CONS-WORK", value: r.a166 }, { name: "%COUNT-SCAVENGER-WORK", value: r.a167 }]);
  const [p16, p17, p18, p19] = run;
  const rate = (a, b, key) => (b[key] - a[key]) / ((b.ms - a.ms) / 1000);
  assert.deepEqual(t.series.get("%COUNT-CONS-WORK"),
    [{ at: p17.ms, rate: rate(p16, p17, "a166"), joined: false }, { at: p19.ms, rate: rate(p18, p19, "a166"), joined: false }]);
  assert.deepEqual(t.series.get("%COUNT-SCAVENGER-WORK"), [{ at: p19.ms, rate: rate(p18, p19, "a167"), joined: false }]);
  const done = new Timeline();
  for (const [at, value] of [[0, 10], [1000, 20], [2000, 2 ** 31 - 1], [3000, 2 ** 31 + 5], [4000, 2 ** 31 + 15]]) done.reading(at, [{ name: "%COUNT-SCAVENGER-WORK", value }]);
  assert.deepEqual(done.series.get("%COUNT-SCAVENGER-WORK"), [{ at: 1000, rate: 10, joined: false }, { at: 4000, rate: 10, joined: false }],
    "2^31 - 1 at either end gives no point, and the point after the hole is not joined");
  assert.deepEqual(GC_WORK.filter((name) => ![...COUNTER_LABELS.values()].includes(name)), [], "the counters as the page names them");
});

test("the GC work counters draw no point over an interval in which the generation number changed", () => {
  const t = new Timeline();
  const work = (value) => [{ name: "%COUNT-CONS-WORK", value }, { name: "%COUNT-SCAVENGER-WORK", value }, { name: "other", value }];
  /* The flip reset both to 0 and they climbed past where they were within the interval: only the generation tells. */
  t.reading(0, work(100), { generation: 1 });
  t.reading(1000, work(200), { generation: 1 });
  t.reading(2000, work(500), { generation: 2 });
  t.reading(3000, work(600), { generation: 2 });
  t.reading(4000, work(700), { generation: null });
  for (const name of GC_WORK)
    assert.deepEqual(t.series.get(name), [{ at: 1000, rate: 100, joined: false }, { at: 3000, rate: 100, joined: false },
      { at: 4000, rate: 100, joined: true }], `${name}: no point at 2000, and an unread generation draws one`);
  assert.equal(t.series.get("other").length, 4, "another counter is not affected");
});

test("the timeline keeps the flips on its axis, prunes old ones and clears them for a new machine", () => {
  const t = new Timeline();
  t.flip(1000);
  t.flip(2000);
  assert.deepEqual(t.flips, [1000, 2000]);
  assert.equal(flipsPath(t.flips, 1500, 2500, 100, 50), "M50.0 0V50");
  t.flip(2000 + TIMELINE_MS);
  assert.deepEqual(t.flips, [2000, 2000 + TIMELINE_MS]);
  t.clear();
  assert.deepEqual(t.flips, []);
});

test("the micro-PC's lamps glow by duty; the micro stack reads top first; values are octal", () => {
  const weights = new Float32Array(MICRO_WORDS);
  weights[1] = 3;
  weights[3] = 1;
  const duty = bitDuty(weights);
  assert.equal(duty[0], 1);
  assert.equal(duty[1], 0.25);
  assert.equal(duty[2], 0);
  assert.deepEqual(stackTopFirst([10, 11, 12, 13], 1), [11, 10, 13, 12]);
  assert.equal(octalOf(0o17, 14), "00017");
});

const base = (more = {}) => ({ type: "inside", at: 1, samples: 3, weight: 1, missed: 0, micro: new Float32Array(MICRO_WORDS), prom: 0,
  now: null, functions: [], counts: [], countsAt: null,
  collector: { state: "off", progress: null, flipped: false, consed: 0, at: 1, generation: 0 }, ...more });
const board = { at: 1, rows: [{ name: "LC", bits: 26, value: 0o1002 }] };
const region = { number: 1, origin: 0o1000, length: 0o400, free: 0o12, scavenged: 0, space: "new", area: null, areaName: null };

test("the inside checker takes registers and regions and refuses malformed ones", () => {
  assert.equal(checkInside(base({ registers: { macro: board, processor: { ...board, stack: Array(32).fill(0) } }, regions: [region] })), null);
  assert.match(checkInside(base({ registers: { macro: { at: 1, rows: [{ name: "LC", bits: 26, value: 2 ** 26 }] }, processor: null } })), /registers/);
  assert.match(checkInside(base({ registers: { macro: null, processor: { ...board, stack: Array(31).fill(0) } } })), /registers/);
  assert.match(checkInside(base({ regions: Array(257).fill(region) })), /regions/);
  assert.match(checkInside(base({ regions: [{ ...region, free: -1 }] })), /regions/);
  assert.equal(checkInside(base({ regions: [{ ...region, area: 0o377, areaName: "WORKING-STORAGE-AREA" }], areasAt: 1 })), null);
  assert.match(checkInside(base({ regions: [{ ...region, area: 0o400 }] })), /regions/, "an area number past the tables");
  assert.match(checkInside(base({ regions: [{ ...region, area: "A" }] })), /regions/, "an area name where its number goes");
  assert.match(checkInside(base({ areasAt: 1 })), /areas' time/, "an Areas time without regions");
  assert.match(checkInside(base({ frames: new Uint32Array(1), framesAt: 1 })), /frames' cut/, "frames without their cut status");
  assert.match(checkInside(base({ collector: { state: "off", progress: null, flipped: false, consed: 0, at: "now" } })), /collector/);
});

test("the space table sums words used and free by type, in the legend's order", () => {
  const totals = spaceTotals([region, { ...region, number: 2, space: "static", free: 0o400 }, { ...region, number: 3 }]);
  assert.deepEqual(totals.map((t) => [t.space, t.regions, t.used, t.free]), [["new", 2, 20, 2 * (0o400 - 0o12)], ["static", 1, 0o400, 0]]);
  assert.equal(collectorText({ state: "unknown" }), null);
  assert.equal(collectorText({ state: "scavenging", progress: 0.42 }), "GC scavenging 42%");
});

/* A stand-in for the elements MemoryView draws into. */
function fakeElements() {
  const element = () => ({ hidden: false, textContent: "", style: { width: "" }, classList: { toggle() {} }, replaceChildren() {} });
  return { state: element(), lamp: element(), offer: element(), typeIt: { onclick: null }, progress: element(), progressBar: element(),
    progressText: element(), regions: element(), spaces: element(), counters: element(), railLine: element(), railText: element(),
    pageMap: { width: 0, height: 0, title: "", addEventListener() {}, getContext: () => null }, pageLegend: element() };
}

test("regions group by area number under its name where their first region falls, an unread area alone", () => {
  const region = (number, area, areaName = null) =>
    ({ number, origin: number * 0o1000, length: 0o400, free: 0, scavenged: 0, space: "new", area, areaName });
  const groups = regionGroups([region(0, 0, "A"), region(1, null), region(2, 2, "A"), region(3, 0, "A"), region(4, null), region(5, 0o47)]);
  assert.deepEqual(groups.map((g) => [g.title, g.regions.map((r) => r.number)]),
    [["A", [0, 3]], [null, [1]], ["A", [2]], [null, [4]], ["area 47", [5]]], "two areas of one name stay apart; a nameless area by number");
});

test("the page map counts each frame once by its state and names a frame's status, age and page", () => {
  const rows = [0, (0o177777 << 8) | 0o100, (0o123 << 8) | 0o100 | 0o40 | 0o10 | 1, (0o124 << 8) | 0o100 | 2, (0o125 << 8) | 0o100 | 7];
  const { counts, dirty } = frameCounts(rows);
  assert.equal(counts.reduce((sum, c) => sum + c.frames, 0), rows.length);
  assert.deepEqual(counts.filter((c) => c.frames > 0).map((c) => [c.state, c.frames]),
    [["normal", 1], ["flushable", 1], ["free", 1], ["other", 1], ["no entry", 1]]);
  assert.equal(dirty, 1);
  assert.equal(frameText(2, rows[2]), "frame 2: normal, age 1, virtual page 123, dirty");
  assert.equal(frameText(0o10, rows[1]), "frame 10: free");
  assert.equal(frameText(0, 0), "frame 0: no entry");
});

test("Type it is shown only while the collector is off, types (si:gc-on) once when pressed, and drawing never types", () => {
  const typed = [];
  const elements = fakeElements();
  const view = new MemoryView({ createElement: () => ({}) }, elements, () => typed.push(GC_ON_FORM));
  for (const state of ["unknown", "off", "idle", "scavenging"]) {
    view.update(base({ collector: { state, progress: null, flipped: false, consed: 0, at: 1, generation: 0 } }));
    view.drawTab();
    view.drawRail();
    assert.equal(elements.offer.hidden, state !== "off", state);
  }
  assert.deepEqual(typed, [], "drawing typed nothing");
  elements.typeIt.onclick();
  assert.deepEqual(typed, ["(si:gc-on)"]);
});

test("the sampler reads the message's parts once, at the tail call's boundary, and carries a part over when absent", async () => {
  let clock = 0;
  const asked = [];
  let parts = {};
  const memory = new WebAssembly.Memory({ initial: 1 });
  const core = {
    memory, lm_alloc: () => 64, lm_micro_pc: () => 0o166,
    lm_observe(want, selected, out) {
      asked.push(want);
      const bytes = record(Object.fromEntries(Object.entries(parts).filter(([p]) => want & (1 << Number(p)))));
      new Uint8Array(memory.buffer, out, bytes.length).set(bytes);
      return bytes.length;
    },
  };
  const posted = [];
  const table = { find: () => null, area: (n) => (n === 1 ? "TABLE-AREA" : n === 0 ? "NOT-USED" : null) };
  const sampler = new InsideSampler(core, () => clock, (m) => posted.push(m), (t) => assert.fail(t), async () => table);
  const collector = collectorBody({ regions: [{ bits: regionBits(2), free: 4 }, { bits: regionBits(0) }, { bits: regionBits(2) }] });
  parts = { 0: functionBody(), 1: countsBody(), 2: collector, 3: macroBody(), 4: processorBody(), 5: framesBody([0, (1 << 6) | 1]),
    6: areasBody({ regions: [0, 1, 1], areas: [{ area: 0, name: "WORKING-STORAGE-AREA" }, { area: 1, name: null }] }) };
  sampler.setWatch({ tab: "memory", selected: null, slow: false });
  assert.equal(posted.length, 1);
  assert.equal(posted[0].collector.state, "off");
  assert.deepEqual(posted[0].regions.map((r) => [r.number, r.space, r.area, r.areaName]),
    [[0, "new", 0, "WORKING-STORAGE-AREA"], [2, "new", 1, null]], "free slots are not drawn; the table is not fetched yet");
  assert.deepEqual([[...posted[0].frames], posted[0].framesAt, posted[0].framesCut, posted[0].areasAt], [[0, (1 << 6) | 1], 0, false, 0],
    "the Frames reading, its time and cut status, and the Areas reading's time");
  await Promise.resolve();
  assert.equal(checkInside(posted[0]), null);
  clock = 300;
  asked.length = 0;
  sampler.tailEnded("boundary");
  sampler.sliceEnded(10);
  assert.deepEqual(asked, [Part.FUNCTION | Part.COUNTS | Part.COLLECTOR], "one reading at the boundary, none at the slice's end");
  assert.equal(posted.length, 2);
  assert.deepEqual(posted[1].regions.map((r) => r.areaName), ["WORKING-STORAGE-AREA", "TABLE-AREA"],
    "the reading's name wins; the table names an area the reading could not");
  /* A missed slice: the parts that need a boundary are absent where the machine stands, and carry over. */
  clock = 600;
  parts = { 1: countsBody() };
  sampler.tailEnded("budget");
  sampler.sliceEnded(10);
  assert.equal(posted[2].collector.state, "off");
  assert.equal(posted[2].collector.at, 300, "the collector's reading carried over with its time");
  /* Areas and Frames are throttled apart: an Areas reading without Frames is not asked for again within a second. */
  clock = 1100;
  asked.length = 0;
  parts = { 0: functionBody(), 1: countsBody(), 2: collector, 6: areasBody({ regions: [0, 1, 1] }) };
  sampler.tailEnded("boundary");
  sampler.sliceEnded(10);
  clock = 1400;
  sampler.tailEnded("boundary");
  sampler.sliceEnded(10);
  const read = Part.FUNCTION | Part.COUNTS | Part.COLLECTOR;
  assert.deepEqual(asked, [read | Part.FRAMES | Part.AREAS, read | Part.FRAMES]);
  assert.equal(posted.at(-1).areasAt, 1100);
  /* The Registers tab: the processor's registers at a chunk's BUDGET stop, the macro machine's at the boundary. */
  parts = { 0: functionBody(), 1: countsBody(), 2: collectorBody(), 3: macroBody(), 4: processorBody() };
  sampler.setWatch({ tab: "registers", selected: null, slow: false });
  clock = 1700;
  asked.length = 0;
  sampler.chunkEnded();
  sampler.tailEnded("boundary");
  sampler.sliceEnded(10);
  assert.deepEqual(asked, [Part.PROCESSOR_REGISTERS, Part.FUNCTION | Part.COUNTS | Part.COLLECTOR | Part.MACRO_REGISTERS]);
  const last = posted.at(-1);
  assert.equal(last.registers.macro.rows[0].name, "LC");
  assert.equal(last.registers.processor.rows[0].name, "upc");
  assert.equal(last.regions, undefined);
});
