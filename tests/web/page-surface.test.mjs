// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// The page's failure surface and test hook (web/page.ts,
// web/main.ts) under Node, through fake elements and a fake worker: every
// failure the page has ends in Page.fail and shows its message, the first
// failure stays on the status line, a frame is acknowledged only once it
// is painted, and the hook reports the
// screen's digest and held input and injects input through the page's own
// keyboard and mouse. web/main.ts itself is loaded over fake globals to
// show its wiring: the hook only with ?test-hook, and a page with no 2D
// canvas failing visibly. The saved disk's page side (design.md 10.2):
// the storage line and the persistence request, export and the hidden
// message, and malformed storage and disk-image messages. Saving the
// session (web/autosuspend.ts's page side): a suspend and each of its
// answers, the Pause button, and the question on closing. The page's
// starts: the release disk at once when the page is wired, and Reset, Cold
// boot and Boot image, each confirmed where it asks and each in a new
// worker, the old one terminated.

import assert from "node:assert/strict";
import { createHash } from "node:crypto";
import { readFileSync } from "node:fs";
import { after, test } from "node:test";
import { Keyboard, Latches, Mouse, TextInput } from "../../web/input.ts";
import { CADET_KEYS, RELEASE_BIT } from "../../web/keymap.ts";
import { SOURCE_ARCHIVE, WORLDS } from "../../web/asset-manifest.ts";
import { WORLD_KEY } from "../../web/worlds.ts";
import { tourFor, typedText } from "../../web/tour.ts";
import { demosFor, runNotice } from "../../web/demos.ts";
import { DOOM } from "../../web/doom.ts";
import { AssetError } from "../../web/assets.ts";
import { sharedRun } from "../../web/share.ts";
import { COLD_BOOT_QUESTION, EXPORT_NAME, fileBytes, NOTICES_KEPT, Page, RESET_QUESTION, RESTART_HINT, SHARED_RESET_QUESTION,
  TEST_HOOK_GLOBAL,
  testHookWanted } from "../../web/page.ts";
import { DISK_MAX_BYTES, LINE_WORDS, SCREEN_HEIGHT, SCREEN_WIDTH } from "../../web/protocol.ts";
import { Screen } from "../../web/screen.ts";
import { PIECE, SPACING } from "../../web/typing.ts";
import { FIRST_AFTER } from "../../web/login.ts";
import { CADR_STEPS_PER_SECOND, SPEED_TITLE } from "../../web/speed.ts";

/* An element as far as the page and the input wiring use one. */
class FakeElement extends EventTarget {
  textContent = "";
  className = "";
  title = "";
  disabled = false;
  /* Inline style: properties as plain fields, custom properties (web/main.ts setLeastScreenArea) set and removed by name. */
  style = {
    setProperty(name, value) { this[name] = value; },
    removeProperty(name) { delete this[name]; },
  };
  children = [];
  dataset = {};
  attributes = new Map();
  get firstElementChild() {
    return this.children.length === 0 ? null : { remove: () => this.children.shift() };
  }
  append(...children) { this.children.push(...children); }
  replaceChildren(...children) { this.children = children; }
  querySelectorAll() { return [...this.children]; }
  /* An SVG graph's parts (web/inside-view.ts): any selector answers a fresh element, and its box is fixed. */
  querySelector() { return new FakeElement(); }
  viewBox = { baseVal: { width: 200, height: 44 } };
  setAttribute(name, value) { this.attributes.set(name, String(value)); }
  getAttribute(name) { return this.attributes.get(name) ?? null; }
  hasAttribute(name) { return this.attributes.has(name); }
  toggleAttribute(name, force = !this.attributes.has(name)) {
    if (force) this.attributes.set(name, "");
    else this.attributes.delete(name);
    return force;
  }
  contains(other) { return other === this; }
  /* A dialog's: close fires close, as a form's button or Escape does. */
  open = false;
  returnValue = "";
  showModal() { this.open = true; }
  close(value = this.returnValue) {
    this.open = false;
    this.returnValue = value;
    this.dispatchEvent(new Event("close"));
  }
  focus() {}
  blur() {}
  setPointerCapture() {}
  hasPointerCapture() { return false; }
  getBoundingClientRect() { return { top: 0 }; }
}

const RESTART = RESTART_HINT;

/* Lets the page's pending promises (a disk read, a start) run. */
const settle = () => new Promise((resolve) => setImmediate(resolve));

/*
 * A page over fake elements, recording workers and a keyboard and mouse
 * that record what they send. Every worker the page makes posts through
 * fake.post, which records each message in posted and its transfer list
 * in transferred; one worker is connected to start with. The user answers
 * confirm with answer; the browser's save records what it is handed, and
 * persistence stands for navigator.storage.
 */
function fakePage({ answer = true, downloadAnswer = "save", persistence = undefined, inside = undefined,
  login = { userName: "LISPM", autoLogin: true }, suspendDelay = null } = {}) {
  const els = { status: new FakeElement(), notices: new FakeElement(),
    restartButtons: [new FakeElement(), new FakeElement(), new FakeElement()], storage: new FakeElement(),
    exportButton: new FakeElement(), light: new FakeElement(), speed: new FakeElement(), screen: new FakeElement(),
    typeButtons: [new FakeElement(), new FakeElement()], pauseButton: new FakeElement() };
  els.restartButtons.forEach((button) => (button.disabled = true));
  els.exportButton.disabled = true;
  const pending = [];
  const drawn = [];
  const questions = [];
  const saved = [];
  const posted = [];
  const transferred = [];
  const fake = { post: (message, transfer) => (posted.push(message), transferred.push(transfer)) };
  const workers = [];
  const newWorker = () => {
    const worker = { postMessage: (message, transfer = []) => fake.post(message, transfer),
      onmessage: null, onmessageerror: null, onerror: null, terminated: false };
    worker.terminate = () => (worker.terminated = true);
    workers.push(worker);
    return worker;
  };
  const view = {
    newWorker,
    offerT1: true,
    ...els,
    /* The tab: tab.visibilityState is the document's. */
    document: { createElement: () => ({ textContent: "" }), get visibilityState() { return tab.visibilityState; } },
    requestFrame: (paint) => pending.push(paint),
    draw: (span) => drawn.push(span),
    confirm: (question) => (questions.push(question), answer),
    ask: async (question) => (questions.push(question), downloadAnswer),
    save: (parts, name) => saved.push({ parts, name }),
    persistence,
    inside,
    login: () => login,
    suspendDelay: () => suspendDelay,
  };
  const tab = { visibilityState: "visible" };
  const typed = [];
  const page = new Page(view, (send) => {
    const keyboard = new Keyboard(send);
    const mouse = new Mouse(send);
    const text = new TextInput(null, new Latches(keyboard));
    /* The page's own typing goes through the soft keyboard's text path, so its keys reach send as Input.type's do. */
    return { keyboard, mouse, releaseAll: () => (keyboard.releaseAll(), mouse.releaseAll()),
      type: (piece) => (typed.push(piece), text.text(piece)) };
  });
  const worker = newWorker();
  page.connect(worker);
  /* A message from the page's current worker, the last it made. */
  const fromWorker = (data) => workers.at(-1).onmessage({ data });
  const paintAll = () => pending.splice(0).forEach((paint) => paint());
  const notices = () => els.notices.children.map((item) => item.textContent);
  return { page, els, worker, workers, fake, posted, transferred, fromWorker, pending, drawn, paintAll, notices,
    questions, saved, typed, tab };
}

/* Asserts the page failed, showing text on its status line. */
function assertFailed(p, text) {
  assert.equal(p.els.status.textContent, text + RESTART);
  assert.equal(p.els.status.className, "failed");
  assert.equal(p.page.testHook().status().phase, "failed");
  assert.equal(p.page.testHook().status().failure, text);
}

const frame = (serial, rows, fill = 0, blackOnWhite = false) => ({
  type: "frame", serial, blackOnWhite, rows: Uint16Array.from(rows), words: new Uint32Array(rows.length * LINE_WORDS).fill(fill),
});
const status = { steps: 12n, icount: 3n, vtime: 40n, stepsPerSecond: 1000, idle: false, tier: 1, compiledSteps: 9n, arrow: null };
const running = () => {
  const p = fakePage();
  p.fromWorker({ type: "started", from: "power-on", peer: true, note: "", checkpoints: true, world: "100" });
  return p;
};
const word = (name) => CADET_KEYS.get(name);
/* A worker's ErrorEvent; prevented records that the page kept it from being reported again. */
const errorEvent = (message) => {
  const event = { message, prevented: false };
  event.preventDefault = () => (event.prevented = true);
  return event;
};

test("a frame is painted at the next animation frame and acknowledged only once painted", () => {
  const p = running();
  p.fromWorker(frame(1, [2, 5], 1));
  assert.equal(p.posted.length, 0, "no acknowledgement before the paint");
  assert.equal(p.page.testHook().status().frames, 0);
  p.paintAll();
  assert.deepEqual(p.drawn, [{ top: 2, bottom: 6 }]);
  assert.deepEqual(p.posted, [{ type: "shown", serial: 1 }]);
  p.fromWorker(frame(2, []));
  p.paintAll();
  assert.deepEqual(p.drawn.length, 1, "a frame with no rows draws nothing");
  assert.deepEqual(p.posted.at(-1), { type: "shown", serial: 2 });
  assert.equal(p.page.testHook().status().frames, 2);
  assert.equal(p.page.testHook().status().phase, "running");
});

test("a frame that fails its check fails the page and is not acknowledged", () => {
  const p = running();
  p.fromWorker(frame(2, [0]));
  assertFailed(p, "the worker sent a bad frame: a frame's serial is not 1");
  assert.equal(p.pending.length, 0);
  assert.equal(p.posted.length, 0);
});

test("a frame before the last one is painted fails the page", () => {
  const p = running();
  p.fromWorker(frame(1, [0]));
  p.fromWorker(frame(2, [0]));
  assertFailed(p, "the worker sent frame 2 before frame 1 was shown");
});

test("each stop report fails the page with what stopped it", () => {
  for (const [report, text] of [
    [{ kind: "halt", upc: 0o1234, steps: 7n }, "stopped after 7 steps: halted at micro-PC 1234"],
    [{ kind: "error", message: "the machine did not start: Error: lm-core.wasm: 404 Not Found", steps: 0n },
      "stopped after 0 steps: the machine did not start: Error: lm-core.wasm: 404 Not Found"],
    [{ kind: "budget", steps: 100n }, "stopped after 100 steps: the step limit is reached"],
  ]) {
    const p = running();
    p.fromWorker({ type: "stop", report });
    assertFailed(p, text);
  }
});

test("frames after a stop still paint the screen the stop left", () => {
  const p = running();
  p.fromWorker({ type: "stop", report: { kind: "budget", steps: 1n } });
  p.fromWorker(frame(1, [0], 1));
  p.paintAll();
  assert.deepEqual(p.posted, [{ type: "shown", serial: 1 }]);
});

test("a message of no known type, or not an object, fails the page", () => {
  const p = running();
  p.fromWorker({ type: "dance" });
  assertFailed(p, "the worker sent an unknown message dance");
  const q = running();
  q.fromWorker(null);
  assertFailed(q, "the worker sent a message that is not an object");
});

test("the worker's errors fail the page, a script that did not load included", () => {
  const p = running();
  p.worker.onerror(errorEvent("Uncaught RangeError: out of bounds"));
  assertFailed(p, "the worker failed: Uncaught RangeError: out of bounds");
  const handled = errorEvent("again");
  p.worker.onerror(handled);
  assert.ok(handled.prevented, "the page handles the worker's error, so the window does not report it again");
  const q = fakePage();
  q.worker.onerror(errorEvent(""));
  assertFailed(q, "the worker failed: its script did not load or stopped with no message");
  const r = running();
  r.worker.onmessageerror({});
  assertFailed(r, "a message from the worker could not be read");
});

