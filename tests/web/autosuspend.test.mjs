// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// The session's hold (web/autosuspend.ts Session) without a browser, over
// a fake page with manual timers: the defaults per device, the checkpoint
// on hiding and the hold the Settings switch adds, Pause and Continue,
// Pause joining a save under way, refused saves tried again while hidden,
// failed saves turning saving on hiding off for the page load with one
// notice each, a machine's end dropping a late answer, and when the
// question on closing is asked.
//
//   node --test tests/web/

import assert from "node:assert/strict";
import { test } from "node:test";
import { AUTO_SUSPEND_DELAY_S, autoSuspendChoice, autoSuspendDelay, isMobile, SAVE_FAILURES_MAX, SAVE_RETRY_MS,
  SAVE_TRIES, Session } from "../../web/autosuspend.ts";

const settle = () => new Promise((resolve) => setImmediate(resolve));
const STORED = { saved: true };
const REFUSED = { saved: false, refused: true, reason: "the core refused" };
const FULL = { saved: false, refused: false, reason: "the storage is full" };

/*
 * A page whose machine runs on a saved disk with the tab shown, the
 * Settings switch off: the saves it was asked for (each answered by hand
 * with answer()), its releases and notices, and manual timers.
 */
function fakePage({ delayS = null, hidden = false } = {}) {
  const page = { running: true, saves: true, hidden, delayS, asked: [], released: 0, notices: [], timers: new Map(),
    nextTimer: 1 };
  page.session = new Session({
    save: () => page.asked.push(true),
    release: () => { page.released++; },
    running: () => page.running,
    saves: () => page.running && page.saves,
    hidden: () => page.hidden,
    delayS: () => page.delayS,
    notice: (text) => page.notices.push(text),
    changed: () => {},
    setTimeout: (fn, ms) => {
      const id = page.nextTimer++;
      page.timers.set(id, { fn, ms });
      return id;
    },
    clearTimeout: (id) => page.timers.delete(id),
  });
  /* The worker's answer to the save under way. */
  page.answer = async (result) => {
    page.session.saved(result);
    await settle();
  };
  /* Fires the one pending timer, which must be ms long. */
  page.fire = (ms) => {
    assert.equal(page.timers.size, 1, "one timer pending");
    const [[id, timer]] = page.timers;
    assert.equal(timer.ms, ms);
    page.timers.delete(id);
    timer.fn();
  };
  page.hide = () => {
    page.hidden = true;
    page.session.hidden();
  };
  page.show = () => {
    page.hidden = false;
    page.session.shown();
  };
  page.kind = () => page.session.state.kind;
  return page;
}

/* A page whose machine the user has typed into. */
function usedPage(options) {
  const page = fakePage(options);
  page.session.started(false);
  page.session.touched();
  return page;
}

test("the switch is on by default on phones and tablets, at once, and after a delay on a desktop turned on", () => {
  assert.equal(isMobile(true, "Mozilla/5.0 (Macintosh)"), true);
  assert.equal(isMobile(false, "Mozilla/5.0 (iPhone; CPU iPhone OS 17_0)"), true);
  assert.equal(isMobile(false, "Mozilla/5.0 (Linux; Android 14) Mobile"), true);
  assert.equal(isMobile(false, "Mozilla/5.0 (X11; Linux x86_64)"), false);
  assert.equal(autoSuspendChoice(null), null);
  assert.equal(autoSuspendChoice("yes"), null);
  assert.equal(autoSuspendChoice("true"), true);
  assert.equal(autoSuspendChoice("false"), false);
  assert.equal(autoSuspendDelay(null, true), 0);
  assert.equal(autoSuspendDelay(null, false), null);
  assert.equal(autoSuspendDelay(true, false), AUTO_SUSPEND_DELAY_S);
  assert.equal(autoSuspendDelay(false, true), null);
});

test("with the switch off, hiding the tab saves the session and the machine runs on", async () => {
  const p = usedPage();
  p.hide();
  assert.deepEqual(p.session.state, { kind: "saving", then: null });
  assert.equal(p.session.asksOnLeaving, true, "asked while it saves");
  await p.answer(STORED);
  assert.equal(p.kind(), "idle");
  assert.equal(p.released, 1, "the worker's hold for the save ends");
  assert.equal(p.timers.size, 0);
  assert.deepEqual(p.notices, []);
});

