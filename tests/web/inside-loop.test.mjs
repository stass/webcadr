// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// The run loop (web/machine.ts) with the Inside view's sampler
// (web/inside.ts) over a scripted core and a manual clock: no added call
// with a null watch or while held; watched, one lm_micro_pc a chunk and one
// tail call a slice, whose status the loop handles as docs/inside-view.md
// 3.2's table says, within the step limit and in the idle policy's count;
// and the inside messages at their rate, read at the stop the slice ends on.
//
//   node --test tests/web/

import assert from "node:assert/strict";
import { test } from "node:test";
import { Status } from "../../web/core.ts";
import { MESSAGE_MS, SLOW_MESSAGE_MS, InsideSampler } from "../../web/inside.ts";
import { DEFAULT_OPTIONS, RunLoop, TAIL_STEPS } from "../../web/machine.ts";
import { countsBody, functionBody, record } from "./inside-record.mjs";

const FB = 0o100000; /* the core's TV memory words, at byte 1024 */
const OUT = 64; /* where the scripted lm_alloc places the record */

/*
 * A core whose lm_run takes the steps it is given and 3 ms of the clock;
 * tail(call) answers a tail call (one with a boundary) and chunk(call) a
 * chunk. lm_observe writes a record of the asked parts from `parts`.
 */
function scriptedCore(clock, { tail = () => Status.BOUNDARY, chunk = () => Status.BUDGET, parts = null } = {}) {
  const memory = { buffer: new ArrayBuffer(1024 + FB * 4) };
  const calls = [];
  let steps = 0n;
  const fill = parts ?? { 0: functionBody(), 1: countsBody() };
  const core = {
    memory, calls,
    lm_steps: () => steps,
    lm_icount: () => steps / 2n,
    lm_vtime: () => 7n,
    lm_t1_compiled_steps: () => 0n,
    lm_run(n, boundary) {
      calls.push([boundary === 0n ? "run" : "tail", n, boundary]);
      clock.t += 3;
      const status = boundary === 0n ? chunk(calls.length) : tail(calls.length);
      steps += status === Status.BOUNDARY ? n / 2n : n;
      return status;
    },
    lm_advance_time: () => 1,
    lm_offer_key: () => 0,
    lm_mouse: () => 1,
    lm_mouse_observe: () => 0,
    lm_framebuffer: () => 1024,
    lm_framebuffer_words: () => FB,
    lm_tv_mode: () => 0,
    lm_stop_upc: () => 0o1234,
    lm_stop_cause: () => 5,
    lm_stop_word: () => 0o777n,
    lm_alloc: () => OUT,
    lm_micro_pc() { calls.push(["micro"]); return 0o2345; },
    lm_observe(asked, selected, out, capacity) {
      calls.push(["observe", asked]);
      const bytes = record(Object.fromEntries(Object.entries(fill).filter(([p]) => asked & (1 << Number(p)))));
      assert.ok(bytes.length <= capacity);
      new Uint8Array(memory.buffer, out, bytes.length).set(bytes);
      return bytes.length;
    },
  };
  return core;
}

function manualHost() {
  const clock = { t: 1000 };
  const host = {
    clock, pending: [], notices: [], stops: [], slices: [],
    now: () => clock.t,
    schedule(delay, fn) { host.pending.push(fn); },
    status: () => {},
    frame: () => {},
    notice: (t) => host.notices.push(t),
    stop: (r) => host.stops.push(r),
    sliceEnded: (s) => host.slices.push(s),
    run(n = 1) { for (let i = 0; i < n && host.pending.length > 0; i++) host.pending.shift()(); },
  };
  return host;
}

/* A loop over a scripted core with a sampler; `posted` collects the inside messages. */
function setup({ options = {}, ...script } = {}) {
  const host = manualHost();
  const core = scriptedCore(host.clock, script);
  const posted = [];
  const sampler = new InsideSampler(core, host.now, (m) => posted.push(m), host.notice);
  const loop = new RunLoop(core, host, { ...DEFAULT_OPTIONS, ...options }, sampler);
  return { host, core, sampler, loop, posted };
}

const kinds = (core, kind) => core.calls.filter((c) => c[0] === kind);
const WATCH = { tab: null, selected: null, slow: false };

test("with a null watch the loop calls neither lm_micro_pc nor lm_observe and makes no tail call", () => {
  const { host, core, loop, posted } = setup();
  loop.start();
  host.run(5);
  assert.ok(kinds(core, "run").length > 0);
  assert.deepEqual([kinds(core, "micro").length, kinds(core, "observe").length, kinds(core, "tail").length], [0, 0, 0]);
  assert.equal(posted.length, 0);
});

test("watched, the loop samples the micro-PC once a chunk and makes one tail call a slice, to the next boundary", () => {
  const { host, core, sampler, loop } = setup();
  sampler.setWatch(WATCH);
  core.calls.length = 0;
  loop.start();
  host.run(1);
  /* 3 ms a chunk: four chunks fill the 10 ms slice, then the tail call. */
  assert.deepEqual(core.calls.filter((c) => c[0] !== "observe").map((c) => c[0]),
    ["run", "micro", "run", "micro", "run", "micro", "run", "micro", "tail"]);
  const [, steps, boundary] = kinds(core, "tail")[0];
  assert.equal(steps, TAIL_STEPS);
  assert.equal(boundary, 4n * 50_000n / 2n + 1n, "the boundary is the next macroinstruction");
  assert.equal(sampler.profile.micro[0o2345], 4);
  assert.equal(sampler.profile.samples, 1);
  assert.equal(sampler.profile.now.name, "LISTENER-LOOP");
  assert.equal(host.slices[0].ran, 4n * 50_000n + TAIL_STEPS / 2n, "the tail's steps are the slice's, in the idle count");
});

