// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// The Lisp tab's listing (docs/inside-view.md 3.3, 4.2, 7.1): the Listing
// part's decoder and its refusals, the profile's weights by macro PC, the
// sampler's listing message, the page's check of it, the watch's selection
// and the view's rows and pin.

import assert from "node:assert/strict";
import { test } from "node:test";
import { HALF_LIFE_MS, InsideProfile, MICRO_WORDS } from "../../web/inside-profile.ts";
import { ListingView, listingRows, pinMoved } from "../../web/inside-listing.ts";
import { decodeSnapshot, InsideRecordError, Part } from "../../web/inside-record.ts";
import { shareText, watchFor } from "../../web/inside-view.ts";
import { InsideSampler } from "../../web/inside.ts";
import { checkInside } from "../../web/protocol.ts";
import { collectorBody, countsBody, functionBody, listingBody, record } from "./inside-record.mjs";

const refused = (bytes, pattern) => assert.throws(() => decodeSnapshot(bytes), (e) => e instanceof InsideRecordError && pattern.test(e.message));

/* A copy of `body` with the word at byte `at` set to `value`. */
const patched = (body, at, value) => {
  const copy = body.slice();
  new DataView(copy.buffer).setUint32(at, value >>> 0, true);
  return copy;
};

test("the Listing part decodes its head, name and lines, and a cut part or a cut name says so", () => {
  const { listing } = decodeSnapshot(record({ 7: listingBody() }));
  assert.deepEqual(listing, {
    address: 0o12330075, name: { status: "text", text: "LISTENER-LOOP", cut: false }, end: "complete", startPc: 0o20, limitPc: 0o24,
    lines: [{ pc: 0o20, next: 0o21, text: "20  PUSH FEF|6" }, { pc: 0o21, next: 0o23, text: "21  CALL D-PDL FEF|7" },
      { pc: 0o23, next: 0o24, text: "23  RETURN" }], cut: false,
  });
  const cut = decodeSnapshot(record({ 7: listingBody({ nameCut: true, end: 3 }) }, { cut: Part.LISTING })).listing;
  assert.deepEqual([cut.cut, cut.name.cut, cut.end], [true, true, "truncated"]);
  assert.deepEqual(decodeSnapshot(record({ 7: listingBody({ name: "not resident", end: 1 }) })).listing.name, { status: "not resident" });
  const none = decodeSnapshot(record({ 7: listingBody({ end: 2, startPc: 0, limitPc: 0, lines: [] }) })).listing;
  assert.deepEqual([none.end, none.lines], ["not a FEF", []]);
});