test("an untouched machine, or one whose session cannot be saved, is not saved on hiding, and nothing is said", () => {
  const untouched = fakePage({ delayS: 0 });
  untouched.session.started(false);
  untouched.hide();
  assert.equal(untouched.asked.length, 0);
  assert.equal(untouched.session.asksOnLeaving, false);
  const unsaved = usedPage({ delayS: 0 });
  unsaved.saves = false;
  unsaved.hide();
  assert.equal(unsaved.asked.length, 0);
  assert.equal(unsaved.session.canPause, false);
  assert.deepEqual([...untouched.notices, ...unsaved.notices], []);
});

test("a resumed machine is worth keeping, and one started in a hidden tab is saved at once", () => {
  const p = fakePage({ delayS: 0, hidden: true });
  p.session.started(true);
  assert.deepEqual(p.session.state, { kind: "saving", then: "hidden" });
});

test("on a phone the hide holds at once, and shown again the machine goes on", async () => {
  const p = usedPage({ delayS: 0 });
  p.hide();
  assert.deepEqual(p.session.state, { kind: "saving", then: "hidden" });
  await p.answer(STORED);
  assert.deepEqual(p.session.state, { kind: "held", by: "hidden" });
  assert.equal(p.session.asksOnLeaving, false, "its session is stored");
  assert.equal(p.released, 0);
  p.show();
  assert.equal(p.kind(), "idle");
  assert.equal(p.released, 1);
});

test("shown while the hide's save is under way, the machine runs on once it is stored", async () => {
  const p = usedPage({ delayS: 0 });
  p.hide();
  p.show();
  assert.deepEqual(p.session.state, { kind: "saving", then: null });
  await p.answer(STORED);
  assert.equal(p.kind(), "idle");
  assert.equal(p.released, 1);
});

test("on a desktop turned on, the hide saves at once and holds after the delay; shown before it, nothing is held", async () => {
  const p = usedPage({ delayS: AUTO_SUSPEND_DELAY_S });
  p.hide();
  await p.answer(STORED);
  assert.equal(p.kind(), "idle");
  p.fire(AUTO_SUSPEND_DELAY_S * 1000);
  assert.deepEqual(p.session.state, { kind: "saving", then: "hidden" });
  await p.answer(STORED);
  assert.deepEqual(p.session.state, { kind: "held", by: "hidden" });
  p.show();
  assert.equal(p.kind(), "idle");
  const q = usedPage({ delayS: AUTO_SUSPEND_DELAY_S });
  q.hide();
  q.show();
  assert.equal(q.timers.size, 0, "the delay is dropped");
  await q.answer(STORED);
  assert.equal(q.kind(), "idle");
  assert.equal(q.asked.length, 1);
});

test("hidden again while a save that would run on is under way, the hide's hold applies to it", async () => {
  const p = usedPage({ delayS: 0 });
  p.hide();
  p.show();
  p.hide();
  assert.deepEqual(p.session.state, { kind: "saving", then: "hidden" });
  assert.equal(p.asked.length, 1, "no second save");
  await p.answer(STORED);
  assert.deepEqual(p.session.state, { kind: "held", by: "hidden" });
  const q = usedPage({ delayS: AUTO_SUSPEND_DELAY_S });
  q.session.pause();
  q.session.continue();
  q.hide();
  assert.deepEqual(q.session.state, { kind: "saving", then: null });
  q.fire(AUTO_SUSPEND_DELAY_S * 1000);
  assert.deepEqual(q.session.state, { kind: "saving", then: "hidden" });
});

test("a delay that ends while the hide's save is under way makes that save the hold", async () => {
  const p = usedPage({ delayS: AUTO_SUSPEND_DELAY_S });
  p.hide();
  p.fire(AUTO_SUSPEND_DELAY_S * 1000);
  assert.deepEqual(p.session.state, { kind: "saving", then: "hidden" });
  await p.answer(STORED);
  assert.deepEqual(p.session.state, { kind: "held", by: "hidden" });
  assert.equal(p.asked.length, 1);
});