test("a page error and an unhandled rejection fail the page", () => {
  const p = fakePage();
  const global = new EventTarget();
  p.page.watch(global);
  global.dispatchEvent(Object.assign(new Event("error"), { message: "Uncaught TypeError: x is not a function" }));
  assertFailed(p, "page error: Uncaught TypeError: x is not a function");
  const q = fakePage();
  const other = new EventTarget();
  q.page.watch(other);
  other.dispatchEvent(Object.assign(new Event("unhandledrejection"), { reason: new TypeError("no such thing") }));
  assertFailed(q, "page error: TypeError: no such thing");
  const r = fakePage();
  const third = new EventTarget();
  r.page.watch(third);
  third.dispatchEvent(Object.assign(new Event("error"), { message: "" }));
  assertFailed(r, "page error: an error with no message");
});

test("the first failure stays on the status line and later ones become notices", () => {
  const p = running();
  p.fromWorker({ type: "stop", report: { kind: "budget", steps: 5n } });
  p.worker.onerror(errorEvent("late"));
  p.fromWorker({ type: "status", status });
  p.fromWorker({ type: "started", from: "power-on", peer: true, note: "", checkpoints: true, world: "100" });
  assertFailed(p, "stopped after 5 steps: the step limit is reached");
  assert.deepEqual(p.notices(), ["also failed: the worker failed: late"]);
});

test("input reaches the worker only while the machine runs and the page has not failed", () => {
  const p = fakePage();
  const hook = p.page.testHook();
  hook.key("A", true);
  assert.equal(p.posted.length, 0, "nothing posts before the machine starts");
  p.fromWorker({ type: "started", from: "power-on", peer: true, note: "", checkpoints: true, world: "100" });
  assert.deepEqual(hook.heldWords(), [], "a key held before the start is released by it");
  hook.key("A", true);
  assert.deepEqual(p.posted, [{ type: "key", word: word("A") }]);
  p.fromWorker({ type: "stop", report: { kind: "budget", steps: 1n } });
  hook.key("A", false);
  assert.equal(p.posted.length, 1, "nothing posts after a failure");
});

test("the Help panel's Type it buttons work only while the machine runs", () => {
  const p = fakePage();
  const disabled = () => p.els.typeButtons.map((button) => button.disabled);
  assert.deepEqual(disabled(), [true, true], "disabled from the start");
  p.page.typeText("(+ 1 2)");
  p.fromWorker({ type: "started", from: "power-on", peer: false, note: "", checkpoints: true, world: "100" });
  assert.deepEqual(disabled(), [false, false]);
  p.fromWorker({ type: "status", status });
  assert.deepEqual(p.typed, [], "text given before the machine ran is not typed");
  p.page.typeText("(+ 1 2)");
  p.fromWorker({ type: "status", status });
  assert.deepEqual(p.typed, ["(+ 1 2)"]);
  p.fromWorker({ type: "stop", report: { kind: "budget", steps: 1n } });
  assert.deepEqual(disabled(), [true, true], "disabled once the page has failed");
  p.page.typeText("(room)");
  p.fromWorker({ type: "status", status: { ...status, icount: status.icount + SPACING } });
  assert.deepEqual(p.typed, ["(+ 1 2)"]);
});

test("Type it clicked while the login waits types after the login, and neither drops the other", () => {
  const p = fakePage();
  p.fromWorker({ type: "started", from: "listener", peer: true, note: "", checkpoints: true, world: "100" });
  const at = (icount) => p.fromWorker({ type: "status", status: { ...status, icount } });
  at(0n);
  p.page.typeText("(+ 1 2)");
  at(1n);
  assert.deepEqual(p.typed, [], "the login's form is first");
  at(FIRST_AFTER);
  at(FIRST_AFTER + 1n);
  assert.deepEqual(p.typed, ["(login 'lispm)"], "SPACING after the login's piece, not sooner");
  at(FIRST_AFTER + SPACING);
  assert.deepEqual(p.typed, ["(login 'lispm)", "(+ 1 2)"]);
  assert.ok(p.notices().some((text) => text.startsWith("logged in as LISPM")));
  assert.ok(!p.notices().some((text) => / did not log in|stopped typing/.test(text)), "the page's own keys drop nothing");
  const words = [];
  new TextInput(null, new Latches(new Keyboard((event) => words.push(event.word)))).text("(login 'lispm)(+ 1 2)");
  assert.deepEqual(p.posted.filter((message) => message.type === "key").map((message) => message.word), words);
});

test("a key the user types drops what the page has not yet typed, the login and Type it alike", () => {
  const p = fakePage();
  p.fromWorker({ type: "started", from: "listener", peer: true, note: "", checkpoints: true, world: "100" });
  const at = (icount) => p.fromWorker({ type: "status", status: { ...status, icount } });
  const long = "(with-open-file (s \"OZ: //download//hello.text\" ':direction ':output) (print 'hello s))";
  at(0n);
  p.page.typeText(long);
  at(FIRST_AFTER);
  at(FIRST_AFTER + SPACING);
  assert.deepEqual(p.typed, ["(login 'lispm)", long.slice(0, PIECE)]);
  p.page.testHook().key("A", true);
  at(FIRST_AFTER + 10n * SPACING);
  assert.equal(p.typed.length, 2, "the user's key dropped what was not yet typed");
  assert.ok(p.notices().includes("the page stopped typing: a key was typed first"));
});

test("a resumed session's note stays on the status line after each run state", () => {
  const p = fakePage();
  const note = "your saved session of 5 Dec 2026, made by an older page";
  p.fromWorker({ type: "started", from: "checkpoint", peer: true, note, checkpoints: true, world: "100" });
  assert.equal(p.els.status.textContent, `running; resumed ${note}`);
  assert.equal(p.els.status.title, "Reset discards it and starts a fresh machine.\n");
  p.fromWorker({ type: "status", status: { ...status, idle: true } });
  assert.equal(p.els.status.textContent, `running, idle; resumed ${note}`);
  assert.match(p.els.status.title, /^Reset discards it and starts a fresh machine\.\nsteps 12, /);
});

test("the worker's status and its storage notices are shown and do not fail the page", () => {
  const p = running();
  p.fromWorker({ type: "status", status });
  assert.equal(p.els.status.textContent, "running");
  assert.equal(p.els.status.title,
    `steps 12, macroinstructions 3, vtime 40 us, ${(1000).toLocaleString()} steps/s, frames 0, compiled microcode on (9 steps)`);
  const storage = "disk changes are not saved this session: the browser's storage quota is exhausted";
  p.fromWorker({ type: "notice", text: storage });
  assert.deepEqual(p.notices(), [storage]);
  const s = p.page.testHook().status();
  assert.equal(s.phase, "running");
  assert.deepEqual(s.run, { steps: "12", icount: "3", vtime: "40", idle: false, compiledSteps: "9", arrow: null });
  assert.equal(s.tier, 1);
  assert.deepEqual(s.notices, [storage]);
  assert.doesNotThrow(() => JSON.stringify(s), "the hook's status is plain JSON");
});

test("notices past the kept count drop the oldest and say how many", () => {
  const p = fakePage();
  for (let i = 0; i < NOTICES_KEPT + 2; i++) p.page.notice(`n${i}`);
  assert.equal(p.notices().length, NOTICES_KEPT);
  assert.equal(p.notices()[0], "n2");
  assert.equal(p.els.notices.title, "2 older notices dropped");
  assert.deepEqual(p.page.testHook().status().notices, p.notices());
});

/* A picked file as far as the page reads one. */
const file = (name, size) => ({ name, size, arrayBuffer: async () => new ArrayBuffer(size) });

const RELEASE_START = { type: "start", disk: { kind: "release", world: "100" }, stepLimit: 0, offerT1: true, coldBoot: false,
  discard: false, unsaved: false };

test("a ready page starts the release disk at once in a new worker, resuming what applies, and enables the restarts", async () => {
  const p = fakePage();
  assert.ok(p.els.restartButtons.every((button) => button.disabled), "no restart before the page is wired");
  p.page.ready("100");
  await settle();
  assert.deepEqual(p.posted, [RELEASE_START], "no cold boot and nothing discarded");
  assert.equal(p.workers.length, 2);
  assert.ok(p.workers[0].terminated, "the worker the page held is ended");
  assert.equal(p.workers[0].onmessage, null, "and is no longer heard");
  assert.equal(p.els.status.textContent, "loading the assets and starting");
  assert.equal(p.page.testHook().status().phase, "starting");
  assert.ok(p.els.restartButtons.every((button) => !button.disabled));
  const q = fakePage();
  q.page.fail("page error: early");
  q.page.ready("100");
  await settle();
  assertFailed(q, "page error: early");
  assert.deepEqual([q.posted, q.workers.length], [[], 1], "a page that failed before it was wired starts nothing");
  assert.ok(q.els.restartButtons.every((button) => button.disabled));
});

test("Reset asks first, then starts a fresh machine on the release disk in a new worker, discarding the saved session", async () => {
  const no = fakePage({ answer: false });
  await no.page.reset();
  assert.deepEqual(no.questions, [RESET_QUESTION]);
  assert.deepEqual([no.posted, no.workers.length], [[], 1], "nothing happens unless the user confirms");
  const p = fakePage();
  p.page.ready("100");
  await settle();
  p.fromWorker({ type: "started", from: "listener", peer: true, note: "", checkpoints: true, world: "100" });
  p.fromWorker(frame(1, [0, 5], 0xffffffff));
  p.paintAll();
  p.fromWorker({ type: "stop", report: { kind: "halt", upc: 8, steps: 5n } });
  assert.equal(p.page.testHook().status().phase, "failed");
  const [before, drawn] = [p.workers.at(-1), p.drawn.length];
  p.posted.length = 0;
  await p.page.reset();
  assert.deepEqual(p.questions, [RESET_QUESTION]);
  assert.deepEqual(p.posted, [{ ...RELEASE_START, discard: true }]);
  assert.ok(before.terminated && before.onmessage === null, "the old worker is ended and no longer heard");
  assert.equal(p.workers.length, 3);
  const s = p.page.testHook().status();
  assert.deepEqual([s.phase, s.failure, s.frames, p.els.status.className], ["starting", null, 0, ""],
    "a restart is the way on from a stopped machine");
  assert.equal(p.els.exportButton.disabled, true, "nothing to export until the new machine runs");
  assert.deepEqual(p.drawn.slice(drawn), [{ top: 0, bottom: SCREEN_HEIGHT }], "the screen goes dark as at power-on");
  assert.equal(p.page.screen.next, 1);
  assert.ok(p.page.screen.pixels.every((byte, i) => byte === (i % 4 === 3 ? 255 : 0)), "every pixel black");
  /* The new machine's first frame applies, and it logs in again from the shipped checkpoint. */
  p.fromWorker({ type: "started", from: "listener", peer: true, note: "", checkpoints: true, world: "100" });
  p.fromWorker(frame(1, [0]));
  assert.equal(p.page.testHook().status().failure, null);
  assert.equal(p.page.testHook().status().phase, "running");
});

