// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// The worker's run loop (web/machine.ts) over a scripted core and a manual
// clock and scheduler: slices bounded by time, the host's time and one
// input event before each lm_run, the input queue's order and bound, the
// stop reports, frames of changed rows with one frame of credit, and the
// idle policy with its default off.
//
//   node --test tests/web/

import assert from "node:assert/strict";
import { test } from "node:test";
import { STALL_READINGS } from "../../web/pointer.ts";
import { DEFAULT_OPTIONS, NO_THROTTLING, RunLoop, SWITCH_SPACING_US } from "../../web/machine.ts";
import { KeyOffer, Status } from "../../web/core.ts";
import { LINE_WORDS, SCREEN_WORDS } from "../../web/protocol.ts";

// The screen the frames posted so far build, word by word.
function assemble(frames) {
  const words = new Uint32Array(SCREEN_WORDS);
  for (const f of frames) f.rows.forEach((row, n) => words.set(f.words.subarray(n * LINE_WORDS, (n + 1) * LINE_WORDS), row * LINE_WORDS));
  return words;
}

// A host whose page acknowledges every frame as it arrives.
const showing = (host, loop) => { host.onFrame = (f) => loop.shown(f.serial); return loop; };

const FB = 0o100000; // the scripted core's TV memory words (the core's), at byte 1024

// A core whose lm_run takes `steps` steps and `msPerRun` of the clock;
// script(call) may change the framebuffer or return another status.
function scriptedCore(clock, { msPerRun = 3, script = () => Status.BUDGET, keys = () => KeyOffer.TAKEN } = {}) {
  const memory = { buffer: new ArrayBuffer(1024 + FB * 4) };
  const calls = [];
  let steps = 0n;
  let runs = 0;
  let vtime = 7n;
  const core = {
    memory, calls,
    lm_steps: () => steps,
    lm_icount: () => steps / 2n,
    lm_vtime: () => vtime,
    lm_t1_compiled_steps: () => 0n,
    lm_run(chunk) {
      calls.push(["run", chunk]);
      steps += chunk;
      clock.t += msPerRun;
      return script(runs++, core);
    },
    lm_advance_time(to) { calls.push(["time", to]); vtime = to > vtime ? to : vtime; return 1; },
    lm_offer_key(word) { calls.push(["key", word]); return keys(word); },
    lm_mouse(dx, dy, switches) { calls.push(["mouse", dx, dy, switches]); return switches <= 7 ? 1 : 0; },
    /* No guest mouse words unless a test supplies them. */
    lm_mouse_observe: () => core.observe?.() ?? 0,
    lm_framebuffer: () => 1024,
    lm_framebuffer_words: () => FB,
    mode: 0,
    lm_tv_mode: () => core.mode,
    lm_stop_upc: () => 0o1234,
    lm_stop_cause: () => 5,
    lm_stop_word: () => 0o777n,
    poke(i, v) { new Uint32Array(memory.buffer, 1024, FB)[i] = v; },
  };
  return core;
}

// A host whose schedule queues callbacks for the test to run.
function manualHost() {
  const clock = { t: 1000 };
  const host = {
    clock, pending: [], delays: [], statuses: [], frames: [], notices: [], stops: [],
    now: () => clock.t,
    schedule(delay, fn) { host.delays.push(delay); host.pending.push(fn); },
    status: (s) => host.statuses.push(s),
    frame: (f) => { host.frames.push(f); host.onFrame?.(f); },
    notice: (t) => host.notices.push(t),
    stop: (r) => host.stops.push(r),
    // Runs the scheduled callbacks, n at most.
    run(n = 1) { for (let i = 0; i < n && host.pending.length > 0; i++) host.pending.shift()(); },
  };
  return host;
}

const options = (more = {}) => ({ ...DEFAULT_OPTIONS, ...more });
const runs = (core) => core.calls.filter((c) => c[0] === "run").length;

test("a slice runs chunks until its time is up, then yields with no delay", () => {
  const host = manualHost();
  const core = scriptedCore(host.clock);
  const loop = new RunLoop(core, host, options());
  loop.start();
  assert.deepEqual(host.delays, [0]);
  host.run();
  // 3 ms a chunk: after 3, 6 and 9 ms the slice goes on, after 12 it ends.
  assert.equal(runs(core), 4);
  assert.ok(core.calls.filter((c) => c[0] === "run").every((c) => c[1] === 50_000n));
  assert.deepEqual(host.delays, [0, 0]);
});

