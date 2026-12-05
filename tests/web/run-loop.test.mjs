// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// The worker's run loop (web/machine.ts) over a scripted core and a manual
// clock and scheduler: slices bounded by time, the host's time and one
// input event before each lm_run, the input queue's order and bound, the
// stop reports, frames, and the idle policy with its default off.
//
//   node --test tests/web/

import assert from "node:assert/strict";
import { test } from "node:test";
import { DEFAULT_OPTIONS, NO_THROTTLING, RunLoop } from "../../web/machine.ts";
import { KeyOffer, Status } from "../../web/core.ts";

const FB = 64; // the scripted core's framebuffer words, at byte 1024

// A core whose lm_run takes `steps` steps and `msPerRun` of the clock;
// script(call) may change the framebuffer or return another status.
function scriptedCore(clock, { msPerRun = 3, script = () => Status.BUDGET, keys = () => KeyOffer.TAKEN } = {}) {
  const memory = { buffer: new ArrayBuffer(4096) };
  const calls = [];
  let steps = 0n;
  let runs = 0;
  const core = {
    memory, calls,
    lm_steps: () => steps,
    lm_icount: () => steps / 2n,
    lm_vtime: () => 7n,
    lm_run(chunk) {
      calls.push(["run", chunk]);
      steps += chunk;
      clock.t += msPerRun;
      return script(runs++, core);
    },
    lm_advance_time(vtime) { calls.push(["time", vtime]); return 1; },
    lm_offer_key(word) { calls.push(["key", word]); return keys(word); },
    lm_mouse(dx, dy, switches) { calls.push(["mouse", dx, dy, switches]); return switches <= 7 ? 1 : 0; },
    lm_framebuffer: () => 1024,
    lm_framebuffer_words: () => FB,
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
    frame: (w) => host.frames.push(w),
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

test("input is offered one event per chunk, in order and uncoalesced", () => {
  const host = manualHost();
  const core = scriptedCore(host.clock);
  const loop = new RunLoop(core, host, options());
  loop.start();
  loop.input({ type: "mouse", dx: 1, dy: 0, switches: 0 });
  loop.input({ type: "mouse", dx: 1, dy: 0, switches: 0 });
  loop.input({ type: "key", word: 0o42 });
  host.run();
  const kinds = core.calls.map((c) => c[0]);
  assert.deepEqual(kinds.slice(0, 8), ["time", "mouse", "run", "time", "mouse", "run", "time", "key"]);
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

test("an event beyond the queue's bound is dropped with a notice", () => {
  const host = manualHost();
  const loop = new RunLoop(scriptedCore(host.clock), host, options({ queueLimit: 2 }));
  for (let i = 0; i < 3; i++) loop.input({ type: "key", word: i });
  assert.deepEqual(host.notices, ["the input queue holds 2 events: key event dropped"]);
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

test("a changed framebuffer is posted as a copy, at most once per frame interval, and the last change is not lost", () => {
  const host = manualHost();
  const core = scriptedCore(host.clock, { msPerRun: 20 });
  const loop = new RunLoop(core, host, options({ frameMs: 50 }));
  loop.start();
  host.run(); // the first frame is always posted
  assert.equal(host.frames.length, 1);
  core.poke(3, 9);
  host.run(); // 20 ms later: changed but too soon
  assert.equal(host.frames.length, 1);
  host.run(2); // 60 ms after the first: the pending change goes out
  assert.equal(host.frames.length, 2);
  assert.equal(host.frames[1][3], 9);
  core.poke(3, 10);
  assert.equal(host.frames[1][3], 9, "a frame is a copy");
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

test("a stop posts the screen as the stopping chunk left it", () => {
  const host = manualHost();
  const core = scriptedCore(host.clock, { script: (n, c) => { c.poke(0, 0xdead); return Status.HALT; } });
  new RunLoop(core, host, options()).start();
  host.run();
  assert.equal(host.frames.at(-1)[0], 0xdead);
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

test("an idle sleep ends when a pending screen's frame interval does, not after the whole sleep", () => {
  const host = manualHost();
  const core = scriptedCore(host.clock, { msPerRun: 1, script: (n, c) => { if (n === 10) c.poke(1, 1); return Status.BUDGET; } });
  new RunLoop(core, host, options({ idle: { quietSlices: 2, stepsPerSecond: 1000 } })).start();
  host.run(5); // a frame posted, a change that waits out the frame interval, then quiet slices to idle
  assert.equal(host.frames.length, 1);
  const sleep = host.delays.at(-1);
  assert.ok(sleep > 0 && sleep < 50, `slept ${sleep} ms, not to the frame interval`);
});