test("Cold boot asks first, then boots the running machine's disk from power-on in a new worker, its changes kept", async () => {
  const no = fakePage({ answer: false });
  await no.page.coldBoot();
  assert.deepEqual(no.questions, [COLD_BOOT_QUESTION]);
  assert.deepEqual([no.posted, no.workers.length], [[], 1]);
  const p = fakePage();
  p.page.ready("100");
  await settle();
  await p.page.coldBoot();
  assert.deepEqual(p.posted, [RELEASE_START, { ...RELEASE_START, coldBoot: true }]);
  assert.ok(p.workers[1].terminated);
  /* After Boot image, Cold boot boots the picked image again, read anew. */
  await p.page.bootPicked(file("disk.img", 1024));
  await p.page.coldBoot();
  const [picked, cold] = p.posted.slice(2);
  assert.deepEqual([picked.disk.kind, picked.coldBoot, cold.disk.kind, cold.coldBoot, cold.discard],
    ["user", false, "user", true, false]);
  assert.equal(cold.disk.bytes.byteLength, 1024);
  assert.notEqual(cold.disk.bytes, picked.disk.bytes, "the file is read again for the cold boot");
  assert.equal(p.workers.length, 5);
});

test("a shared link's session starts unsaved; Reset and Cold boot keep it so and discard nothing; a World choice saves again",
  async () => {
    const p = fakePage();
    p.page.ready("304", { unsaved: true });
    await settle();
    const shared = { ...RELEASE_START, disk: { kind: "release", world: "304" }, unsaved: true };
    assert.deepEqual(p.posted, [shared]);
    p.fromWorker({ type: "started", from: "listener", peer: true, note: "", checkpoints: false, world: "304" });
    await p.page.reset();
    assert.deepEqual(p.questions, [SHARED_RESET_QUESTION], "Reset says the saved session stays");
    await p.page.coldBoot();
    assert.deepEqual(p.posted.slice(1), [shared, { ...shared, coldBoot: true }], "neither discards nor saves");
    await p.page.bootWorld("100");
    await p.page.reset();
    assert.deepEqual(p.posted.slice(3), [RELEASE_START, { ...RELEASE_START, discard: true }]);
    assert.equal(p.questions.at(-1), RESET_QUESTION);
  });

/* A ready page whose machine runs from the shipped Listener checkpoint, its login typed; at(icount) is a status. */
async function loggedIn() {
  const p = fakePage();
  p.page.ready("100");
  await settle();
  p.fromWorker({ type: "started", from: "listener", peer: true, note: "", checkpoints: false, world: "100" });
  const at = (icount) => p.fromWorker({ type: "status", status: { ...status, icount } });
  at(0n);
  at(FIRST_AFTER);
  return { ...p, at };
}

test("a shared link's short form is typed after the login", async () => {
  const p = await loggedIn();
  await p.page.runShared(sharedRun("(+ 1 2)"));
  p.at(FIRST_AFTER + SPACING);
  assert.deepEqual(p.typed, ["(login 'lispm)", "(+ 1 2)"]);
});

test("a shared link's long code is uploaded as shared.lisp, and its LOAD is typed only once the worker took it", async () => {
  const code = `(defun f (x) (* x x))\n${"(print (f 3))\n".repeat(30)}`;
  const run = sharedRun(code);
  const p = await loggedIn();
  const running = p.page.runShared(run);
  await settle();
  const upload = p.posted.find((message) => message.type === "upload");
  assert.equal(upload.name, "shared.lisp");
  assert.equal(new TextDecoder().decode(upload.bytes), `${code.trim()}\n`);
  assert.equal(run.bytes.byteLength, upload.bytes.byteLength, "the run keeps its bytes: a copy is transferred");
  p.at(FIRST_AFTER + SPACING);
  assert.deepEqual(p.typed, ["(login 'lispm)"], "nothing typed before the upload is answered");
  p.fromWorker({ type: "uploaded", name: "shared.lisp", refused: null });
  await running;
  for (let i = 2n; i < 5n; i++) p.at(FIRST_AFTER + i * SPACING);
  assert.equal(p.typed.slice(1).join(""), '(load "OZ: //upload//shared.lisp")');
  /* Another upload of that name, the user's or a second Run, is refused, and its LOAD is not typed. */
  await p.page.runShared(run);
  assert.equal(p.notices().at(-1), "the shared code was not run: shared.lisp: a file of that name, ignoring case, is uploaded already");
  for (let i = 5n; i < 8n; i++) p.at(FIRST_AFTER + i * SPACING);
  assert.equal(p.typed.slice(1).join(""), '(load "OZ: //upload//shared.lisp")');
});

test("a shared link's code is not typed when its upload is refused or the machine is not running", async () => {
  const p = await loggedIn();
  const running = p.page.runShared(sharedRun("(print 1)\n(print 2)"));
  await settle();
  p.fromWorker({ type: "uploaded", name: "shared.lisp", refused: "the store is full" });
  await running;
  p.at(FIRST_AFTER + 5n * SPACING);
  assert.deepEqual(p.typed, ["(login 'lispm)"]);
  assert.deepEqual(p.notices().slice(-2), ["upload shared.lisp refused: the store is full",
    "the shared code was not run: its file was not uploaded"]);
  const q = fakePage();
  await q.page.runShared(sharedRun("(+ 1 2)"));
  assert.deepEqual(q.notices(), ["the shared code was not run: the machine is not running"]);
});

test("a demo's files are uploaded one after another, and its form typed only once the worker took every one", async () => {
  const files = [{ name: "doom.lisp", bytes: new TextEncoder().encode("(doom-play)\n") },
    { name: "render.qfasl", bytes: new Uint8Array([0x68, 0xc6, 0xb0, 0x73, 0x00, 0xff, 0x0d]) }];
  const p = await loggedIn();
  const running = p.page.uploadAndType(files, "(load 1)", "Doom");
  await settle();
  assert.deepEqual(p.posted.filter((message) => message.type === "upload").map((message) => message.name), ["doom.lisp"],
    "the second waits for the first's answer");
  p.fromWorker({ type: "uploaded", name: "doom.lisp", refused: null });
  await settle();
  const uploads = p.posted.filter((message) => message.type === "upload");
  assert.deepEqual(uploads.map((message) => message.name), ["doom.lisp", "render.qfasl"]);
  assert.deepEqual([...new Uint8Array(uploads[1].bytes)], [0x68, 0xc6, 0xb0, 0x73, 0x00, 0xff, 0x0d], "a binary file's bytes as given");
  p.at(FIRST_AFTER + SPACING);
  assert.deepEqual(p.typed, ["(login 'lispm)"], "nothing typed before the last upload is answered");
  p.fromWorker({ type: "uploaded", name: "render.qfasl", refused: null });
  assert.equal(await running, true);
  p.at(FIRST_AFTER + 2n * SPACING);
  assert.equal(p.typed.slice(1).join(""), "(load 1)");
  /* A second Run finds the names taken: nothing more is typed. */
  assert.equal(await p.page.uploadAndType(files, "(load 1)", "Doom"), false);
  assert.equal(p.notices().at(-1), "Doom was not run: doom.lisp: a file of that name, ignoring case, is uploaded already");
  assert.equal(p.posted.filter((message) => message.type === "upload").length, 2, "a refused batch posts nothing");
  /* A batch with no room for all of its files posts none of them. */
  const big = ["a", "b", "c", "d", "e"].map((name) => ({ name: `${name}.map`, bytes: new Uint8Array(15 * 1024 * 1024) }));
  assert.equal(await p.page.uploadAndType(big, "(load 1)", "Doom"), false);
  assert.equal(p.notices().at(-1), "Doom was not run: the uploads would pass 64 MiB in all");
  assert.equal(p.posted.filter((message) => message.type === "upload").length, 2);
});

test("the run light is dark until the machine runs, lit while it runs and red once the page fails", async () => {
  const p = fakePage();
  const light = () => [p.els.light.className, p.els.light.title, p.els.light.getAttribute("aria-label")];
  assert.deepEqual(light(), ["off", "Run light off: the machine is not running", "Run light off: the machine is not running"]);
  p.page.ready("100");
  await settle();
  assert.equal(p.page.testHook().status().phase, "starting");
  assert.equal(p.els.light.className, "off", "starting is not yet running");
  p.fromWorker({ type: "started", from: "power-on", peer: true, note: "", checkpoints: true, world: "100" });
  assert.deepEqual(light(), ["on", "Run light on: the machine is running", "Run light on: the machine is running"]);
  p.fromWorker({ type: "stop", report: { kind: "halt", upc: 8, steps: 5n } });
  assert.equal(p.page.testHook().status().phase, "failed");
  assert.deepEqual(light(), ["failed", "Run light red: the machine has stopped or the page failed",
    "Run light red: the machine has stopped or the page failed"]);
  const q = fakePage();
  q.page.fail("early");
  assert.equal(q.els.light.className, "failed", "a page that fails before starting shows red");
});

test("the host pointer is hidden over the screen only while the machine runs", async () => {
  const css = readFileSync(new URL("../../web/style.css", import.meta.url), "utf8").replace(/\/\*[\s\S]*?\*\//g, "");
  const hiding = [...css.matchAll(/([^{}]*)\{[^}]*cursor:\s*none[^}]*\}/g)].map((rule) => rule[1].trim());
  assert.deepEqual(hiding, ['#screen[data-phase="running"]'], "only the running screen hides the pointer");
  const p = fakePage();
  const phase = () => p.els.screen.dataset.phase;
  assert.equal(phase(), "loading");
  p.page.ready("100");
  assert.equal(phase(), "starting");
  p.fromWorker({ type: "started", from: "power-on", peer: true, note: "", checkpoints: true, world: "100" });
  assert.equal(phase(), "running");
  p.fromWorker({ type: "stop", report: { kind: "halt", upc: 8, steps: 5n } });
  assert.equal(phase(), "failed", "a stopped machine shows the pointer again");
  const q = fakePage();
  q.page.fail("early");
  assert.equal(q.els.screen.dataset.phase, "failed");
});

test("Boot image starts a picked disk in a new worker, its buffer transferred, and a missing pick is a notice", async () => {
  const p = fakePage();
  await p.page.bootPicked(undefined);
  assert.deepEqual([p.posted, p.workers.length], [[], 1]);
  assert.deepEqual(p.notices(), ["Boot image: choose a disk image first"]);
  assert.equal(p.page.testHook().status().failure, null, "a missing pick is not a failure");
  await p.page.bootPicked(file("disk.img", 1024));
  const [message] = p.posted;
  assert.deepEqual([message.disk.kind, message.disk.bytes.byteLength, message.coldBoot, message.discard],
    ["user", 1024, false, false]);
  assert.deepEqual(p.transferred, [[message.disk.bytes]]);
  assert.ok(p.workers[0].terminated);
});

test("a restart while a picked disk is read abandons that start, which posts and reports nothing", async () => {
  const p = fakePage();
  let release;
  const held = new Promise((resolve) => (release = resolve));
  const reading = p.page.bootPicked({ name: "slow.img", size: 8, arrayBuffer: () => held });
  await p.page.bootPicked(file("disk.img", 1024));
  release(new ArrayBuffer(8));
  await reading;
  assert.deepEqual(p.posted.map((message) => message.disk.bytes.byteLength), [1024], "only the later start reaches a worker");
  assert.equal(p.page.testHook().status().failure, null);
});

test("Reset discards the running disk's saved changes: a picked disk is reset onto itself", async () => {
  const p = fakePage();
  await p.page.bootPicked(file("disk.img", 1024));
  await p.page.reset();
  const [, reset] = p.posted;
  assert.deepEqual([reset.disk.kind, reset.disk.bytes.byteLength, reset.coldBoot, reset.discard], ["user", 1024, false, true]);
});

test("a restart's old machine is gone from the page: its uploads are not posted to the next, and the storage line is reset", async () => {
  const p = running();
  p.fromWorker({ type: "storage", saved: true, text: "changes are saved in this browser" });
  let release;
  const held = new Promise((resolve) => (release = resolve));
  void p.page.upload([{ name: "notes.text", size: 4, arrayBuffer: () => held }]);
  await settle();
  await p.page.coldBoot();
  assert.equal(p.els.storage.textContent, "Disk: not opened yet");
  release(new ArrayBuffer(4));
  await settle();
  assert.deepEqual(p.posted.map((message) => message.type), ["start"], "the old machine's upload never reaches the new worker");
});