test("the host's time is the starting vtime plus the elapsed host time in whole microseconds, before every chunk", () => {
  const host = manualHost();
  const core = scriptedCore(host.clock);
  new RunLoop(core, host, options()).start();
  host.clock.t += 2.5;
  host.run();
  const times = core.calls.filter((c) => c[0] === "time").map((c) => c[1]);
  assert.deepEqual(times, [7n + 2500n, 7n + 5500n, 7n + 8500n, 7n + 11500n]);
  assert.deepEqual(core.calls.slice(0, 2).map((c) => c[0]), ["time", "run"]);
});

test("before a chunk the leading motion is offered, then at most one key or switch change, in order and uncoalesced", () => {
  const host = manualHost();
  const core = scriptedCore(host.clock);
  const loop = new RunLoop(core, host, options());
  loop.start();
  loop.input({ type: "mouse", dx: 1, dy: 0, switches: 0 });
  loop.input({ type: "mouse", dx: 1, dy: 0, switches: 0 });
  loop.input({ type: "key", word: 0o42 });
  loop.input({ type: "key", word: 0o442 });
  loop.input({ type: "mouse", dx: 0, dy: 2, switches: 1 });
  loop.input({ type: "mouse", dx: 3, dy: 0, switches: 1 });
  loop.input({ type: "mouse", dx: 0, dy: 0, switches: 0 });
  host.run(5);
  const kinds = core.calls.map((c) => c[0]);
  /* Keys a chunk apart at least; the release waits for the switch spacing. */
  assert.deepEqual(kinds.slice(0, 14), ["time", "mouse", "mouse", "key", "run", "time", "key", "run",
    "time", "mouse", "run", "time", "mouse", "run"]);
  assert.deepEqual(core.calls.filter((c) => c[0] === "mouse").map((c) => c.slice(1)),
    [[1, 0, 0], [1, 0, 0], [0, 2, 1], [3, 0, 1], [0, 0, 0]]);
});

test("switch changes reach the board a switch spacing of guest time apart; motion is not held, and nothing is lost or reordered", () => {
  const host = manualHost();
  const core = scriptedCore(host.clock);
  const loop = new RunLoop(core, host, options());
  loop.start();
  /* A click as a tap gives it: press and release together, with motion either side. */
  const events = [[1, 0, 0], [0, 0, 1], [2, 0, 1], [0, 0, 0], [5, 0, 0], [0, 0, 4], [0, 0, 0]];
  for (const [dx, dy, switches] of events) loop.input({ type: "mouse", dx, dy, switches });
  host.run(20);
  /* Each mouse event with the guest time it was delivered at. */
  const delivered = core.calls.reduce(({ vtime, out }, c) =>
    c[0] === "time" ? { vtime: c[1], out } : { vtime, out: c[0] === "mouse" ? [...out, [...c.slice(1), vtime]] : out },
  { vtime: 0n, out: [] }).out;
  assert.deepEqual(delivered.map((d) => d.slice(0, 3)), events, "every event, in order");
  const first = delivered[0][3];
  assert.equal(delivered[1][3], first, "the leading motion and the press go in the first chunk");
  const changes = delivered.filter((d, i) => i === 0 || d[2] !== delivered[i - 1][2]).slice(1).map((d) => d[3]);
  assert.equal(changes.length, 4);
  for (let i = 1; i < changes.length; i++)
    assert.ok(changes[i] - changes[i - 1] >= SWITCH_SPACING_US, `change ${i} ${changes[i] - changes[i - 1]} us after the one before`);
  /* Motion behind a change waits only for that change: the release's motion goes with it, a chunk (3 ms) at most after. */
  const release = delivered.findIndex((d, i) => i > 0 && d[2] === 0 && delivered[i - 1][2] === 1);
  assert.ok(delivered[release + 1][3] - delivered[release][3] <= 3_000n);
});

test("a key the keyboard is busy with stays first and holds back the events behind it", () => {
  const host = manualHost();
  let busy = 2;
  const core = scriptedCore(host.clock, { keys: () => (busy-- > 0 ? KeyOffer.BUSY : KeyOffer.TAKEN) });
  const loop = new RunLoop(core, host, options());
  loop.start();
  loop.input({ type: "key", word: 1 });
  loop.input({ type: "mouse", dx: 0, dy: 0, switches: 1 });
  host.run();
  const inputs = core.calls.filter((c) => c[0] === "key" || c[0] === "mouse");
  assert.deepEqual(inputs, [["key", 1], ["key", 1], ["key", 1], ["mouse", 0, 0, 1]]);
});

