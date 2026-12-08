// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// The Inside view's page parts with no DOM (docs/inside-view.md 4.1, 5.2,
// 6, 7, 13): the spare room at the design's window sizes, the watch over
// the rail, the view, the document's visibility and the machine's state,
// the shares and rows drawn from a fixture inside message, the bars and
// the table set as text, the graphs' paths broken at a gap, and the
// timeline's points.
//
//   node --test tests/web/

import assert from "node:assert/strict";
import { test } from "node:test";
import { Timeline } from "../../web/inside-timeline.ts";
import { functionLabel, graphFrom, graphPath, graphTop, renderBars, renderTable, sameWatch, shareRows, shareText, storedTab,
  watchFor } from "../../web/inside-view.ts";
import { railFits, screenScale, spareRoom } from "../../web/screen.ts";

/*
 * The room web/style.css gives a window w by h, as the built page measures
 * it in Chromium (5.2): the console's 16px sides, the clusters' side room
 * where they stand (at least 1180 wide and 4:3), keycaps 6% of the height
 * held between 60 and 84, 112px for the bars and gaps, a housing 62px wider
 * and 94px taller than the screen, and the rail's 755px of instruments.
 */
function room(w, h, { rendering = "smooth", devicePixelRatio = 1 } = {}) {
  const key = Math.min(Math.max(0.06 * h, 60), 84);
  const stand = w >= 1180 && w / h >= 4 / 3;
  return { consoleWidth: w - 32, areaHeight: h - 112, sideRoom: stand ? 4 * key + 3 * 7 + 28 + 28 : 0,
    housingX: 62, housingY: 94, devicePixelRatio, rendering, railWidth: 248, gap: 12, railMinHeight: 755 };
}

test("the rail fits at 1600 by 900 and 1920 by 1080, not at 1280 or 1440 by 900 or on a phone", () => {
  const fits = (w, h) => railFits(room(w, h));
  assert.deepEqual([fits(1600, 900), fits(1920, 1080), fits(1920, 1200), fits(2560, 1440)], [true, true, true, true]);
  assert.deepEqual([fits(1280, 900), fits(1440, 900), fits(375, 667), fits(1024, 1400)], [false, false, false, false]);
  /* A phone held sideways has the width but not the height for the instruments. */
  assert.ok(spareRoom(room(667, 375)) >= 260 && !fits(667, 375));
});

test("sharp rendering that leaves the monitor shorter than the instruments drops the rail though the area is tall enough", () => {
  const r = room(1600, 900, { rendering: "sharp", devicePixelRatio: 2 });
  /* Half a CSS pixel a screen pixel: the monitor is 963 / 2 + 94 px tall in an area of 788. */
  assert.ok(r.areaHeight >= r.railMinHeight && spareRoom(r) >= r.railWidth + r.gap);
  assert.equal(railFits(r), false);
  assert.equal(railFits(room(1600, 900, { rendering: "smooth", devicePixelRatio: 2 })), true);
});

test("under actual size the rail stands only beside the screen at one CSS pixel a pixel or more", () => {
  const actual = (w, h, options = {}) => railFits({ ...room(w, h, options), size: "actual" });
  /* At 1600 by 900 the screen at one CSS pixel a pixel and the clusters leave no room for it; at 2560 by 1440 they do. */
  assert.equal(railFits(room(1600, 900)), true);
  assert.equal(actual(1600, 900), false);
  assert.equal(actual(2560, 1440), true);
  /* Zoomed to 150%, 2560 by 1440 device pixels is 1707 by 960 CSS pixels: the screen no longer leaves the room. */
  assert.equal(actual(1707, 960, { devicePixelRatio: 1.5 }), false);
});

test("where the rail fits, the area it leaves gives the screen the same size, so showing it changes nothing", () => {
  for (const [w, h] of [[1600, 900], [1920, 1080], [2560, 1440]]) {
    for (const rendering of ["smooth", "sharp"]) {
      const r = room(w, h, { rendering });
      assert.ok(railFits(r));
      const full = r.consoleWidth - 2 * r.sideRoom - r.housingX;
      const narrowed = full - r.railWidth - r.gap;
      const size = (width) => screenScale(width, r.areaHeight - r.housingY, 1, rendering).cssWidth;
      assert.equal(size(narrowed), size(full), `${w}x${h} ${rendering}`);
    }
  }
  /* The spare room is the width left beside a monitor the height limits. */
  assert.ok(Math.abs(spareRoom(room(1600, 900)) - (1568 - 634 - (768 * 694 / 963 + 62))) < 1e-6);
});