test("an asset the worker cannot fetch or check fails the page with the worker's reason", async () => {
  for (const reason of ["promh.mcr: 404 Not Found", "disk-sys-100-0.img: its SHA-256 is 00, not the manifest's 11",
    "the disk file is not whole 1024-byte blocks"]) {
    const p = fakePage();
    p.page.ready("100");
    await settle();
    const message = `the machine did not start: ${String(new AssetError(reason))}`;
    p.fromWorker({ type: "stop", report: { kind: "error", message, steps: 0n } });
    assertFailed(p, `stopped after 0 steps: ${message}`);
  }
});

test("a picked disk too large or empty fails the page as not started", async () => {
  const p = fakePage();
  await p.page.bootPicked(file("big.img", DISK_MAX_BYTES + 1));
  assertFailed(p, `not started: Error: big.img: larger than ${DISK_MAX_BYTES} bytes`);
  assert.equal(p.posted.length, 0);
  const q = fakePage();
  await q.page.bootPicked(file("empty.img", 0));
  assertFailed(q, `not started: Error: the worker would refuse it: the disk image is empty or larger than ${DISK_MAX_BYTES} bytes`);
  assert.equal(q.posted.length, 0, "the page refuses what the worker would refuse with only a notice");
});

test("a failure while a picked disk is read leaves the page failed and starts nothing", async () => {
  const p = fakePage();
  let release;
  const held = new Promise((resolve) => (release = resolve));
  const reading = p.page.bootPicked({ name: "disk.img", size: 8, arrayBuffer: () => held });
  p.page.fail("page error: boom");
  release(new ArrayBuffer(8));
  await reading;
  assert.equal(p.posted.length, 0, "no machine starts behind a failed page");
  assertFailed(p, "page error: boom");
});

test("a worker message whose fields are malformed fails the page, and the hook still answers", () => {
  for (const [data, type] of [
    [{ type: "status" }, "status"],
    [{ type: "status", status: { ...status, steps: 12 } }, "status"],
    [{ type: "status", status: { ...status, stepsPerSecond: "fast" } }, "status"],
    [{ type: "status", status: { ...status, tier: 2 } }, "status"],
    [{ type: "status", status: { ...status, compiledSteps: 9 } }, "status"],
    [{ type: "status", status: { ...status, idle: 0 } }, "status"],
    [{ type: "notice", text: 7 }, "notice"],
    [{ type: "stop" }, "stop"],
    [{ type: "stop", report: { kind: "halt", steps: 1n } }, "stop"],
    [{ type: "stop", report: { kind: "error", message: 3, steps: 1n } }, "stop"],
    [{ type: "stop", report: { kind: "budget", steps: "1" } }, "stop"],
    [{ type: "stop", report: { kind: "melt", steps: 1n } }, "stop"],
  ]) {
    const p = running();
    p.fromWorker(data);
    assertFailed(p, `the worker sent a malformed ${type} message`);
    const s = p.page.testHook().status();
    assert.equal(s.run, null, "a malformed status is not kept");
    assert.doesNotThrow(() => JSON.stringify(s));
  }
});

test("a picked disk that cannot be read, or a worker that refuses the post, fails the page with the reason", async () => {
  const p = fakePage();
  await p.page.bootPicked({ name: "disk.img", size: 8, arrayBuffer: () => Promise.reject(new DOMException("gone", "NotReadableError")) });
  assertFailed(p, "not started: NotReadableError: gone");
  const q = fakePage();
  q.fake.post = () => { throw new DOMException("cannot clone", "DataCloneError"); };
  q.page.ready("100");
  await settle();
  assertFailed(q, "not started: DataCloneError: cannot clone");
});

test("fileBytes refuses a file by its size before reading it", async () => {
  let read = false;
  await assert.rejects(fileBytes({ name: "f", size: 9, arrayBuffer: async () => (read = true) }, 8), /^Error: f: larger than 8 bytes$/);
  assert.equal(read, false);
});

test("the screen digest is SHA-256 of the screen's PBM, the form lm boot --screen writes", async () => {
  const p = running();
  const blank = createHash("sha256").update(new Screen().pbm()).digest("hex");
  assert.equal(await p.page.testHook().screenDigest(), blank);
  p.fromWorker(frame(1, [0], 0b101));
  const digest = await p.page.testHook().screenDigest();
  assert.notEqual(digest, blank);
  assert.equal(digest, createHash("sha256").update(p.page.screen.pbm()).digest("hex"));
});

test("the rows digest is SHA-256 of the PBM's pixels in those rows alone, and refuses rows off the screen", async () => {
  const p = running();
  p.fromWorker(frame(1, [2], 0b101));
  const hook = p.page.testHook();
  /* The PBM's pixels with its header and line breaks removed, as a test cuts lm boot --screen's dump. */
  const pixels = new TextDecoder().decode(p.page.screen.pbm()).split("\n").slice(2).join("");
  const rows = (top, bottom) => createHash("sha256").update(pixels.slice(top * 768, bottom * 768)).digest("hex");
  assert.equal(await hook.rowsDigest(0, 2), rows(0, 2));
  assert.equal(await hook.rowsDigest(2, 3), rows(2, 3));
  assert.notEqual(await hook.rowsDigest(2, 3), await hook.rowsDigest(1, 2), "row 2 holds the frame's two pixels");
  assert.equal(pixels.slice(2 * 768, 3 * 768), ("101" + "0".repeat(29)).repeat(24), "each word's 1 bits are 1s in the dump");
  for (const [top, bottom] of [[-1, 2], [2, 2], [0, 964], [0.5, 2]])
    await assert.rejects(hook.rowsDigest(top, bottom), RangeError);
});

test("the screen's PBM is P1 with a 1 for a 1 bit under either polarity, 70 pixels a line", () => {
  for (const blackOnWhite of [false, true]) {
    const screen = new Screen();
    screen.apply(frame(1, [0], 0b101, blackOnWhite));
    const text = new TextDecoder().decode(screen.pbm());
    const header = `P1\n${SCREEN_WIDTH} ${SCREEN_HEIGHT}\n`;
    assert.ok(text.startsWith(header));
    const body = text.slice(header.length);
    assert.equal(body.replaceAll("\n", "").length, SCREEN_WIDTH * SCREEN_HEIGHT);
    assert.equal(body.slice(0, 6), "101000");
    assert.equal(body.split("\n")[0].length, 71, "the first line ends after pixel 70");
    assert.ok(!body.endsWith("\n"));
  }
});

test("the hook injects keys and the mouse through the page's own keyboard and mouse and reports what is held", () => {
  const p = running();
  const hook = p.page.testHook();
  hook.key("Left Shift", true);
  hook.key("A", true);
  assert.deepEqual(hook.heldWords(), [word("Left Shift"), word("A")]);
  hook.mouse(3.5, -2, 1);
  assert.equal(hook.heldSwitches(), 1);
  hook.key("A", false);
  hook.key("Left Shift", false);
  hook.mouse(0.5, 0, 0);
  assert.deepEqual(hook.heldWords(), []);
  assert.equal(hook.heldSwitches(), 0);
  assert.deepEqual(p.posted, [
    { type: "key", word: word("Left Shift") }, { type: "key", word: word("A") },
    { type: "mouse", dx: 3, dy: -2, switches: 1 },
    { type: "key", word: word("A") | RELEASE_BIT }, { type: "key", word: word("Left Shift") | RELEASE_BIT },
    { type: "mouse", dx: 1, dy: 0, switches: 0 },
  ]);
});

test("the hook refuses a key it cannot name and a mouse event out of range", () => {
  const hook = running().page.testHook();
  assert.throws(() => hook.key("NoSuchKey", true), RangeError);
  assert.throws(() => hook.key({}, true), RangeError);
  assert.throws(() => hook.key("A", "yes"), TypeError);
  assert.throws(() => hook.mouse(Infinity, 0, 0), RangeError);
  assert.throws(() => hook.mouse(0, 0, 8), RangeError);
  assert.throws(() => hook.mouse(0, 0, 1.5), RangeError);
});

test("the test hook is wanted only when the query string names it", () => {
  assert.equal(testHookWanted(""), false);
  assert.equal(testHookWanted("?prom=x"), false);
  assert.equal(testHookWanted("?test-hook"), true);
  assert.equal(testHookWanted("?a=1&test-hook=1"), true);
});

/* Runs web/index.html's early handler over a fake document and window; answers the status element and the window. */
function earlyHandler() {
  const html = readFileSync(new URL("../../web/index.html", import.meta.url), "utf8");
  const script = html.match(/<script>([\s\S]*?)<\/script>/)[1];
  const status = new FakeElement();
  const window = new EventTarget();
  new Function("document", "addEventListener", script)(
    { getElementById: (id) => (id === "status" ? status : null) }, window.addEventListener.bind(window));
  return { status, window };
}

test("before any module runs the early handler shows a failure, and it stands down once the page owns the status", () => {
  const { status, window } = earlyHandler();
  window.dispatchEvent(Object.assign(new Event("error"), { message: "Uncaught Error: the page has no #palette" }));
  assert.equal(status.textContent, "page error: Uncaught Error: the page has no #palette" + RESTART);
  assert.equal(status.className, "failed");
  window.dispatchEvent(Object.assign(new Event("unhandledrejection"), { reason: "later" }));
  assert.equal(status.textContent, "page error: Uncaught Error: the page has no #palette" + RESTART, "the first failure stays");
  const unloaded = earlyHandler();
  unloaded.window.dispatchEvent(new Event("error"));
  assert.equal(unloaded.status.textContent, "page error: a script or resource did not load" + RESTART,
    "main.js not loading has no message");
  const rejected = earlyHandler();
  rejected.window.dispatchEvent(Object.assign(new Event("unhandledrejection"), { reason: "boom" }));
  assert.equal(rejected.status.textContent, "page error: boom" + RESTART);
  const owned = earlyHandler();
  owned.status.textContent = "running";
  owned.status.setAttribute("data-page");
  owned.window.dispatchEvent(Object.assign(new Event("error"), { message: "later" }));
  assert.equal(owned.status.textContent, "running", "the page's own handlers own the status line");
});

/* The globals the loads below replace, restored once the file's tests end. */
const GLOBALS = ["document", "window", "addEventListener", "location", "history", "requestAnimationFrame", "ResizeObserver", "matchMedia",
  "devicePixelRatio", "ImageData", "Worker", "self", "reportError", "MessageChannel"];
const saved = Object.fromEntries(GLOBALS.map((name) => [name, Object.getOwnPropertyDescriptor(globalThis, name)]));
after(() => {
  for (const [name, descriptor] of Object.entries(saved)) {
    if (descriptor === undefined) delete globalThis[name];
    else Object.defineProperty(globalThis, name, descriptor);
  }
});

test("the worker reports a rejection nothing handles as an uncaught error, which reaches the page's Worker.onerror", async () => {
  const scope = Object.assign(new EventTarget(), { postMessage() {} });
  const reported = [];
  /* A channel that holds no port open, so the test process can end. */
  const MessageChannel = class { port1 = {}; port2 = { postMessage() {} }; };
  Object.assign(globalThis, { self: scope, reportError: (error) => reported.push(error), MessageChannel });
  await import("../../web/worker.ts");
  const reason = new Error("lost");
  const event = Object.assign(new Event("unhandledrejection", { cancelable: true }), { reason });
  scope.dispatchEvent(event);
  assert.deepEqual(reported, [reason]);
  assert.ok(event.defaultPrevented, "not also logged as an unhandled rejection");
});