test("a refused key or mouse event is dropped with a notice", () => {
  const host = manualHost();
  const core = scriptedCore(host.clock, { keys: () => KeyOffer.REFUSED });
  const loop = new RunLoop(core, host, options());
  loop.start();
  loop.input({ type: "key", word: 0o777 });
  loop.input({ type: "mouse", dx: 0, dy: 0, switches: 8 });
  host.run();
  assert.deepEqual(host.notices, ["the keyboard refused the word 777", "the mouse refused the event 0 0 8"]);
  assert.equal(host.stops.length, 0);
});

test("at the queue's bound motion is dropped with a notice, while keys and switch changes have as many places again", () => {
  const host = manualHost();
  const loop = new RunLoop(scriptedCore(host.clock), host, options({ queueLimit: 2 }));
  loop.input({ type: "key", word: 1 });
  loop.input({ type: "mouse", dx: 1, dy: 0, switches: 0 });
  loop.input({ type: "mouse", dx: 1, dy: 0, switches: 0 });
  loop.input({ type: "key", word: 0o401 });
  loop.input({ type: "mouse", dx: 0, dy: 0, switches: 1 });
  loop.input({ type: "mouse", dx: 1, dy: 0, switches: 1 });
  loop.input({ type: "key", word: 2 });
  assert.deepEqual(host.notices, [
    "the input queue holds 2 events: mouse event dropped",
    "the input queue holds 4 events: mouse event dropped",
    "the input queue holds 4 events: key event dropped",
  ]);
});

test("a halt stops the loop with the micro-PC and schedules nothing more", () => {
  const host = manualHost();
  const core = scriptedCore(host.clock, { script: (n) => (n === 1 ? Status.HALT : Status.BUDGET) });
  const loop = new RunLoop(core, host, options());
  loop.start();
  host.run();
  assert.deepEqual(host.stops, [{ kind: "halt", upc: 0o1234, steps: 100_000n }]);
  assert.equal(host.pending.length, 0);
  loop.input({ type: "key", word: 1 });
  assert.match(host.notices[0], /stopped/);
});

test("a fault is an error report naming the cause, the micro-PC and the word", () => {
  const host = manualHost();
  const loop = new RunLoop(scriptedCore(host.clock, { script: () => Status.FAULT }), host, options());
  loop.start();
  host.run();
  assert.deepEqual(host.stops, [{ kind: "error", message: "FAULT, cause 5, at micro-PC 1234, word 777", steps: 50_000n }]);
});

test("a trap in the core is an error report, not an exception", () => {
  const host = manualHost();
  const core = scriptedCore(host.clock, { script: () => { throw new Error("unreachable"); } });
  new RunLoop(core, host, options()).start();
  host.run();
  assert.equal(host.stops[0].kind, "error");
  assert.match(host.stops[0].message, /unreachable/);
});

test("the step limit cuts the last chunk and stops with a budget report", () => {
  const host = manualHost();
  const core = scriptedCore(host.clock, { msPerRun: 0.1 });
  new RunLoop(core, host, options({ stepLimit: 120_000n })).start();
  host.run(10);
  assert.deepEqual(core.calls.filter((c) => c[0] === "run").map((c) => c[1]), [50_000n, 50_000n, 20_000n]);
  assert.deepEqual(host.stops, [{ kind: "budget", steps: 120_000n }]);
});

test("a changed row is posted as a copy, at most once per frame interval, and the last change is not lost", () => {
  const host = manualHost();
  const core = scriptedCore(host.clock, { msPerRun: 20 });
  const loop = showing(host, new RunLoop(core, host, options({ frameMs: 50 })));
  loop.start();
  host.run(); // the first frame is always posted, with every row
  assert.equal(host.frames.length, 1);
  assert.equal(host.frames[0].rows.length, 963);
  core.poke(LINE_WORDS * 5 + 3, 9);
  host.run(); // 20 ms later: changed but too soon
  assert.equal(host.frames.length, 1);
  host.clock.t += 30;
  host.run(); // at 1070, 50 ms after the first, the frame's callback posts the pending change
  assert.equal(host.frames.length, 2);
  assert.deepEqual([...host.frames[1].rows], [5]);
  assert.equal(host.frames[1].words[3], 9);
  core.poke(LINE_WORDS * 5 + 3, 10);
  assert.equal(host.frames[1].words[3], 9, "a frame is a copy");
});

