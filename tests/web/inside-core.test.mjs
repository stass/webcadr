// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// The worker's run loop (web/machine.ts) with the Inside view's sampler
// (web/inside.ts) on the real core from the shipped Listener checkpoint
// (docs/inside-view.md 3.2, 4): a watched run posts inside messages that
// pass the page's check, with micro-PC samples and Lisp functions named or
// not resident; an unwatched run calls neither lm_micro_pc nor lm_observe.
// Skipped when LM_REF holds no release disk or the checkpoint is not built.

import assert from "node:assert/strict";
import { createHash } from "node:crypto";
import { existsSync, readFileSync } from "node:fs";
import { join } from "node:path";
import { test } from "node:test";
import { createInteractive, declareBase, loadState } from "../../web/core.ts";
import { InsideSampler } from "../../web/inside.ts";
import { DEFAULT_OPTIONS, RunLoop } from "../../web/machine.ts";
import { checkInside } from "../../web/protocol.ts";
import { codeFile } from "./code-names.mjs";

const diskPath = join(process.env.LM_REF ?? "", "disk-sys-100-0.img");
const web = process.env.WEB_BUILD ?? "build/web";
const pin = JSON.parse(readFileSync("web/listener-checkpoint.json", "utf8"));
const listenerPath = join(web, "assets", pin.file);
const skip = process.env.LM_REF === undefined || !existsSync(diskPath) ? "LM_REF holds no release disk"
  : existsSync(listenerPath) ? false : `${listenerPath} is not built (make web-checkpoint)`;
const PROM = "tests/fixtures/100/microload/promh.mcr";

/* The Listener's core, with its calls of the Inside view's two exports counted. */
async function listener() {
  const disk = readFileSync(diskPath);
  const core = await createInteractive(readFileSync(codeFile(web, "lm-core.wasm")), readFileSync(PROM), new Uint8Array(disk));
  declareBase(core, createHash("sha256").update(disk).digest());
  loadState(core, readFileSync(listenerPath));
  const counted = { lm_micro_pc: 0, lm_observe: 0 };
  /* The exports are frozen, so the counting pair stands on an object that inherits the rest. */
  const counting = (name) => ({ value: (...args) => { counted[name]++; return core[name](...args); } });
  return { counted, core: Object.create(core, { lm_micro_pc: counting("lm_micro_pc"), lm_observe: counting("lm_observe") }) };
}

/* Runs `slices` slices of the loop over core, the sampler watching `watch`; the inside messages posted. */
async function run(core, watch, slices) {
  const posted = [];
  const stops = [];
  let left = slices;
  let done;
  const finished = new Promise((resolve) => { done = resolve; });
  const host = {
    now: () => performance.now(),
    /* Once the slices are done nothing more is scheduled, so the test's process can end. */
    schedule: (delay, fn) => { if (left > 0) setTimeout(fn, delay); },
    status: () => {}, frame: () => {}, notice: () => {},
    stop: (report) => { stops.push(report); done(); },
    sliceEnded: () => { if (--left === 0) done(); },
  };
  const sampler = new InsideSampler(core, host.now, (m) => posted.push(m), (text) => assert.fail(text));
  const loop = new RunLoop(core, host, DEFAULT_OPTIONS, sampler);
  sampler.setWatch(watch);
  loop.start();
  await finished;
  assert.deepEqual(stops, [], "the machine runs on");
  return posted;
}

test("a watched run posts inside messages with micro-PC samples and named or not-resident functions", { skip }, async () => {
  const { core, counted } = await listener();
  const posted = await run(core, { tab: "lisp", selected: null, slow: false }, 100);
  assert.ok(posted.length >= 2, `${posted.length} messages`);
  for (const message of posted) assert.equal(checkInside(message), null);
  const last = posted.at(-1);
  assert.ok(last.samples > 0, "the tail calls sampled");
  assert.ok(last.micro.some((w) => w > 0), "the micro-PC map has samples");
  assert.ok(last.functions.length > 0, "a function was sampled");
  for (const row of last.functions) assert.ok(row.name === null ? row.kind !== "" : /^[\x20-\x7e]+$/.test(row.name), JSON.stringify(row));
  assert.ok(last.counts.length === 39 && last.counts[0].value > 0, "the counters were read");
  assert.ok(counted.lm_micro_pc > 0 && counted.lm_observe > 0);
});

test("an unwatched run calls neither lm_micro_pc nor lm_observe", { skip }, async () => {
  const { core, counted } = await listener();
  const posted = await run(core, null, 50);
  assert.deepEqual([posted.length, counted.lm_micro_pc, counted.lm_observe], [0, 0, 0]);
});