test("the storage line says whether the disk is saved and, once it is, the browser's answer to keeping it", async () => {
  let asked = 0;
  const p = fakePage({ persistence: { persist: async () => (asked++, true) } });
  p.fromWorker({ type: "storage", saved: true, text: "changes are saved in this browser" });
  assert.equal(p.els.storage.textContent, "Disk: changes are saved in this browser; asking the browser to keep it");
  await settle();
  assert.equal(p.els.storage.textContent,
    "Disk: changes are saved in this browser; the browser keeps it until this site's data is cleared");
  p.fromWorker({ type: "storage", saved: true, text: "changes are saved in this browser" });
  assert.equal(asked, 1, "the page asks once");
  assert.deepEqual(p.notices(), [], "a saved disk is not a notice");
  const lost = "changes stay in memory: another tab holds the saved disk";
  p.fromWorker({ type: "storage", saved: false, text: lost });
  assert.equal(p.els.storage.textContent, `Disk: ${lost}`, "no persistence answer beside a disk that is not saved");
  assert.deepEqual(p.notices(), [`disk: ${lost}`]);
  assert.equal(p.page.testHook().status().storage, `Disk: ${lost}`);
  assert.equal(p.page.testHook().status().phase, "loading", "a storage report before the machine starts does not fail the page");
});

test("a browser with no persistent storage, or one that refuses it, says the disk may be cleared", async () => {
  for (const [persistence, answer] of [
    [undefined, "this browser offers no persistent storage, so it may be cleared when space runs low"],
    [{ persist: async () => false }, "the browser refused persistent storage, so it may be cleared when space runs low"],
  ]) {
    const p = fakePage({ persistence });
    p.fromWorker({ type: "storage", saved: true, text: "saved" });
    await settle();
    assert.equal(p.els.storage.textContent, `Disk: saved; ${answer}`);
  }
});

test("export is enabled once the machine runs, one at a time, and its image is handed to the browser's save", async () => {
  const p = fakePage();
  p.page.ready("100");
  await settle();
  assert.equal(p.els.exportButton.disabled, true, "nothing to export before the machine runs");
  p.fromWorker({ type: "started", from: "power-on", peer: true, note: "", checkpoints: true, world: "100" });
  assert.equal(p.els.exportButton.disabled, false);
  p.posted.length = 0;
  p.page.exportDisk();
  assert.deepEqual(p.posted, [{ type: "export" }]);
  assert.equal(p.els.exportButton.disabled, true, "one export at a time");
  const image = new ArrayBuffer(3 * 2 ** 20);
  p.fromWorker({ type: "disk-image", image });
  assert.deepEqual(p.saved, [{ parts: [image], name: EXPORT_NAME }]);
  assert.equal(p.els.exportButton.disabled, false);
  assert.deepEqual(p.notices(), [`the disk image, ${image.byteLength.toLocaleString()} bytes (3.0 MiB), ` +
    `is offered for saving as ${EXPORT_NAME}`]);
  p.page.exportDisk();
  p.fromWorker({ type: "disk-image", image: null, reason: "no machine runs" });
  assert.equal(p.saved.length, 1);
  assert.equal(p.els.exportButton.disabled, false);
  assert.equal(p.notices().at(-1), "export refused: no machine runs");
});

test("a browser save that throws is an export notice, not a page failure", () => {
  const p = running();
  p.page.exportDisk();
  p.saved.push = () => { throw new RangeError("the blob is too large"); };
  p.fromWorker({ type: "disk-image", image: new ArrayBuffer(8) });
  assert.equal(p.page.testHook().status().phase, "running");
  assert.equal(p.els.exportButton.disabled, false);
  assert.equal(p.notices().at(-1), "export failed: the browser did not take the disk image (RangeError: the blob is too large)");
});

test("export stays available after the page fails, since the worker still holds the disk", () => {
  const p = running();
  p.fromWorker({ type: "stop", report: { kind: "budget", steps: 1n } });
  assert.equal(p.els.exportButton.disabled, false, "the button stays enabled");
  p.page.exportDisk();
  assert.deepEqual(p.posted, [{ type: "export" }]);
});

test("the hidden message reaches the worker only once its machine runs", () => {
  const p = fakePage();
  p.page.hidden();
  assert.deepEqual(p.posted, []);
  p.fromWorker({ type: "started", from: "power-on", peer: true, note: "", checkpoints: true, world: "100" });
  p.page.hidden();
  assert.deepEqual(p.posted, [{ type: "hidden" }]);
});

test("a malformed storage or disk-image message fails the page and saves nothing", () => {
  for (const [data, type] of [
    [{ type: "storage", text: "saved" }, "storage"],
    [{ type: "storage", saved: "yes", text: "saved" }, "storage"],
    [{ type: "storage", saved: true, text: 1 }, "storage"],
    [{ type: "disk-image" }, "disk-image"],
    [{ type: "disk-image", image: new Uint8Array(4) }, "disk-image"],
    [{ type: "disk-image", image: null }, "disk-image"],
    [{ type: "disk-image", image: null, reason: 5 }, "disk-image"],
  ]) {
    const p = running();
    p.page.exportDisk();
    p.fromWorker(data);
    assertFailed(p, `the worker sent a malformed ${type} message`);
    assert.deepEqual(p.saved, []);
    assert.equal(p.els.storage.textContent, "");
  }
});

/* Every id web/index.html gives an element, so the fake document never lacks one the page looks up. */
const PAGE_IDS = [...readFileSync(new URL("../../web/index.html", import.meta.url), "utf8").matchAll(/\sid="([^"]+)"/g)]
  .map((match) => match[1]);

/*
 * Loads web/main.ts afresh over fake globals: a document holding the
 * page's elements, a window and a worker that records its messages.
 * Answers the globals for inspection.
 */
let loads = 0;
async function loadMain({ search = "", hash = "", context = { putImageData() {}, drawImage() {} }, stored = [] } = {}) {
  const elements = Object.fromEntries(PAGE_IDS.map((id) => [id, new FakeElement()]));
  elements.screen.getContext = () => context;
  const document = Object.assign(new EventTarget(), {
    getElementById: (id) => elements[id] ?? null,
    /* The canvas web/main.ts keeps off the page has the same 2D context as the screen. */
    createElement: () => Object.assign(new FakeElement(), { getContext: () => context }),
    querySelectorAll: () => [],
    documentElement: { clientWidth: 1024 },
    activeElement: null, visibilityState: "visible",
  });
  const window = new EventTarget();
  const workers = [];
  const kept = new Map(stored);
  const replaced = [];
  const storage = { getItem: (key) => kept.get(key) ?? null, setItem: (key, value) => kept.set(key, value) };
  Object.assign(globalThis, {
    document, window,
    addEventListener: window.addEventListener.bind(window),
    /* The page looks for Doom's files.json as it loads: this build has none, and no test reaches the network. */
    fetch: async () => new Response("", { status: 404 }),
    location: { search, hash, origin: "http://127.0.0.1:8000", pathname: "/index.html", href: `http://127.0.0.1:8000/index.html${search}${hash}` },
    history: { state: null, replaceState: (state, unused, url) => replaced.push(url) },
    confirm: () => true,
    localStorage: storage,
    requestAnimationFrame: () => 0, devicePixelRatio: 1,
    getComputedStyle: () => ({ paddingLeft: "0px", paddingRight: "0px", paddingTop: "0px", paddingBottom: "0px",
      getPropertyValue: () => "" }),
    ResizeObserver: class { observe() {} },
    matchMedia: () => new EventTarget(),
    ImageData: class { constructor(data) { this.data = data; } },
    Worker: class {
      constructor(url) { this.url = String(url); this.posted = []; this.terminated = false; workers.push(this); }
      postMessage(message) { this.posted.push(message); }
      terminate() { this.terminated = true; }
    },
  });
  await import(`../../web/main.ts?load=${++loads}`);

  return { elements, window, workers, kept, replaced };
}

/* The elements under element, depth first. */
const descendants = (element) => (element.children ?? []).flatMap((child) => [child, ...descendants(child)]);

test("Help's Type it types its form into the running machine as the soft keyboard's text path does", async () => {
  const { elements, workers } = await loadMain();
  const buttons = descendants(elements["help-body"]).filter((element) => element.textContent === "Type it");
  assert.ok(buttons.length > 28, "a Type it button for every form of the tour");
  assert.ok(buttons.every((button) => button.disabled), "disabled before the machine runs");
  workers[0].onmessage({ data: { type: "started", from: "power-on", peer: false, note: "", checkpoints: true, world: "100" } });
  assert.ok(buttons.every((button) => !button.disabled), "enabled while it runs");
  /* The button of (+ 1 2), a form short enough to go in one piece; the panel shows each world's tour in the manifest's
     order, and each item's steps, then what you see. */
  const forms = WORLDS.flatMap((world) => tourFor(world.name)).flatMap((section) => section.items)
    .flatMap((item) => [...item.steps, ...item.see])
    .filter((part) => typeof part === "object" && "type" in part).map(typedText);
  assert.equal(forms.length, buttons.length);
  buttons[forms.indexOf("(+ 1 2)")].onclick();
  workers[0].onmessage({ data: { type: "status", status } });
  const words = [];
  new TextInput(null, new Latches(new Keyboard((event) => words.push(event.word)))).text("(+ 1 2)");
  assert.deepEqual(workers[0].posted.filter((message) => message.type === "key").map((message) => message.word), words);
  assert.equal(globalThis.location.hash, "", "the panel closes");
  workers[0].onmessage({ data: { type: "stop", report: { kind: "budget", steps: 1n } } });
  assert.ok(buttons.every((button) => button.disabled), "disabled once the page has failed");
});

test("a demo's Run types its form into the running machine, closes the panel and says how to stop it", async () => {
  const { elements, workers } = await loadMain();
  const runs = descendants(elements["demos-body"]).filter((element) => element.textContent === "Run");
  /* Each world's demos, in the manifest's order, each world's followed by Doom where it may run (hidden: this build has none). */
  const demos = WORLDS.flatMap((world) => [...demosFor(world.name), ...DOOM.worlds.includes(world.name) ? [DOOM] : []]);
  assert.equal(runs.length, demos.length, "a Run button for every world's every demo");
  assert.ok(runs.every((button) => button.disabled), "disabled before the machine runs");
  workers[0].onmessage({ data: { type: "started", from: "power-on", peer: false, note: "", checkpoints: true, world: "100" } });
  assert.ok(runs.every((button) => !button.disabled), "enabled while it runs");
  globalThis.location.hash = "#demos";
  const qix = demos.findIndex((demo) => demo.form === "(hacks:qix)");
  runs[qix].onclick();
  workers[0].onmessage({ data: { type: "status", status } });
  const words = [];
  new TextInput(null, new Latches(new Keyboard((event) => words.push(event.word)))).text("(hacks:qix)");
  assert.deepEqual(workers[0].posted.filter((message) => message.type === "key").map((message) => message.word), words,
    "the form alone, no RETURN: the Listener reads it at its closing parenthesis");
  assert.equal(globalThis.location.hash, "", "the panel closes");
  assert.deepEqual(elements.notices.children.map((item) => item.textContent), [runNotice(demos[qix])]);
  assert.equal(runNotice(demos[qix]), "Qix: Any key stops it.");
  workers[0].onmessage({ data: { type: "stop", report: { kind: "budget", steps: 1n } } });
  assert.ok(runs.every((button) => button.disabled), "disabled once the page has failed");
});