test("a frame waits for the page to acknowledge the last; the rows changed meanwhile follow at once", () => {
  const host = manualHost();
  const core = scriptedCore(host.clock, { msPerRun: 20 });
  const loop = new RunLoop(core, host, options({ frameMs: 50 }));
  loop.start();
  host.run();
  core.poke(LINE_WORDS * 7, 1);
  host.run(3);
  core.poke(LINE_WORDS * 2, 2);
  core.poke(LINE_WORDS * 7, 3);
  host.run(3); // 120 ms on: changes, but no credit
  assert.equal(host.frames.length, 1);
  loop.shown(1);
  assert.equal(host.frames.length, 2);
  assert.deepEqual([...host.frames[1].rows], [2, 7]);
  assert.equal(host.frames[1].serial, 2);
  assert.deepEqual(assemble(host.frames), new Uint32Array(core.memory.buffer, 1024, SCREEN_WORDS));
  assert.deepEqual(host.notices, []);
});

test("an acknowledgement of a frame not awaiting one is ignored with a notice", () => {
  const host = manualHost();
  const core = scriptedCore(host.clock);
  const loop = new RunLoop(core, host, options());
  loop.start();
  loop.shown(1); // no frame yet
  host.run();
  loop.shown(2);
  loop.shown(1);
  loop.shown(1);
  assert.equal(host.notices.length, 3);
  assert.match(host.notices[0], /frame 1 is not the frame awaiting acknowledgement/);
});

test("a change of polarity alone is a frame with no rows", () => {
  const host = manualHost();
  const core = scriptedCore(host.clock, { msPerRun: 20 });
  const loop = showing(host, new RunLoop(core, host, options({ frameMs: 50 })));
  loop.start();
  host.run();
  assert.equal(host.frames[0].blackOnWhite, false);
  core.mode = 0o24;
  host.run(); // at 1040, too soon: the frame waits for 1070
  host.clock.t += 30;
  host.run();
  assert.equal(host.frames.length, 2);
  assert.equal(host.frames[1].blackOnWhite, true);
  assert.equal(host.frames[1].rows.length, 0);
});

test("a core whose TV memory is smaller than the screen is refused", () => {
  const host = manualHost();
  const core = scriptedCore(host.clock);
  core.lm_framebuffer_words = () => SCREEN_WORDS - 1;
  assert.throws(() => new RunLoop(core, host, options()), RangeError);
});

test("rows that waited for the credit are posted by the frame interval once acknowledged, and the sleep is kept", () => {
  const host = manualHost();
  const core = scriptedCore(host.clock, { msPerRun: 1, script: (n, c) => { if (n === 10) c.poke(0, 1); return Status.BUDGET; } });
  const loop = new RunLoop(core, host, options({ idle: { quietSlices: 1, stepsPerSecond: 100 } }));
  loop.start();
  host.run(4); // the first frame unacknowledged, a change, then an idle sleep of 500 s
  assert.equal(host.frames.length, 1);
  assert.ok(host.delays.at(-1) > 1000);
  loop.shown(1);
  const wait = host.delays.at(-1);
  assert.ok(wait > 0 && wait <= 50, `the frame waits ${wait} ms`);
  assert.equal(host.pending.length, 2, "the sleep and the frame's callback");
  host.clock.t += wait;
  host.pending.pop()();
  assert.equal(host.frames.length, 2);
  const before = runs(core);
  host.run(); // the sleep, not replaced, runs its slice
  assert.equal(runs(core), before + 1);
});

test("a stop with the credit out posts the last screen when the page acknowledges", () => {
  const host = manualHost();
  const core = scriptedCore(host.clock, { script: (n, c) => { if (n === 0) return Status.BUDGET; c.poke(0, 0xbeef); return Status.HALT; } });
  const loop = new RunLoop(core, host, options({ sliceMs: 1 }));
  loop.start();
  host.run(2);
  assert.equal(host.stops[0].kind, "halt");
  assert.equal(host.frames.length, 1);
  loop.shown(1);
  assert.equal(host.frames.length, 2);
  assert.equal(assemble(host.frames)[0], 0xbeef);
});