test("a tail call's BUDGET stop counts as missed and samples no function", () => {
  const { host, sampler, loop } = setup({ tail: () => Status.BUDGET });
  sampler.setWatch(WATCH);
  loop.start();
  host.run(2);
  assert.deepEqual([sampler.profile.samples, sampler.profile.missed, sampler.profile.top(5).length], [2, 2, 0]);
  assert.equal(host.slices[0].ran, 4n * 50_000n + TAIL_STEPS);
});

test("any other status of the tail call stops the machine with its report", () => {
  const { host, sampler, loop } = setup({ tail: () => Status.FAULT });
  sampler.setWatch(WATCH);
  loop.start();
  host.run(1);
  assert.equal(host.stops.length, 1);
  assert.match(host.stops[0].message, /^FAULT, cause 5, at micro-PC 1234/);
  assert.equal(sampler.profile.samples, 0);
  host.run(5);
  assert.equal(host.stops.length, 1, "nothing runs after the stop");
});

test("the step limit shortens the tail call, and with no steps left skips it, sampling nothing", () => {
  const short = setup({ options: { stepLimit: 4n * 50_000n + 100n }, tail: () => Status.BUDGET });
  short.sampler.setWatch(WATCH);
  short.loop.start();
  short.host.run(1);
  assert.equal(kinds(short.core, "tail")[0][1], 100n);
  assert.equal(short.core.lm_steps(), 4n * 50_000n + 100n);
  short.host.run(1);
  assert.equal(short.host.stops[0].kind, "budget");

  const none = setup({ options: { stepLimit: 4n * 50_000n } });
  none.sampler.setWatch(WATCH);
  none.loop.start();
  none.host.run(1);
  assert.equal(kinds(none.core, "tail").length, 0);
  assert.equal(none.sampler.profile.samples, 0);
});

test("a held loop runs and samples nothing, whenever the hold begins; a watch on it is answered with one message at once", () => {
  const { host, core, sampler, loop, posted } = setup();
  sampler.setWatch(WATCH);
  loop.start();
  host.run(1);
  /* Held from inside a slice, as at its end, and between slices. */
  host.sliceEnded = () => loop.hold();
  host.run(1);
  host.sliceEnded = () => {};
  core.calls.length = 0;
  posted.length = 0;
  host.run(5);
  loop.hold();
  host.run(5);
  assert.deepEqual(core.calls, []);
  sampler.setWatch(WATCH);
  assert.equal(posted.length, 1);
  assert.deepEqual(core.calls.map((c) => c[0]), ["observe"]);
  assert.equal(posted[0].counts[0].name, "%COUNT-FIRST-LEVEL-MAP-RELOADS");
  assert.equal(posted[0].counts[0].value, 1);
});

test("messages come every 250 ms, or every second when slow, and stop with a null watch", () => {
  const { host, sampler, loop, posted } = setup();
  sampler.setWatch(WATCH);
  loop.start();
  host.run(100); /* 15 ms a slice: 1.5 s */
  const fast = posted.length;
  assert.ok(Math.abs(fast - 1 - 1500 / MESSAGE_MS) <= 1, `${fast} messages`);
  sampler.setWatch({ ...WATCH, slow: true });
  const before = posted.length;
  host.run(100);
  assert.ok(Math.abs(posted.length - before - 1500 / SLOW_MESSAGE_MS) <= 1, `${posted.length - before} slow messages`);
  const last = sampler.profile.samples;
  sampler.setWatch(null);
  const closed = posted.length;
  host.run(100);
  assert.equal(posted.length, closed);
  sampler.setWatch(WATCH);
  assert.equal(posted.at(-1).samples, last, "nothing was sampled while closed");
});

test("the running time decays the weights; a hold passes none", () => {
  const { host, sampler, loop, posted } = setup();
  sampler.setWatch(WATCH);
  loop.start();
  host.run(1);
  sampler.setWatch(WATCH);
  const { address, weight } = posted.at(-1).now;
  loop.hold();
  host.clock.t += 60_000;
  sampler.setWatch(WATCH);
  assert.equal(posted.at(-1).now.weight, weight, "a hold does not fade the profile");
  loop.release();
  sampler.setWatch(null);
  host.run(400); /* 4.8 s of 12 ms slices, unwatched */
  sampler.setWatch(WATCH);
  assert.ok(posted.at(-1).functions.find((row) => row.address === address).weight < weight / 2, "unwatched running time fades it");
  assert.equal(posted.at(-1).now, null, "an unwatched run leaves no latest sample");
});

test("the latest valid counters carry over a reading where the part is absent", () => {
  const { host, sampler, loop, posted } = setup({ parts: { 0: functionBody() } });
  sampler.setWatch(WATCH);
  assert.deepEqual([posted[0].counts, posted[0].countsAt], [[], null]);
  const withCounts = setup();
  withCounts.sampler.setWatch(WATCH);
  const first = withCounts.posted[0];
  withCounts.core.lm_observe = () => 0;
  withCounts.host.clock.t += 500;
  withCounts.sampler.setWatch(WATCH);
  const second = withCounts.posted[1];
  assert.deepEqual([second.counts, second.countsAt], [first.counts, first.at]);
  assert.match(withCounts.host.notices[0], /refused/);
  void host; void loop;
});