test("the page starts the release disk by itself in its worker and enables the restarts, with no hook unless asked", async () => {
  const { elements, window, workers } = await loadMain();
  await settle();
  assert.equal(workers.length, 1);
  assert.match(workers[0].url, /worker\.js$/);
  assert.deepEqual(workers[0].posted, [RELEASE_START]);
  assert.equal(elements.status.textContent, "loading the assets and starting");
  for (const id of ["reset", "cold-boot", "start-file"]) assert.equal(elements[id].disabled, false, id);
  assert.equal(elements["run-light"].className, "off");
  workers[0].onmessage({ data: { type: "started", from: "power-on", peer: true, note: "", checkpoints: true, world: "100" } });
  assert.equal(elements["run-light"].className, "on", "the document's run light is the page's");
  assert.equal(elements.screen.dataset.phase, "running", "the document's screen carries the page's phase");
  assert.ok(elements.status.hasAttribute("data-page"), "the early handler stands down");
  assert.equal(TEST_HOOK_GLOBAL in window, false);
  window.dispatchEvent(Object.assign(new Event("unhandledrejection"), { reason: "boom" }));
  assert.equal(elements.status.textContent, "page error: boom" + RESTART);
  workers[0].onerror(errorEvent("late"));
  assert.equal(elements.notices.children.at(-1).textContent, "also failed: the worker failed: late");
});

test("the World picker lists the manifest's worlds and starts the stored one; a choice is kept and starts its release disk", async () => {
  const { elements, workers, kept } = await loadMain({ stored: [[WORLD_KEY, "304"]] });
  await settle();
  assert.deepEqual(elements.world.children.map((option) => [option.value, option.textContent]),
    WORLDS.map((world) => [world.name, world.title]));
  assert.equal(elements.world.value, "304");
  assert.deepEqual(workers[0].posted, [{ ...RELEASE_START, disk: { kind: "release", world: "304" } }]);
  const started = (world) => ({ data: { type: "started", from: "listener", peer: true, note: "", checkpoints: true, world } });
  const tourShown = () => [elements["help-body"].hidden, elements["help-elsewhere"].hidden, elements["demos-link"].hidden];
  /* Each panel's world blocks (web/help.ts): which world's is shown. */
  const blocksShown = () => ["help-body", "demos-body"].map((id) => elements[id].children
    .filter((child) => child.dataset.world !== undefined).map((block) => [block.dataset.world, !block.hidden]));
  workers[0].onmessage(started("304"));
  assert.deepEqual(tourShown(), [false, true, false], "every world has its tour and Demos");
  assert.deepEqual(blocksShown(), [[["100", false], ["304", true]], [["100", false], ["304", true]]],
    "Help and Demos show System 304's own");
  assert.equal(elements["badge-world"].textContent, "/ system 304");
  elements.world.value = "100";
  elements.world.onchange();
  await settle();
  assert.equal(kept.get(WORLD_KEY), "100");
  assert.ok(workers[0].terminated, "the running machine ends, nothing asked");
  assert.deepEqual(workers[1].posted, [RELEASE_START]);
  workers[1].onmessage(started("100"));
  assert.deepEqual(tourShown(), [false, true, false]);
  assert.deepEqual(blocksShown(), [[["100", true], ["304", false]], [["100", true], ["304", false]]]);
  /* A disk that is no world's release image has no world: no tour. */
  const absent = await loadMain({ stored: [[WORLD_KEY, "303"]] });
  await settle();
  assert.equal(absent.elements.world.value, "100", "a stored world the manifest lacks reads as the default");
  assert.deepEqual(absent.workers[0].posted, [RELEASE_START]);
  absent.workers[0].onmessage(started(null));
  assert.deepEqual([absent.elements["help-body"].hidden, absent.elements["demos-link"].hidden], [true, true]);
  assert.equal(absent.elements["badge-world"].textContent, "/ disk image");
});

test("a shared link starts its system unsaved, leaves the address and offers its code, as text, to Run once running",
  async () => {
    const { elements, workers, kept, replaced } = await loadMain({ hash: "#run=(%2B%201%202)&system=304",
      stored: [[WORLD_KEY, "100"]] });
    await settle();
    assert.deepEqual(replaced, ["/index.html"], "the fragment is taken off the address");
    assert.deepEqual(workers[0].posted, [{ ...RELEASE_START, disk: { kind: "release", world: "304" }, unsaved: true }]);
    assert.equal(kept.get(WORLD_KEY), "100", "the link's system is not kept as the user's choice");
    assert.equal(elements.world.value, "304");
    assert.equal(elements.shared.open, true);
    assert.equal(elements["shared-code"].textContent, "(+ 1 2)");
    assert.equal(elements["shared-run"].disabled, true, "no Run before the machine runs");
    workers[0].onmessage({ data: { type: "started", from: "listener", peer: true, note: "", checkpoints: false, world: "304" } });
    assert.equal(elements["shared-run"].disabled, false);
    elements.shared.close("cancel");
    await settle();
    assert.ok(workers[0].terminated, "Cancel ends the link's machine");
    assert.deepEqual(workers[1].posted, [RELEASE_START], "and starts the user's own session on the stored system");
    assert.equal(elements.world.value, "100");
  });

test("a refused shared link says why, offers no Run and starts the user's own session; a panel's fragment stays", async () => {
  const { elements, workers, replaced } = await loadMain({ hash: "#run=(print%20%22%C3%A9%22)" });
  await settle();
  assert.deepEqual(replaced, ["/index.html"]);
  assert.deepEqual(workers[0].posted, [RELEASE_START]);
  assert.equal(elements.shared.open, true);
  assert.match(elements["shared-intro"].textContent, /cannot type: \u00e9 \(U\+00E9\)/);
  assert.equal(elements["shared-code"].textContent, '(print "\u00e9")', "shown as text");
  assert.equal(elements["shared-run"].hidden, true);
  const panel = await loadMain({ hash: "#help" });
  assert.deepEqual([panel.replaced, panel.elements.shared.open], [[], false]);
});

test("Share makes a link for the running system from the code written, and says why it makes none", async () => {
  const { elements } = await loadMain({ search: "?tier=0" });
  elements["share-open"].onclick();
  assert.equal(elements.share.open, true);
  assert.equal(elements["share-system"].value, "100");
  elements["share-code"].value = "(+ 1 2)\r\n";
  elements["share-system"].value = "304";
  elements["share-copy"].onclick();
  assert.equal(elements["share-link"].value, "http://127.0.0.1:8000/index.html#run=(%2B%201%202)%0A&system=304",
    "the page's address without the sharer's query");
  elements["share-code"].value = "(print '\u03bb)";
  elements["share-copy"].onclick();
  assert.equal(elements["share-link"].value, "");
  assert.match(elements["share-said"].textContent, /^No link: the code holds characters .*\u03bb \(U\+03BB\)\.$/);
});

/* A page whose machine runs on a saved disk, the session's saves possible. */
async function savingPage(options) {
  const p = fakePage(options);
  p.page.ready("100");
  await settle();
  p.fromWorker({ type: "storage", saved: true, text: "changes are saved in this browser" });
  p.fromWorker({ type: "started", from: "listener", peer: true, note: "", checkpoints: true, world: "100" });
  return p;
}

test("a World choice saves the running session first, then starts the world's release disk; with no save, at once", async () => {
  const p = await savingPage();
  await p.page.bootWorld("304");
  assert.deepEqual(p.posted.at(-1), { type: "suspend" }, "the session is saved before its worker ends");
  assert.equal(p.workers.length, 2, "no new machine until the save is answered");
  p.fromWorker({ type: "suspended", saved: true });
  await settle();
  assert.equal(p.workers.length, 3);
  assert.ok(p.workers[1].terminated);
  assert.deepEqual(p.posted.at(-1), { ...RELEASE_START, disk: { kind: "release", world: "304" } });
  /* A refused save still starts the chosen world. */
  const refused = await savingPage();
  await refused.page.bootWorld("304");
  refused.fromWorker({ type: "suspended", saved: false, refused: true, reason: "busy" });
  await settle();
  assert.deepEqual(refused.posted.at(-1).disk, { kind: "release", world: "304" });
  /* A machine whose session cannot be saved is ended at once. */
  const unsaved = running();
  await unsaved.page.bootWorld("304");
  await settle();
  assert.deepEqual(unsaved.posted.at(-1).disk, { kind: "release", world: "304" });
  /* Reset while the save is pending supersedes the choice. */
  const reset = await savingPage();
  await reset.page.bootWorld("304");
  await reset.page.reset();
  await settle();
  const starts = reset.posted.filter((message) => message.type === "start");
  assert.deepEqual(starts.at(-1).disk, { kind: "release", world: "100" });
  assert.equal(starts.at(-1).discard, true);
  assert.equal(starts.length, 2, "the World choice's start never follows");
});

test("the session saves through the worker, and its answer holds the machine or lets it run on", async () => {
  const p = await savingPage();
  const { session } = p.page;
  session.pause();
  assert.deepEqual(p.posted.at(-1), { type: "suspend" });
  assert.equal(p.els.pauseButton.disabled, true, "disabled while Pause saves");
  p.fromWorker({ type: "suspended", saved: true });
  await settle();
  assert.equal(session.paused, true);
  session.continue();
  assert.deepEqual(p.posted.at(-1), { type: "continue" });
  session.pause();
  p.fromWorker({ type: "suspended", saved: false, refused: false, reason: "the storage is full" });
  await settle();
  assert.equal(session.state.kind, "idle");
  assert.equal(p.notices().at(-1), "Not paused: the storage is full");
  session.pause();
  await p.page.coldBoot();
  assert.equal(session.state.kind, "idle", "a restart ends the save");
  assert.equal(p.page.session, session);
});

test("a suspended message nothing asked for fails a working page and is ignored by a failed one; a malformed one fails it", async () => {
  const p = await savingPage();
  p.fromWorker({ type: "suspended", saved: true });
  assertFailed(p, "the worker sent a suspended message nothing asked for");
  const q = await savingPage();
  q.page.session.pause();
  q.page.fail("something else");
  q.fromWorker({ type: "suspended", saved: true });
  assertFailed(q, "something else");
  assert.deepEqual(q.notices().filter((text) => /suspended/.test(text)), []);
  const r = await savingPage();
  r.page.session.pause();
  r.fromWorker({ type: "suspended", saved: false, reason: 7 });
  assertFailed(r, "the worker sent a malformed suspended message");
  assert.equal(r.page.session.state.kind, "idle");
});

test("Pause is enabled only while the session can be saved, and Continue stays enabled while paused whatever the storage says", async () => {
  const p = fakePage();
  p.page.ready("100");
  await settle();
  p.fromWorker({ type: "storage", saved: true, text: "changes are saved in this browser" });
  p.fromWorker({ type: "started", from: "listener", peer: true, note: "", checkpoints: false, world: "100" });
  assert.equal(p.els.pauseButton.disabled, true, "no checkpoints for this machine");
  const q = await savingPage();
  assert.equal(q.els.pauseButton.textContent, "Pause");
  assert.equal(q.els.pauseButton.disabled, false);
  q.fromWorker({ type: "storage", saved: false, text: "changes are kept in memory only" });
  assert.equal(q.els.pauseButton.disabled, true, "its disk's changes are no longer saved");
  q.fromWorker({ type: "storage", saved: true, text: "changes are saved in this browser" });
  q.page.session.pause();
  q.fromWorker({ type: "suspended", saved: true });
  await settle();
  q.fromWorker({ type: "storage", saved: false, text: "changes are kept in memory only" });
  assert.equal(q.els.pauseButton.textContent, "Continue");
  assert.equal(q.els.pauseButton.disabled, false);
});