test("the watch names the rail while it is shown and the machine runs, the open tab held or not, and is null when hidden", () => {
  const rail = { rail: true, view: null, slow: false };
  assert.deepEqual(watchFor(rail, true, "running"), { tab: null, selected: null, slow: false });
  assert.equal(watchFor({ ...rail, rail: false }, true, "running"), null, "collapsed");
  assert.equal(watchFor(rail, false, "running"), null, "hidden");
  assert.equal(watchFor(rail, true, "held"), null, "paused");
  assert.equal(watchFor(rail, true, "none"), null, "no machine");
  const view = { rail: false, view: "lisp", slow: true };
  assert.deepEqual(watchFor(view, true, "held"), { tab: "lisp", selected: null, slow: true }, "a paused machine's view is filled");
  assert.equal(watchFor(view, false, "running"), null, "a hidden document watches nothing, whatever is shown");
  assert.ok(sameWatch(watchFor(rail, true, "running"), { tab: null, selected: null, slow: false }));
  assert.ok(!sameWatch(watchFor(rail, true, "running"), null) && sameWatch(null, null));
  assert.deepEqual([storedTab("speed"), storedTab("memory"), storedTab("pages"), storedTab(null)], ["speed", "memory", "lisp", "lisp"]);
});

const FIXTURE = {
  weight: 100,
  missed: 20,
  functions: [
    { address: 0o1234, kind: "fef-pointer", name: "SI:PROCESS-WAIT", weight: 50 },
    { address: 0o777, kind: "fef-pointer", name: null, weight: 30 },
  ],
};

test("rows from an inside message: shares of the whole weight, the missed weight its own row, bars against the heaviest", () => {
  assert.deepEqual(shareRows(FIXTURE).map((r) => [r.label, r.kind, r.share, r.bar]), [
    ["SI:PROCESS-WAIT", "fef-pointer", "50%", 1],
    ["#<fef-pointer 777>", "fef-pointer", "30%", 0.6],
    ["(microcode)", "between instructions", "20%", 0.4],
  ]);
  assert.deepEqual(shareRows({ ...FIXTURE, missed: 0 }).map((r) => r.label), ["SI:PROCESS-WAIT", "#<fef-pointer 777>"]);
  assert.deepEqual([shareText(5, 100), shareText(0.01, 100), shareText(1, 0)], ["5.0%", "<0.1%", "-"]);
  assert.equal(functionLabel(FIXTURE.functions[0]), "SI:PROCESS-WAIT");
});

/* A document of plain objects: an element keeps its class, text, title, width and children. */
const fakeDocument = {
  created: [],
  createElement(tag) {
    const element = { tag, className: "", textContent: "", title: "", style: {}, children: [], attributes: {},
      append(...nodes) { this.children.push(...nodes); }, setAttribute(name, value) { this.attributes[name] = String(value); } };
    this.created.push(element);
    return element;
  },
};
const fakeList = () => ({ children: [], replaceChildren(...nodes) { this.children = nodes; } });

test("the rail's bars and the Lisp table are drawn from the rows, a name that is markup set as its characters", () => {
  const markup = { ...FIXTURE, functions: [{ address: 1, kind: "fef-pointer", name: "<img src=x>", weight: 50 }] };
  const list = fakeList();
  renderBars(fakeDocument, list, shareRows(markup));
  const [first] = list.children;
  assert.equal(first.tag, "span");
  const [name, bar, share] = first.children;
  assert.deepEqual([name.textContent, name.title, share.textContent, bar.children[0].style.width], ["<img src=x>", "<img src=x>", "50%", "100.0%"]);
  assert.ok(!fakeDocument.created.some((e) => e.tag === "img"), "no element is made from a name");

  const body = fakeList();
  renderTable(fakeDocument, body, shareRows(FIXTURE));
  assert.deepEqual(body.children.map((tr) => tr.children.map((td) => td.textContent || td.children[0]?.style.width)), [
    ["50%", "100.0%", "SI:PROCESS-WAIT", "fef-pointer"],
    ["30%", "60.0%", "#<fef-pointer 777>", "fef-pointer"],
    ["20%", "40.0%", "(microcode)", "between instructions"],
  ]);
  const uEntry = fakeList();
  renderTable(fakeDocument, uEntry, shareRows({ ...FIXTURE, missed: 0, functions: [{ address: 5, kind: "u-entry", name: "CAR", weight: 1 }] }));
  assert.deepEqual([uEntry.children.length, uEntry.children[0].attributes["data-address"]], [1, undefined], "only a FEF's row can pin the listing");
  assert.deepEqual(body.children.map((tr) => [tr.attributes["data-address"], tr.attributes["data-name"], tr.attributes.tabindex]), [
    [String(0o1234), "SI:PROCESS-WAIT", "0"], [String(0o777), undefined, "0"], [undefined, undefined, undefined],
  ], "a function's row carries its address and name for the listing's pin; the missed row is not a function");
});