test("Pause saves and holds with the tab shown; hiding and showing leave it; Continue goes on", async () => {
  const p = usedPage({ delayS: 0 });
  assert.equal(p.session.canPause, true);
  p.session.pause();
  assert.deepEqual(p.session.state, { kind: "saving", then: "pause" });
  assert.equal(p.session.canPause, false, "it is being paused");
  await p.answer(STORED);
  assert.equal(p.session.paused, true);
  assert.equal(p.session.asksOnLeaving, false);
  p.hide();
  p.show();
  assert.equal(p.session.paused, true);
  assert.equal(p.asked.length, 1);
  assert.equal(p.released, 0);
  p.session.continue();
  assert.equal(p.kind(), "idle");
  assert.equal(p.released, 1);
});

test("Pause while a hide's save is under way, or while the hidden tab holds the machine, becomes that save or hold", async () => {
  const p = usedPage({ delayS: 0 });
  p.hide();
  p.session.pause();
  assert.deepEqual(p.session.state, { kind: "saving", then: "pause" });
  await p.answer(STORED);
  p.show();
  assert.equal(p.session.paused, true, "showing the tab does not end a Pause");
  assert.equal(p.asked.length, 1, "one save");
  const q = usedPage({ delayS: 0 });
  q.hide();
  await q.answer(STORED);
  q.session.pause();
  q.show();
  assert.equal(q.session.paused, true);
  assert.equal(q.released, 0);
});

test("Continue while Pause's save is under way lets the machine run on once it is stored", async () => {
  const p = usedPage();
  p.session.pause();
  p.session.continue();
  assert.deepEqual(p.session.state, { kind: "saving", then: null });
  await p.answer(STORED);
  assert.equal(p.kind(), "idle");
  assert.equal(p.released, 1);
});

test("a save the core refuses is tried again while hidden, at most the tries, and the user is told once", async () => {
  const p = usedPage({ delayS: 0 });
  p.hide();
  for (let n = 1; n < SAVE_TRIES; n++) {
    await p.answer(REFUSED);
    assert.equal(p.kind(), "idle");
    p.fire(SAVE_RETRY_MS);
    assert.deepEqual(p.session.state, { kind: "saving", then: "hidden" });
  }
  await p.answer(REFUSED);
  assert.equal(p.timers.size, 0);
  assert.equal(p.asked.length, SAVE_TRIES);
  assert.deepEqual(p.notices, ["The session is not saved: the core refused"]);
  const shown = usedPage({ delayS: 0 });
  shown.hide();
  shown.show();
  await shown.answer(REFUSED);
  assert.equal(shown.timers.size, 0, "not tried again once shown");
});

test("each failed save is one notice, and after the limit hiding saves nothing more, while Pause still does", async () => {
  const p = usedPage();
  for (let n = 1; n <= SAVE_FAILURES_MAX; n++) {
    p.hide();
    await p.answer(FULL);
    p.show();
    assert.equal(p.notices.length, n);
  }
  assert.match(p.notices.at(-1), /^The session is not saved: the storage is full; after \d+ failed saves, hiding the tab saves nothing more/);
  p.hide();
  assert.equal(p.asked.length, SAVE_FAILURES_MAX);
  p.show();
  p.session.pause();
  assert.equal(p.asked.length, SAVE_FAILURES_MAX + 1);
  await p.answer(FULL);
  assert.equal(p.kind(), "idle");
  assert.equal(p.notices.at(-1), "Not paused: the storage is full");
  assert.equal(p.released, 0, "the worker released the machine itself");
});

test("a machine that ends while saved or held holds nothing, and an answer with no save under way is refused", async () => {
  const p = usedPage({ delayS: 0 });
  p.session.pause();
  p.session.ended();
  assert.equal(p.kind(), "idle");
  p.session.started(false);
  assert.throws(() => p.session.saved(STORED), /no save under way/);
  assert.equal(p.session.asksOnLeaving, false, "a new machine starts untouched");
  p.session.touched();
  p.session.pause();
  await p.answer(STORED);
  p.running = false;
  p.session.ended();
  assert.equal(p.kind(), "idle");
  assert.equal(p.released, 0, "an ended machine is not released");
  assert.equal(p.session.canPause, false);
});