test("the who-line shows the speed against a CADR once a window of statuses is in, and none while paused", async (t) => {
  assert.match(readFileSync(new URL("../../web/index.html", import.meta.url), "utf8"), /<span id="speed"/);
  let clock = 0;
  t.mock.method(performance, "now", () => clock);
  const p = await savingPage();
  const at = (i, tier) => {
    clock = i * 500;
    p.fromWorker({ type: "status", status: { ...status, steps: BigInt(i) * 5_000_000n, tier } });
  };
  for (let i = 0; i < 6; i++) at(i, 1);
  assert.equal(p.els.speed.textContent, "", "no figure before the window spans enough time");
  assert.equal(p.page.testHook().status().speed, null);
  at(6, 1);
  assert.equal(p.els.speed.textContent, "1.8x a CADR");
  assert.equal(p.els.speed.title, SPEED_TITLE + " Compiled microcode is on.");
  assert.ok(Math.abs(p.page.testHook().status().speed - 10_000_000 / CADR_STEPS_PER_SECOND) < 1e-9);
  at(7, 0);
  assert.equal(p.els.speed.title, SPEED_TITLE + " Compiled microcode is off: the emulator runs alone.");
  p.page.session.pause();
  assert.equal(p.els.speed.textContent, "", "no figure while the save holds the machine");
  p.fromWorker({ type: "suspended", saved: true });
  await settle();
  assert.equal(p.els.speed.textContent, "", "no figure while paused");
  at(8, 0);
  assert.equal(p.els.speed.textContent, "", "a status while paused adds no figure");
});

test("while held the run light and status line say paused, motion is not posted, and the user's key continues", async () => {
  const p = await savingPage();
  p.page.session.pause();
  p.fromWorker({ type: "suspended", saved: true });
  await settle();
  assert.equal(p.els.light.className, "paused");
  assert.match(p.els.status.textContent, /^paused/);
  const before = p.posted.length;
  const hook = p.page.testHook();
  hook.mouse(4, 2, 0);
  assert.equal(p.posted.length, before, "motion alone is dropped");
  hook.key("A", true);
  assert.deepEqual(p.posted.slice(before).map((m) => m.type), ["continue", "key"]);
  assert.equal(p.page.session.state.kind, "idle");
  assert.equal(p.els.light.className, "on");
  assert.match(p.els.status.textContent, /^running/);
  p.page.session.pause();
  p.fromWorker({ type: "suspended", saved: true });
  await settle();
  hook.key("A", false);
  hook.mouse(0, 0, 1);
  assert.equal(p.page.session.state.kind, "idle", "a button continues too");
  const saving = p.posted.length;
  p.page.session.pause();
  hook.mouse(0, 0, 1);
  hook.mouse(0, 0, 0);
  assert.deepEqual(p.posted.slice(saving).map((m) => m.type === "mouse" ? m.switches : m.type), ["suspend", 0],
    "the held button's motion is dropped while the session saves, and its release is posted");
  assert.deepEqual(p.page.session.state, { kind: "saving", then: null }, "the release continues it");
});

test("a pointer place neither makes the machine worth keeping nor continues a paused one, and a click after a pause posts its place", async () => {
  const p = await savingPage();
  const mouse = p.page.input.mouse;
  mouse.place(10.5, 20.5, 0);
  assert.deepEqual(p.posted.at(-1), { type: "pointer", x: 10, y: 20 }, "posted while the machine runs");
  p.tab.visibilityState = "hidden";
  p.page.session.hidden();
  assert.notDeepEqual(p.posted.at(-1), { type: "suspend" }, "untouched: hiding saves nothing");
  p.tab.visibilityState = "visible";
  p.page.session.shown();
  p.page.session.pause();
  p.fromWorker({ type: "suspended", saved: true });
  await settle();
  const before = p.posted.length;
  mouse.place(30, 40, 0);
  assert.deepEqual(p.posted.slice(before), [{ type: "pointer", x: 30, y: 40 }], "a place is posted while paused: the worker keeps the latest");
  assert.equal(p.page.session.paused, true, "still paused");
  assert.equal(p.els.light.className, "paused");
  /* A press where the pointer rests posts its place again, then the press, which continues the machine. */
  mouse.place(30, 40, 1);
  assert.deepEqual(p.posted.slice(before + 1).filter((m) => m.type === "pointer" || m.type === "mouse"),
    [{ type: "pointer", x: 30, y: 40 }, { type: "mouse", dx: 0, dy: 0, switches: 1 }]);
  assert.equal(p.page.session.paused, false, "the press continues it");
});

test("hiding the tab saves a machine the user typed into, and the page's own typing does not count", async () => {
  const p = await savingPage();
  p.tab.visibilityState = "hidden";
  p.page.session.hidden();
  assert.notDeepEqual(p.posted.at(-1), { type: "suspend" }, "untouched");
  p.tab.visibilityState = "visible";
  p.page.session.shown();
  p.page.testHook().key("A", true);
  p.tab.visibilityState = "hidden";
  p.page.session.hidden();
  assert.deepEqual(p.posted.at(-1), { type: "suspend" });
});

test("Pause saves and holds from its button, reads Continue while paused, and Continue goes on", async () => {
  const { elements, workers } = await loadMain();
  await settle();
  assert.equal(elements.pause.disabled, true, "disabled before the machine runs");
  workers[0].onmessage({ data: { type: "storage", saved: true, text: "changes are saved in this browser" } });
  workers[0].onmessage({ data: { type: "started", from: "listener", peer: true, note: "", checkpoints: true, world: "100" } });
  assert.equal(elements.pause.disabled, false);
  elements.pause.onclick();
  assert.deepEqual(workers[0].posted.at(-1), { type: "suspend" });
  workers[0].onmessage({ data: { type: "suspended", saved: true } });
  await settle();
  assert.equal(elements.pause.textContent, "Continue");
  elements.pause.onclick();
  assert.deepEqual(workers[0].posted.at(-1), { type: "continue" });
  assert.equal(elements.pause.textContent, "Pause");
});

test("closing asks about a resumed machine that runs, not about an untouched one or one paused", async () => {
  /* Whether the page asked: beforeunload's default prevented. */
  const asks = (window) => !window.dispatchEvent(new Event("beforeunload", { cancelable: true }));
  const untouched = await loadMain();
  await settle();
  untouched.workers[0].onmessage({ data: { type: "storage", saved: true, text: "saved" } });
  untouched.workers[0].onmessage({ data: { type: "started", from: "listener", peer: true, note: "", checkpoints: true, world: "100" } });
  assert.equal(asks(untouched.window), false, "nothing typed into a fresh Listener");
  const resumed = await loadMain();
  await settle();
  const worker = resumed.workers[0];
  worker.onmessage({ data: { type: "storage", saved: true, text: "saved" } });
  worker.onmessage({ data: { type: "started", from: "checkpoint", peer: true, note: "your saved session", checkpoints: true, world: "100" } });
  assert.equal(asks(resumed.window), true);
  resumed.elements.pause.onclick();
  assert.equal(asks(resumed.window), true, "asked while it saves");
  worker.onmessage({ data: { type: "suspended", saved: true } });
  await settle();
  assert.equal(asks(resumed.window), false, "paused: its session is stored");
  worker.onmessage({ data: { type: "stop", report: { kind: "budget", steps: 1n } } });
  assert.equal(asks(resumed.window), false, "a stopped machine is not asked about");
  /* Left after all: the timer that would offer Pause is dropped. */
  resumed.window.dispatchEvent(new Event("pagehide"));
  untouched.window.dispatchEvent(new Event("pagehide"));
});

/* Loads web/licenses.ts afresh over a fake document holding its #assets list; answers the list. */
let licenceLoads = 0;
async function loadLicenses() {
  const assets = new FakeElement();
  globalThis.document = {
    getElementById: (id) => (id === "assets" ? assets : null),
    createElement: () => new FakeElement(),
  };
  await import(`../../web/licenses.ts?load=${++licenceLoads}`);
  return assets;
}

test("the licences page lists the machine's assets, then each world's with its source archive and function-name table", async () => {
  const assets = await loadLicenses();
  const hrefs = (item) => item.children.filter((child) => typeof child !== "string").map((child) => child.href);
  const text = (item) => item.children.filter((child) => typeof child === "string").join("");
  const [prom, t1, ...groups] = assets.children;
  assert.match(prom.children[0], /^boot PROM: promh\.mcr, \d+ bytes, SHA-256 [0-9a-f]{64}\. $/);
  assert.match(t1.children[0], /^compiled microload: lm-t1\.wasm, \d+ bytes, SHA-256 [0-9a-f]{64}\. $/);
  assert.deepEqual(groups.map((group) => group.children[0]),
    WORLDS.map((world) => `${world.title}, whose sources the file server serves under ${world.tree.join(" and ")}:`));
  for (const [world, group] of WORLDS.map((w, i) => [w, groups[i]])) {
    const [disk, checkpoint, pack, archive, names] = group.children[1].children;
    assert.equal(group.children[1].children.length, 5, `${world.title}: disk, checkpoint, pack, archive, table`);
    assert.match(pack.children[0], new RegExp(`^release pack: ${world.pack.file.replace(/\./g, "\\.")}, \\d+ bytes`));
    for (const item of [disk, checkpoint, pack]) {
      assert.ok(hrefs(item).includes(world.source.path), `${world.title}: the corresponding source is the served copy`);
      if (world.disk.licenseNote !== undefined) assert.ok(text(item).includes("by the owner's determination"),
        `${world.title}: the licence note is shown`);
    }
    assert.ok(text(checkpoint).includes("tools/build-listener-checkpoint") && text(checkpoint).includes("at the commit that built it"),
      "the checkpoint's source names its build tool beside the archive");
    assert.deepEqual(hrefs(archive), [world.source.path, world.source.licenseText]);
    if (world.source.upstream !== undefined) assert.ok(text(archive).includes(world.source.upstream), "the upstream URL");
    for (const input of world.source.inputs ?? []) assert.ok(text(archive).includes(input.checkin), "each check-in");
    assert.deepEqual(hrefs(names), [world.functionNames, world.source.licenseText, world.source.path]);
    assert.match(text(names), /tools\/gen-function-names at the commit that built it/);
  }
});

test("the licences page gives the microcode routine names' AGPL notice and corresponding source as page material", () => {
  const html = readFileSync(new URL("../../web/licenses.html", import.meta.url), "utf8");
  const notice = /<p id="ucode-labels">([\s\S]*?)<\/p>/.exec(html)?.[1];
  assert.ok(notice, "the licences page has the routine names' notice");
  const hrefs = [...notice.matchAll(/href="([^"]+)"/g)].map((m) => m[1]);
  assert.deepEqual(hrefs, ["ucode-labels-323.txt", SOURCE_ARCHIVE.licenseText, SOURCE_ARCHIVE.path]);
  assert.match(notice, /GNU Affero General Public License,\s+version 3 or later/);
  assert.match(notice, /tools\/extract-ucode-labels/);
});

test("the licences page gives the compiled-word set's AGPL notice and corresponding source as page material", () => {
  const html = readFileSync(new URL("../../web/licenses.html", import.meta.url), "utf8");
  const notice = /<p id="ucode-compiled">([\s\S]*?)<\/p>/.exec(html)?.[1];
  assert.ok(notice, "the licences page has the compiled-word set's notice");
  const hrefs = [...notice.matchAll(/href="([^"]+)"/g)].map((m) => m[1]);
  assert.deepEqual(hrefs, ["ucode-compiled-323.bin", SOURCE_ARCHIVE.licenseText, SOURCE_ARCHIVE.path]);
  assert.match(notice, /GNU Affero General Public License,\s+version 3 or later/);
  assert.match(notice, /lm dev compile and tools\/gen-t1-words/);
});