test("a graph's path moves rather than draws to a point after a gap, and leaves out points outside its span", () => {
  const points = [
    { at: 0, rate: 0, joined: false },
    { at: 50, rate: 5, joined: true },
    { at: 75, rate: 10, joined: false },
    { at: 100, rate: 10, joined: true },
    { at: 200, rate: 10, joined: true },
  ];
  assert.equal(graphPath(points, 0, 100, 10, 100, 10), "M0.0 10.0L50.0 5.0M75.0 0.0L100.0 0.0");
  assert.equal(graphTop(points, 0, 1), 11);
  assert.equal(graphTop([], 0, 5.56e6), 6.2e6);
});

test("a graph's axis runs from when the timeline began to now until it holds its span, then slides", () => {
  const SPAN = 120_000;
  const at = (t) => ({ at: t, rate: 1, joined: true });
  const draw = (points, began, now) => graphPath(points, graphFrom(began, now, SPAN), now, 1, 100, 10);
  // Nothing yet: the window is empty at now.
  assert.equal(graphFrom(null, 500_000, SPAN), 500_000);
  // One point, a moment ago or at now, is drawn at the left edge without dividing by zero.
  assert.equal(draw([at(499_000)], 499_000, 500_000), "M0.0 0.0");
  assert.equal(draw([at(500_000)], 500_000, 500_000), "M0.0 0.0");
  // A few seconds of data span the whole width: first at the left, latest at the right.
  assert.equal(draw([at(490_000), at(495_000), at(500_000)], 490_000, 500_000), "M0.0 0.0L50.0 0.0L100.0 0.0");
  // Exactly the span: the same window as the sliding one.
  assert.equal(graphFrom(380_000, 500_000, SPAN), 380_000);
  assert.equal(draw([at(380_000), at(440_000), at(500_000)], 380_000, 500_000), "M0.0 0.0L50.0 0.0L100.0 0.0");
  // Longer: the axis is the fixed window and older points are dropped.
  assert.equal(graphFrom(300_000, 500_000, SPAN), 380_000);
  assert.equal(draw([at(300_000), at(440_000), at(500_000)], 300_000, 500_000), "M50.0 0.0L100.0 0.0");
  // A series that starts later shares the axis of one that started earlier.
  assert.equal(draw([at(495_000)], 490_000, 500_000), "M50.0 0.0");
  // A gap in a young graph still breaks the line.
  const gapped = [at(480_000), at(485_000), { at: 495_000, rate: 1, joined: false }, at(500_000)];
  assert.equal(draw(gapped, 480_000, 500_000), "M0.0 0.0L25.0 0.0M75.0 0.0L100.0 0.0");
});

test("the timeline's began is its first point or reading, kept across a gap and pruning, reset only by clear", () => {
  const timeline = new Timeline();
  assert.equal(timeline.began, null);
  timeline.point("steps", 1000, 5);
  timeline.reading(2000, [{ name: "a", value: 1 }]);
  timeline.gap();
  timeline.point("steps", 1000 + 6 * 60_000, 5);
  assert.equal(timeline.began, 1000);
  timeline.clear();
  assert.equal(timeline.began, null);
  timeline.reading(7000, []);
  assert.equal(timeline.began, 7000);
});

test("the timeline's points join within a run, break at a gap, and keep joining when only the counters were unwatched", () => {
  const t = new Timeline();
  t.point("steps", 1000, 5);
  t.point("steps", 1500, 6);
  t.unwatched();
  t.point("steps", 2000, 7);
  t.gap();
  t.point("steps", 9000, 8);
  t.point("steps", 8000, 9);
  assert.deepEqual(t.series.get("steps").map((p) => [p.at, p.joined]), [[1000, false], [1500, true], [2000, true], [9000, false]]);
  t.clear();
  t.point("steps", 10_000, 1);
  assert.deepEqual(t.series.get("steps").map((p) => p.joined), [false]);
});