test("with no idle policy a quiet machine is never throttled", () => {
  assert.equal(NO_THROTTLING, null);
  assert.equal(DEFAULT_OPTIONS.idle, null);
  const host = manualHost();
  const core = scriptedCore(host.clock);
  new RunLoop(core, host, options()).start();
  host.run(50);
  assert.ok(host.delays.every((d) => d === 0));
  assert.equal(runs(core), 200);
});

test("under an idle policy quiet slices sleep to the policy's rate, and input wakes the loop at once", () => {
  const host = manualHost();
  const core = scriptedCore(host.clock, { msPerRun: 1 });
  const loop = new RunLoop(core, host, options({ idle: { quietSlices: 2, stepsPerSecond: 1_000_000 } }));
  loop.start();
  host.run(2); // two quiet slices: no input, the framebuffer as it was
  assert.deepEqual(host.delays, [0, 0, 0]);
  const before = runs(core);
  host.run(); // idle: one chunk of 50,000 steps, then sleep 50 ms less the 1 ms it took
  assert.equal(runs(core), before + 1);
  assert.equal(host.delays.at(-1), 49);
  const stale = host.pending.shift();
  loop.input({ type: "key", word: 5 });
  assert.equal(host.delays.at(-1), 0);
  stale(); // the sleeping slice's callback fires late: it runs nothing
  assert.equal(runs(core), before + 1);
  host.run();
  assert.ok(core.calls.some((c) => c[0] === "key"));
  assert.equal(host.delays.at(-1), 0);
});

test("a held loop runs no slice, even for input, until it is released, then takes the input it queued", () => {
  const host = manualHost();
  const core = scriptedCore(host.clock, { msPerRun: 1 });
  const loop = new RunLoop(core, host, options({ idle: { quietSlices: 1, stepsPerSecond: 1_000_000 } }));
  loop.start();
  host.run(2); // a quiet slice, then an idle one that sleeps
  const before = runs(core);
  const delays = host.delays.length;
  loop.hold();
  loop.input({ type: "key", word: 5 });
  assert.equal(host.delays.length, delays, "input does not wake a held loop");
  host.run(host.pending.length); // the callback scheduled before the hold runs nothing
  assert.equal(runs(core), before);
  loop.release();
  assert.equal(host.delays.at(-1), 0);
  host.run();
  assert.ok(runs(core) > before);
  assert.ok(core.calls.some((c) => c[0] === "key"));
  loop.release(); // releasing a loop that is not held schedules nothing more
  assert.equal(host.pending.length, 1);
});

test("a stop posts the screen as the stopping chunk left it", () => {
  const host = manualHost();
  const core = scriptedCore(host.clock, { script: (n, c) => { c.poke(0, 0xdead); return Status.HALT; } });
  new RunLoop(core, host, options()).start();
  host.run();
  assert.equal(assemble(host.frames)[0], 0xdead);
  assert.equal(host.stops[0].kind, "halt");
});

test("at the step limit no input is offered: the run stops first", () => {
  const host = manualHost();
  const core = scriptedCore(host.clock, { msPerRun: 0.1 });
  const loop = new RunLoop(core, host, options({ stepLimit: 50_000n }));
  loop.start();
  loop.input({ type: "key", word: 3 });
  loop.input({ type: "key", word: 4 });
  host.run();
  assert.deepEqual(core.calls.filter((c) => c[0] === "key"), [["key", 3]]);
  assert.deepEqual(host.stops, [{ kind: "budget", steps: 50_000n }]);
});

test("a key the keyboard stays busy with does not keep an idle machine from sleeping", () => {
  const host = manualHost();
  const core = scriptedCore(host.clock, { msPerRun: 1, keys: () => KeyOffer.BUSY });
  const loop = new RunLoop(core, host, options({ idle: { quietSlices: 2, stepsPerSecond: 1_000_000 } }));
  loop.start();
  loop.input({ type: "key", word: 1 });
  host.run(3);
  assert.equal(host.delays.at(-1), 49);
});

test("an idle policy without a quiet slice or a positive rate is refused", () => {
  const host = manualHost();
  for (const idle of [{ quietSlices: 0, stepsPerSecond: 1 }, { quietSlices: 1, stepsPerSecond: 0 },
    { quietSlices: 1, stepsPerSecond: Infinity }, { quietSlices: 1.5, stepsPerSecond: 1 }])
    assert.throws(() => new RunLoop(scriptedCore(host.clock), host, options({ idle })), RangeError);
});