test("the page's export button, a hidden page and pagehide reach the worker, and Reset and Cold boot start new ones", async () => {
  const { elements, window, workers } = await loadMain();
  await settle();
  const [worker] = workers;
  worker.onmessage({ data: { type: "started", from: "power-on", peer: true, note: "", checkpoints: true, world: "100" } });
  elements.export.onclick();
  document.visibilityState = "hidden";
  document.dispatchEvent(new Event("visibilitychange"));
  window.dispatchEvent(new Event("pagehide"));
  assert.deepEqual(worker.posted, [RELEASE_START, { type: "export" }, { type: "hidden" }, { type: "hidden" }]);
  elements.reset.onclick();
  await settle();
  elements["cold-boot"].onclick();
  await settle();
  assert.deepEqual(workers.map((w) => [w.terminated, w.posted.filter((message) => message.type === "start")]), [
    [true, [RELEASE_START]],
    [true, [{ ...RELEASE_START, discard: true }]],
    [false, [{ ...RELEASE_START, coldBoot: true }]],
  ]);
});

test("with ?test-hook the page exposes a frozen hook and says so", async () => {
  const { elements, window } = await loadMain({ search: "?test-hook" });
  const hook = window[TEST_HOOK_GLOBAL];
  assert.ok(Object.isFrozen(hook));
  assert.equal(hook.status().phase, "starting");
  assert.throws(() => { window[TEST_HOOK_GLOBAL] = {}; }, TypeError);
  assert.ok(elements.notices.children.some((item) => /test hook/.test(item.textContent)));
});

test("a page with no 2D canvas fails visibly and starts no worker", async () => {
  const { elements, workers } = await loadMain({ context: null });
  assert.equal(elements.status.textContent, "the page has no 2D canvas, so it cannot show the screen" + RESTART);
  assert.equal(workers.length, 0);
});

test("Settings shows the stored login settings and keeps a valid change for the next start", async () => {
  const { elements, kept } = await loadMain({ stored: [["webcadr.user-name", "RMS"], ["webcadr.auto-login", "off"]] });
  assert.equal(elements["user-name"].value, "RMS");
  assert.equal(elements["auto-login"].checked, false);
  elements["user-name"].value = "lisp-2";
  elements["user-name"].onchange();
  assert.equal(kept.get("webcadr.user-name"), "LISP-2");
  assert.equal(elements["login-kept"].textContent, "Kept; it takes effect on the next start.");
  elements["user-name"].value = "2lisp";
  elements["user-name"].onchange();
  assert.equal(kept.get("webcadr.user-name"), "LISP-2");
  assert.match(elements["login-kept"].textContent, /^Not kept: a user name is a letter/);
  elements["auto-login"].checked = true;
  elements["auto-login"].onchange();
  assert.equal(kept.get("webcadr.auto-login"), "on");
});

test("the page types the login once, from the Listener checkpoint with the peer, through its input", () => {
  const p = fakePage();
  p.fromWorker({ type: "started", from: "listener", peer: true, note: "", checkpoints: true, world: "100" });
  p.fromWorker({ type: "status", status: { ...status, icount: 10n } });
  p.fromWorker({ type: "status", status: { ...status, icount: 1_000_010n } });
  p.fromWorker({ type: "started", from: "listener", peer: true, note: "", checkpoints: true, world: "100" });
  p.fromWorker({ type: "status", status: { ...status, icount: 9_000_000n } });
  assert.deepEqual(p.typed, ["(login 'lispm)"]);
  assert.ok(p.notices().some((text) => text.startsWith("logged in as LISPM")));
  const typedFirst = fakePage();
  typedFirst.fromWorker({ type: "started", from: "listener", peer: true, note: "", checkpoints: true, world: "100" });
  typedFirst.page.testHook().key([...CADET_KEYS.keys()][0], true);
  typedFirst.fromWorker({ type: "status", status: { ...status, icount: 0n } });
  typedFirst.fromWorker({ type: "status", status: { ...status, icount: 9_000_000n } });
  assert.deepEqual(typedFirst.typed, [], "a key the user typed first cancels the login");
  assert.ok(typedFirst.notices().some((text) => text.startsWith("the page did not log in")));
  const failed = fakePage();
  failed.fromWorker({ type: "started", from: "listener", peer: true, note: "", checkpoints: true, world: "100" });
  failed.page.fail("an unrelated failure");
  failed.fromWorker({ type: "status", status: { ...status, icount: 0n } });
  failed.fromWorker({ type: "status", status: { ...status, icount: 9_000_000n } });
  assert.deepEqual(failed.typed, [], "a failed page types no login");
  for (const [from, peer] of [["power-on", true], ["checkpoint", true], ["listener", false]]) {
    const q = fakePage();
    q.fromWorker({ type: "started", from, peer, note: "", checkpoints: true, world: "100" });
    q.fromWorker({ type: "status", status: { ...status, icount: 0n } });
    q.fromWorker({ type: "status", status: { ...status, icount: 9_000_000n } });
    assert.deepEqual(q.typed, [], `${from}, peer ${peer}`);
  }
});

test("a started message without its start point, peer or note fails the page", () => {
  for (const message of [{ type: "started" }, { type: "started", from: "listener" },
    { type: "started", from: "listener", peer: true }, { type: "started", from: "rom", peer: true, note: "", checkpoints: true }]) {
    const p = fakePage();
    p.fromWorker(message);
    assertFailed(p, "the worker sent a malformed started message");
  }
});

test("each command-bar link opens one labelled panel whose Close closes it, How it works among them", () => {
  const html = readFileSync(new URL("../../web/index.html", import.meta.url), "utf8");
  const css = readFileSync(new URL("../../web/style.css", import.meta.url), "utf8").replace(/\/\*[\s\S]*?\*\//g, "");
  assert.match(css, /\.panel\s*\{[^}]*display:\s*none/, "a panel is hidden");
  assert.match(css, /\.panel:target\s*\{\s*display:\s*block;?\s*\}/, "the panel the address names shows");
  const menu = html.match(/<nav id="menu"[^>]*>([\s\S]*?)<\/nav>/)[1];
  const targets = [...menu.matchAll(/<a [^>]*href="#([\w-]+)"/g)].map((m) => m[1]);
  assert.deepEqual(targets, ["demos", "help", "inside", "how", "settings", "about"]);
  const panels = Object.fromEntries(targets.map((id) => {
    const sections = [...html.matchAll(new RegExp(`<section id="${id}" class="window panel" aria-labelledby="([\\w-]+)">([\\s\\S]*?)</section>`, "g"))];
    assert.equal(sections.length, 1, `#${id} names one panel`);
    assert.equal(html.split(`id="${id}"`).length, 2, `#${id} is unique`);
    const [, label, body] = sections[0];
    assert.match(body, new RegExp(`<h2 id="${label}">`), `#${id} is labelled by its own heading`);
    assert.match(body, /<a class="close" href="#">Close<\/a>/, `#${id}'s Close clears the address`);
    return [id, body];
  }));
  assert.match(menu, /<a id="help-link"[^>]*>Help<\/a>\s*<a id="inside-link"[^>]*>Monitor<\/a>\s*<a id="how-link" class="item" href="#how">How it works<\/a>/,
    "Monitor and How it works follow Help");
  assert.match(menu, /<a id="demos-link" class="item" href="#demos">Demos<\/a>\s*<a id="help-link"/, "Demos sits beside Help");
  assert.match(panels.how, /<a href="https:\/\/github\.com\/stass\/webcadr">/, "the text links the source repository");
  assert.match(panels.how, /<a href="licenses\.html">Licences<\/a>/);
});

test("on a phone's width the bar is Keys, Demos, Help and a Menu that opens the other commands as a sheet", () => {
  const html = readFileSync(new URL("../../web/index.html", import.meta.url), "utf8");
  const css = readFileSync(new URL("../../web/style.css", import.meta.url), "utf8").replace(/\/\*[\s\S]*?\*\//g, "");
  const menu = html.match(/<nav id="menu"[^>]*>([\s\S]*?)<\/nav>/)[1];
  /* One element per command: the sheet is the bar itself, not a copy of its commands. */
  assert.match(menu, /<button id="menu-toggle" aria-expanded="false" aria-controls="menu"[^>]*>Menu<\/button>/);
  assert.match(menu, /<a id="about-link"[^>]*>About<\/a>\s*<!--[^>]*-->\s*<button id="full-screen"[^>]*>Full screen<\/button>/,
    "Full screen follows About");
  assert.match(menu, /<p id="menu-storage"><\/p>/, "the sheet's storage line");
  for (const id of ["upload", "export", "reset", "cold-boot", "pause", "keys", "demos-link", "help-link", "how-link", "settings-link", "about-link"]) {
    assert.equal(html.split(`id="${id}"`).length, 2, `#${id} is one element`);
  }
  assert.match(css, /#menu #menu-toggle,\s*#menu #menu-storage\s*\{\s*display:\s*none;?\s*\}/, "outside a phone's width, no Menu");
  const phone = css.split("@media (max-width: 560px)").slice(1).find((part) => part.includes("#menu #keys")) ?? "";
  assert.match(phone, /#menu #keys \{ order: -4; \}\s*#menu #demos-link \{ order: -3; \}\s*#menu #help-link \{ order: -2; \}/,
    "Keys, Demos and Help come first");
  assert.match(phone, /#menu \.group > :not\(#keys, #demos-link, #help-link, #menu-toggle\) \{ display: none;/,
    "the rest wait for the sheet");
  assert.match(phone, /#menu\[data-open\] \.group > :not\(#keys, #demos-link, #help-link, #menu-toggle\) \{ display: flex;/,
    "the sheet shows them");
});

test("a phone lays the page out at its own width, the screen never wider than the console", () => {
  const html = readFileSync(new URL("../../web/index.html", import.meta.url), "utf8");
  const css = readFileSync(new URL("../../web/style.css", import.meta.url), "utf8").replace(/\/\*[\s\S]*?\*\//g, "");
  const head = html.match(/<head>([\s\S]*?)<\/head>/)[1];
  assert.match(head, /<meta name="viewport" content="width=device-width, initial-scale=1">/,
    "a viewport meta: without it a phone lays the page out at desktop width and shrinks it");
  assert.doesNotMatch(head, /user-scalable\s*=\s*no|maximum-scale/, "the reader may still zoom");
  /* Under Fit the window the least width (web/main.ts setLeastScreenArea) is unset, so the column's least is 0. */
  assert.match(css, /#console\s*\{[^}]*grid-template-columns:\s*minmax\(var\(--least-area-width,\s*0px\),\s*1fr\)/,
    "one column no wider than the window");
});

test("Reset drops the listing's pin: the new machine's worker is not sent the old machine's selection", async () => {
  /* The Inside view's sink: its pin, which a new machine clears; every other call is ignored. */
  const inside = new Proxy({ pinned: null, machine() { this.pinned = null; } }, { get: (t, k) => (k in t ? t[k] : () => {}) });
  const p = fakePage({ inside });
  p.page.ready("100");
  await settle();
  p.fromWorker({ type: "started", from: "listener", peer: true, note: "", checkpoints: true, world: "100" });
  inside.pinned = 0o1234;
  p.page.showInside({ rail: false, view: "lisp", slow: false });
  assert.equal(p.posted.findLast((m) => m.type === "watch")?.watch.selected, 0o1234);
  p.posted.length = 0;
  await p.page.reset();
  p.fromWorker({ type: "started", from: "listener", peer: true, note: "", checkpoints: true, world: "100" });
  const watch = p.posted.findLast((m) => m.type === "watch");
  assert.ok(watch !== undefined, "the new worker is sent a watch");
  assert.equal(watch.watch.selected, null);
});