test("a malformed Listing part is refused: short, unknown end or flags, bad PCs, too many rows, bad rows or next PCs, bytes past them", () => {
  const body = listingBody();
  refused(record({ 7: body.slice(0, 92) }), /fewer than its head/);
  refused(record({ 7: patched(body, 8, 4) }), /end 4 is not known/);
  refused(record({ 7: patched(body, 4, 2) }), /flags 2/);
  refused(record({ 7: patched(body, 12, 0o31) }), /are not a FEF's code/);
  refused(record({ 7: patched(patched(body, 16, 2 ** 26), 12, 0) }), /are not a FEF's code/);
  refused(record({ 7: patched(body, 92, 513) }), /513 rows, more than 512/);
  refused(record({ 7: listingBody({ end: 2, startPc: 0, limitPc: 0 }) }), /not a FEF has rows/);
  refused(record({ 7: listingBody({ end: 2, lines: [] }) }), /not a FEF has rows/);
  refused(record({ 7: body.slice(0, 124 + 8) }), /ends before row 1/);
  refused(record({ 7: patched(body, 104, 0) }), /row 0's length 0/);
  refused(record({ 7: patched(body, 104, 257) }), /row 0's length 257/);
  refused(record({ 7: patched(body, 104, 80) }), /row 0's length 80/);
  refused(record({ 7: patched(body, 124, 0o20) }), /row 1's PC 16 is out of order/);
  refused(record({ 7: patched(body, 96, 0o17) }), /row 0's PC 15 is out of order or outside/);
  refused(record({ 7: listingBody({ lines: [[0o30, 0o31, "30  RETURN"]] }) }), /row 0's PC 24/);
  /* A row's next PC is past its PC and within the code, and the next row starts at or after it. */
  refused(record({ 7: patched(body, 100, 0o20) }), /row 0's next PC 16 is not past its PC/);
  refused(record({ 7: patched(body, 100, 0o31) }), /row 0's next PC 25 is not past its PC within the code/);
  refused(record({ 7: listingBody({ lines: [[0o20, 0o22, "20  A"], [0o21, 0o22, "21  B"]] }) }), /row 1's PC 17 is out of order/);
  refused(record({ 7: listingBody({ lines: [[0o20, 0o21, "20  A"], [0o22, 0o23, "22  B"]] }) }), /row 1's PC 18 is out of order/);
  refused(record({ 7: listingBody({ lines: [[0o20, 0o21, "20  \u0007"]] }) }), /not printable/);
  refused(record({ 7: listingBody({ lines: [[0o20, 0o21, `20  ${String.fromCharCode(0xe9)}`]] }) }), /not printable/);
  /* An instruction is one or two halfwords (include/lm/fef.h LM_FEF_ETRUNCATED); a listing that ends complete reaches the limit PC unless cut. */
  refused(record({ 7: listingBody({ lines: [[0o20, 0o24, "20  A"]] }) }), /row 0's extent 4 halfwords is more than 2/);
  const short = listingBody({ lines: [[0o20, 0o21, "20  A"]] });
  refused(record({ 7: short }), /complete listing ends at PC 17, not at its limit PC 20/);
  assert.equal(decodeSnapshot(record({ 7: short }, { cut: Part.LISTING })).listing.lines.length, 1, "a cut listing may stop short");
  assert.equal(decodeSnapshot(record({ 7: listingBody({ end: 1, lines: [[0o20, 0o21, "20  A"]] }) })).listing.end, "not read");
  const past = new Uint8Array(body.length + 4);
  past.set(body);
  refused(record({ 7: past }), /4 bytes past its rows/);
});

const sample = (address, pc) => ({ kind: 16, address, pc, name: { status: "absent" } });

test("every sampled function keeps a weight per macro PC, decaying with it, and a PC weight under the floor is dropped", () => {
  const p = new InsideProfile();
  for (let n = 0; n < 1000; n++) p.functionSample(sample(1, 5));
  p.functionSample(sample(1, 6));
  p.functionSample(sample(1, null));
  p.functionSample(sample(2, 9));
  assert.deepEqual([...p.pcWeights(1)], [[5, 1000], [6, 1]], "a sample with no macro PC weighs the function only");
  assert.deepEqual([...p.pcWeights(2)], [[9, 1]]);
  assert.deepEqual([...p.pcWeights(3)], []);
  assert.deepEqual(p.nowAt, { address: 2, pc: 9 });
  p.ran(HALF_LIFE_MS);
  p.decay();
  assert.deepEqual([...p.pcWeights(1)], [[5, 500], [6, 0.5]]);
  p.ran(9 * HALF_LIFE_MS);
  p.decay();
  assert.deepEqual([...p.pcWeights(1)].map(([pc]) => pc), [5], "PC 6's weight fell under the floor; the function stays");
  p.missedSample();
  assert.equal(p.nowAt, null);
});

/* A sampler over a fake core that answers each reading with the parts in `parts`; `slice(at)` ends a sampled slice at host time `at`. */
function listingSampler() {
  let clock = 0;
  const asked = [];
  const parts = {};
  const memory = new WebAssembly.Memory({ initial: 1 });
  const core = {
    memory, lm_alloc: () => 64, lm_micro_pc: () => 0o166,
    lm_observe(want, selected, out) {
      asked.push([want, selected]);
      const bytes = record(Object.fromEntries(Object.entries(parts).filter(([p]) => want & (1 << Number(p)))));
      new Uint8Array(memory.buffer, out, bytes.length).set(bytes);
      return bytes.length;
    },
  };
  const posted = [];
  const sampler = new InsideSampler(core, () => clock, (m) => posted.push(m), (t) => assert.fail(t), async () => null);
  const slice = (at) => { clock = at; sampler.tailEnded("boundary"); sampler.sliceEnded(10); };
  return { sampler, posted, asked, parts, slice, setClock: (at) => { clock = at; } };
}

test("the sampler lists the heaviest FEF on the Lisp tab, weighs each line by the PCs up to the next, and shows no other address's reading", () => {
  const { sampler, posted, asked, parts, slice, setClock } = listingSampler();
  Object.assign(parts, { 0: functionBody({ pc: 0o22 }), 1: countsBody(), 2: collectorBody(), 7: listingBody() });
  sampler.setWatch({ tab: "lisp", selected: null, slow: false });
  slice(300);
  assert.equal(posted.at(-1).listing, undefined, "no function sampled yet: nothing to list");
  asked.length = 0;
  slice(600);
  assert.deepEqual(asked, [[Part.FUNCTION | Part.COUNTS | Part.COLLECTOR | Part.LISTING, 0o12330075]]);
  const { listing } = posted.at(-1);
  assert.equal(checkInside(posted.at(-1)), null);
  assert.deepEqual([listing.address, listing.name, listing.currentPc, listing.end], [0o12330075, "LISTENER-LOOP", 0o21, null]);
  assert.equal(listing.weight, posted.at(-1).functions.find((row) => row.address === 0o12330075).weight,
    "the listing carries the function's whole weight, what its lines' shares are of");
  assert.deepEqual(listing.lines.map((line) => line.weight > 1.9 ? 2 : line.weight), [0, 2, 0],
    "both samples at PC 22 fall in the line from PC 21 to the next at 23");
  /* The page's selection wins; a reading of another address is not shown. */
  sampler.setWatch({ tab: "lisp", selected: 0o777, slow: false });
  slice(900);
  assert.equal(asked.at(-1)[1], 0o777);
  assert.equal(posted.at(-1).listing, undefined);
  /* A cut part says "cut" before its end; a listing that is not a FEF has no lines. */
  sampler.setWatch({ tab: "lisp", selected: null, slow: false });
  parts[7] = listingBody({ end: 3 });
  slice(1200);
  assert.equal(posted.at(-1).listing.end, "truncated");
  /* A walk that stopped short of the limit PC: the last line still reaches its own next PC, and a sample past it marks no line. */
  parts[7] = listingBody({ end: 1, lines: [[0o20, 0o21, "20  PUSH FEF|6"], [0o21, 0o23, "21  CALL D-PDL FEF|7"]] });
  slice(1500);
  assert.deepEqual([posted.at(-1).listing.end, posted.at(-1).listing.lines.map((line) => line.weight > 2.9 ? 3 : line.weight),
    posted.at(-1).listing.currentPc], ["not read", [0, 3], 0o21], "the samples at PC 22 fall on the two-halfword last line");
  parts[7] = listingBody({ end: 1, lines: [[0o20, 0o21, "20  PUSH FEF|6"]] });
  slice(1800);
  assert.deepEqual([posted.at(-1).listing.lines.map((line) => line.weight), posted.at(-1).listing.currentPc], [[0], null]);
  parts[7] = listingBody();
  parts[7] = listingBody({ end: 2, startPc: 0, limitPc: 0, lines: [] });
  slice(2100);
  assert.deepEqual([posted.at(-1).listing.end, posted.at(-1).listing.lines, posted.at(-1).listing.currentPc], ["not a FEF", [], null]);
  /* A run the page did not watch leaves no current line: the latest sample was taken before it. */
  parts[7] = listingBody();
  sampler.setWatch({ tab: "lisp", selected: 0o12330075, slow: false });
  assert.equal(posted.at(-1).listing.currentPc, 0o21, "a watched machine's latest sample marks its line");
  sampler.setWatch(null);
  setClock(2200);
  sampler.sliceEnded(10);
  sampler.setWatch({ tab: "lisp", selected: 0o12330075, slow: false });
  assert.deepEqual([posted.at(-1).listing.currentPc, posted.at(-1).now], [null, null]);
  assert.ok(posted.at(-1).listing.lines[1].weight > 0, "the weights the samples left stay");
  /* Another tab reads no listing. */
  sampler.setWatch({ tab: "speed", selected: null, slow: false });
  asked.length = 0;
  slice(2700);
  assert.ok(asked.every(([want]) => (want & Part.LISTING) === 0));
  assert.equal(posted.at(-1).listing, undefined);
});

test("a listing read earlier is shown with the time it was read, apart from the PC the latest sample is at", () => {
  const { sampler, posted, parts, slice } = listingSampler();
  Object.assign(parts, { 0: functionBody({ pc: 0o22 }), 1: countsBody(), 2: collectorBody(), 7: listingBody() });
  sampler.setWatch({ tab: "lisp", selected: null, slow: false });
  slice(300);
  slice(600);
  assert.equal(posted.at(-1).listing.readAt, 600);
  /* Later snapshots hold no Listing part: the reading carries over with its own time. */
  delete parts[7];
  slice(10_600);
  const { listing } = posted.at(-1);
  assert.deepEqual([listing.readAt, listing.currentPc, listing.lines.length], [600, 0o21, 3]);
  assert.equal(checkInside(posted.at(-1)), null);
});

test("a listing's note says how old the reading is once it is more than two seconds old", () => {
  const elements = { title: listened(), pin: listened(), note: listened(), rows: listened(), functions: listened() };
  const view = new ListingView(fakeDocument, elements, shareText, () => {});
  view.draw({ ...LISTING, readAt: 1000 }, 2500);
  assert.equal(elements.note.textContent, "");
  view.draw({ ...LISTING, readAt: 1000 }, 11_000);
  assert.equal(elements.note.textContent, "Read 10 s ago.");
  view.draw({ ...LISTING, readAt: 1000, end: "cut" }, 11_000);
  assert.equal(elements.note.textContent, "The listing is cut at what fits. Read 10 s ago.");
});

test("the heaviest FEF is listed whatever its rank in the functions table", () => {
  const { sampler, asked, parts, slice } = listingSampler();
  Object.assign(parts, { 0: functionBody({ pc: 0o22 }), 1: countsBody(), 2: collectorBody(), 7: listingBody() });
  /* 40 heavier functions that are not FEFs, then a sampled FEF ranked after the table's 32 rows. */
  for (let n = 0; n < 40; n++) for (let k = 0; k < 10; k++) sampler.profile.functionSample({ kind: 15, address: 0x1000 + n, pc: null, name: { status: "absent" } });
  sampler.profile.functionSample(sample(0o12330075, 5));
  sampler.setWatch({ tab: "lisp", selected: null, slow: false });
  slice(300);
  asked.length = 0;
  slice(600);
  assert.equal(asked.at(-1)[0] & Part.LISTING, Part.LISTING);
  assert.equal(asked.at(-1)[1], 0o12330075);
});

const counts = [{ name: "%COUNT-DISK-PAGE-READS", value: 5 }];
const inside = (listing) => ({ type: "inside", at: 1, samples: 3, weight: 1.5, missed: 0.5, micro: new Float32Array(MICRO_WORDS), prom: 0,
  now: null, functions: [{ address: 7, kind: "fef-pointer", name: "F", weight: 1 }], counts, countsAt: 1,
  collector: { state: "unknown", progress: null, flipped: false, consed: 0, at: null, generation: null }, listing });
const LISTING = { address: 7, name: "F", weight: 2, lines: [{ pc: 0o20, text: "20  RETURN", weight: 1 }], currentPc: 0o20, readAt: 1, end: null };

test("the inside checker takes a well-formed listing and refuses a malformed one", () => {
  assert.equal(checkInside(inside(LISTING)), null);
  assert.equal(checkInside(inside({ ...LISTING, name: null, currentPc: null, end: "cut" })), null);
  const line = (more) => ({ ...LISTING, lines: [{ ...LISTING.lines[0], ...more }] });
  for (const bad of [
    { ...LISTING, end: "done" }, { ...LISTING, name: "N".repeat(65) }, { ...LISTING, address: -1 }, { ...LISTING, currentPc: 2 ** 26 + 1 }, { ...LISTING, readAt: NaN }, { ...LISTING, readAt: undefined },
    { ...LISTING, lines: Array(513).fill(LISTING.lines[0]) }, line({ text: "" }), line({ text: "x".repeat(257) }),
    line({ text: "20  <\n>" }), { ...LISTING, weight: -1 }, { ...LISTING, weight: Infinity }, { ...LISTING, weight: undefined }, line({ weight: NaN }), line({ weight: -1 }), line({ pc: 1.5 }), { ...LISTING, lines: null },
  ]) assert.match(checkInside(inside(bad)), /listing is malformed/, JSON.stringify(bad));
});

test("the watch selects the pinned function on the Lisp tab, else on a held machine the one it is held in", () => {
  const lisp = { rail: false, view: "lisp", slow: false };
  assert.equal(watchFor(lisp, true, "running", { pinned: 5, held: 7 }).selected, 5);
  assert.equal(watchFor(lisp, true, "held", { pinned: 5, held: 7 }).selected, 5, "the pin wins over the held function");
  assert.equal(watchFor(lisp, true, "held", { held: 7 }).selected, 7);
  assert.equal(watchFor(lisp, true, "held").selected, null);
  assert.equal(watchFor(lisp, true, "running", { held: 7 }).selected, null, "a running machine's listing follows the heaviest");
  assert.equal(watchFor({ ...lisp, view: "memory" }, true, "held", { pinned: 5, held: 7 }).selected, null, "only the Lisp tab selects");
});

test("the listing's rows carry their share of the function's samples, bars against the heaviest line, and the latest line", () => {
  const listing = { address: 7, name: "F", weight: 4, currentPc: 0o21, readAt: 1, end: null,
    lines: [{ pc: 0o20, text: "20  A", weight: 0 }, { pc: 0o21, text: "21  B", weight: 3 }, { pc: 0o22, text: "22  C", weight: 1 }] };
  assert.deepEqual(listingRows(listing, shareText).map((r) => [r.pc, r.share, r.bar, r.current]),
    [[0o20, "", 0, false], [0o21, "75%", 1, true], [0o22, "25%", 1 / 3, false]]);
  assert.deepEqual(listingRows({ ...listing, lines: listing.lines.map((l) => ({ ...l, weight: 0 })), currentPc: null }, shareText).map((r) => r.bar),
    [0, 0, 0]);
  /* A share is of the function's whole weight, so samples outside the listed lines (a cut listing) do not inflate it. */
  assert.deepEqual(listingRows({ ...listing, weight: 10 }, shareText).map((r) => r.share), ["", "30%", "10%"]);
});

test("a pin moves only when the listing at its address names another function", () => {
  const pin = { address: 7, name: "F" };
  assert.equal(pinMoved(pin, { ...LISTING, name: "G" }), true);
  assert.equal(pinMoved(pin, { ...LISTING, name: "F" }), false);
  assert.equal(pinMoved(pin, { ...LISTING, name: null }), false, "an unread name says nothing");
  assert.equal(pinMoved({ ...pin, name: null }, { ...LISTING, name: "G" }), false, "a pin made without a name cannot move");
  assert.equal(pinMoved(pin, { ...LISTING, address: 8, name: "G" }), false, "another address's listing");
  assert.equal(pinMoved(pin, undefined), false);
  const list = { address: 7, name: "(:METHOD FOO BAR)" };
  assert.equal(pinMoved(list, { ...LISTING, name: "(:METHOD ... BAR)" }), false, "a name read in part says nothing");
  assert.equal(pinMoved({ ...list, name: "(:METHOD ... BAR)" }, { ...LISTING, name: list.name }), false);
});

/* A document of plain objects, and the view's elements with their listeners kept. */
const fakeDocument = {
  createElement: (tag) => ({ tag, className: "", textContent: "", style: {}, children: [], attributes: {},
    append(...nodes) { this.children.push(...nodes); }, setAttribute(name, value) { this.attributes[name] = String(value); } }),
};
const listened = () => ({ hidden: true, textContent: "", children: [], listeners: {},
  addEventListener(type, fn) { this.listeners[type] = fn; }, replaceChildren(...nodes) { this.children = nodes; } });

test("a click on a function's row pins the listing; a pinned listing whose name changes is released; the pin's button releases it", () => {
  const elements = { title: listened(), pin: listened(), note: listened(), rows: listened(), functions: listened() };
  let changes = 0;
  const view = new ListingView(fakeDocument, elements, shareText, () => { changes += 1; });
  const click = (address, name) =>
    elements.functions.listeners.click({ target: { closest: () => ({ dataset: { address: String(address), name } }) } });
  view.draw(undefined, 1);
  assert.deepEqual([elements.title.textContent, elements.note.textContent, elements.pin.hidden], ["Listing", "No function to list yet.", true]);
  click(7, "F");
  assert.deepEqual([view.pinned, changes], [7, 1]);
  view.draw(LISTING, 1);
  assert.deepEqual([elements.title.textContent, elements.pin.hidden, elements.rows.children.length], ["Listing of F", false, 1]);
  assert.equal(elements.rows.children[0].attributes["aria-current"], "true", "the latest sample's line is marked");
  view.draw({ ...LISTING, name: null }, 1);
  assert.equal(view.pinned, 7, "an unread name keeps the pin");
  view.draw({ ...LISTING, name: "G" }, 1);
  assert.deepEqual([view.pinned, changes, elements.pin.hidden], [null, 2, true]);
  assert.match(elements.note.textContent, /replaced at its address by G/);
  view.draw({ ...LISTING, address: 9, name: null, end: "not a FEF", lines: [] }, 1);
  assert.equal(elements.title.textContent, "Listing of #<function 11>");
  assert.match(elements.note.textContent, /replaced at its address by G; .* Not a compiled function: there is nothing to list\.$/,
    "the release is said until the next pin, beside the listing's own note");
  click(9, undefined);
  elements.pin.listeners.click();
  assert.deepEqual([view.pinned, changes], [null, 4]);
  elements.functions.listeners.click({ target: { closest: () => null } });
  assert.equal(changes, 4, "a click outside a function's row does nothing");
});