test("a change too soon after the last frame is posted from a callback when the interval ends, not by a slice", () => {
  const host = manualHost();
  const core = scriptedCore(host.clock, { msPerRun: 20, script: (n, c) => { if (n === 1) c.poke(1, 1); return Status.BUDGET; } });
  showing(host, new RunLoop(core, host, options({ frameMs: 50 }))).start();
  host.run(2); // a frame at 1020, a change at 1040 that must wait to 1070
  assert.equal(host.frames.length, 1);
  assert.deepEqual(host.delays.slice(-2), [30, 0], "the frame's callback, then the next slice");
  host.clock.t += 30;
  host.pending.shift()();
  assert.equal(host.frames.length, 2);
  assert.equal(runs(core), 2, "no slice ran for it");
});

// A scripted guest whose mouse words stand still: cursor state 1, the
// arrow at (100, 100), and nothing outstanding, so every reading after the
// first is current and the arrow never moves, whatever is sent.
function withStillMouse(core) {
  const at = 512;
  new Uint32Array(core.memory.buffer, at, 7).set([1, 100, 100, 0o70, 0o71, 0o70, 0o71]);
  core.observe = () => at;
  return core;
}

test("a pointer place drives the tracker's corrections; a later place replaces one still queued", () => {
  const host = manualHost();
  const core = withStillMouse(scriptedCore(host.clock));
  const loop = new RunLoop(core, host, options({ sliceMs: 1 }));
  loop.input({ type: "pointer", x: 300, y: 50 });
  loop.input({ type: "pointer", x: 400, y: 100 });
  loop.start();
  host.run(3);
  const mice = core.calls.filter((c) => c[0] === "mouse");
  assert.deepEqual(mice[0], ["mouse", 112, 0, 0], "3/8 of the 300-pixel error to the later place");
  assert.ok(mice.every((c) => c[1] === 112 && c[2] === 0));
  host.clock.t += DEFAULT_OPTIONS.statusMs;
  host.run(1);
  assert.ok(host.statuses.length > 0, "a status was posted");
  assert.deepEqual(host.statuses.at(-1).arrow, { x: 100, y: 100 }, "the status carries the arrow read");
});

test("at the queue's bound a place has as many slots as a key: past the motion bound it is queued, past twice the bound dropped", () => {
  const host = manualHost();
  const core = withStillMouse(scriptedCore(host.clock));
  const loop = new RunLoop(core, host, options({ sliceMs: 1, queueLimit: 2 }));
  loop.input({ type: "key", word: 1 });
  loop.input({ type: "mouse", dx: 1, dy: 0, switches: 0 });
  loop.input({ type: "pointer", x: 300, y: 100 });
  loop.input({ type: "key", word: 2 });
  assert.deepEqual(host.notices, [], "the place and the key past the motion bound are queued");
  loop.input({ type: "pointer", x: 120, y: 100 });
  assert.deepEqual(host.notices, ["the input queue holds 4 events: pointer event dropped"]);
  loop.start();
  host.run(3);
  const mice = core.calls.filter((c) => c[0] === "mouse");
  assert.deepEqual(mice[0], ["mouse", 1, 0, 0]);
  assert.deepEqual(mice[1], ["mouse", 75, 0, 0], "3/8 of the 200-pixel error to the queued place, not the dropped one");
});

test("a switch change behind a place waits until the drive ends, and the place behind it waits too", () => {
  const host = manualHost();
  const core = withStillMouse(scriptedCore(host.clock));
  const loop = new RunLoop(core, host, options({ sliceMs: 1 }));
  loop.input({ type: "pointer", x: 400, y: 100 });
  loop.input({ type: "mouse", dx: 0, dy: 0, switches: 1 });
  loop.input({ type: "pointer", x: 101, y: 100 });
  loop.start();
  host.run(40);
  const mice = core.calls.filter((c) => c[0] === "mouse");
  const press = mice.findIndex((c) => c[3] === 1);
  /* The arrow never moves, so the drive ends once STALL_READINGS readings make no progress. */
  assert.equal(press, STALL_READINGS, "the press follows the corrections toward 400");
  assert.ok(mice.slice(0, press).every((c) => c[1] === 112 && c[3] === 0));
  assert.deepEqual(mice.slice(press), [["mouse", 0, 0, 1]], "the place behind the press is within a pixel: nothing more");
});
