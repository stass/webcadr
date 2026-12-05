// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// The interactive exports (src/host/wasm.c) and the run loop on the real
// core and the release disk in LM_REF: interactive time is taken from
// power-on only, a deterministic machine refuses the host's time and
// input, and the loop runs slices with the screen's TV memory in view.
// Skipped when LM_REF holds no release disk.

import assert from "node:assert/strict";
import { existsSync, readFileSync } from "node:fs";
import { join } from "node:path";
import { test } from "node:test";
import { createInteractive, KeyOffer, place, readCString, Status } from "../../web/core.ts";
import { DEFAULT_OPTIONS, RunLoop } from "../../web/machine.ts";

const disk = join(process.env.LM_REF ?? "", "disk-sys-100-0.img");
const skip = process.env.LM_REF === undefined || !existsSync(disk) ? "LM_REF holds no release disk" : false;
const module = () => readFileSync(join(process.env.WEB_BUILD ?? "build/web", "lm-core.wasm"));
const prom = () => readFileSync("tests/fixtures/100/microload/promh.mcr");

test("an interactive machine takes the host's time and input, and is not set again once it has run", { skip }, async () => {
  const core = await createInteractive(module(), prom(), readFileSync(disk));
  assert.equal(core.lm_framebuffer_words(), 0o100000);
  assert.ok(core.lm_framebuffer() !== 0);
  assert.equal(core.lm_run(1000n, 0n), Status.BUDGET);
  assert.ok(core.lm_advance_time(20_000n));
  assert.ok(core.lm_mouse(1, -1, 0));
  assert.ok(!core.lm_mouse(4096, 0, 0));
  assert.notEqual(core.lm_offer_key(1), KeyOffer.NO_MACHINE);
  assert.ok(!core.lm_set_interactive());
  assert.match(readCString(core.memory, core.lm_error() >>> 0), /from power-on/);
});

test("a deterministic machine refuses the host's time and input", { skip }, async () => {
  const bytes = readFileSync(disk);
  let core;
  const read = (block, n, dst) => {
    new Uint8Array(core.memory.buffer, dst >>> 0, n * 1024).set(bytes.subarray(block * 1024, (block + n) * 1024));
    return 0;
  };
  ({ exports: core } = (await WebAssembly.instantiate(module(), { lm_host: { disk_read: read } })).instance);
  const image = prom();
  const log = new TextEncoder().encode("1000000 key 76200121\n");
  assert.ok(core.lm_create(place(core, image), image.length, bytes.length / 1024, place(core, log), log.length, 1000),
    readCString(core.memory, core.lm_error() >>> 0));
  assert.ok(!core.lm_set_interactive());
  assert.match(readCString(core.memory, core.lm_error() >>> 0), /no event log/);
  assert.ok(!core.lm_advance_time(1n));
  assert.ok(!core.lm_mouse(0, 0, 0));
  assert.equal(core.lm_offer_key(1), KeyOffer.NO_MACHINE);
});

test("the run loop runs the real core in slices and posts its screen", { skip }, async () => {
  const core = await createInteractive(module(), prom(), readFileSync(disk));
  const frames = [];
  const stops = [];
  await new Promise((resolve) => {
    const loop = new RunLoop(core, {
      now: () => performance.now(),
      schedule: (delay, fn) => setTimeout(fn, delay),
      status: () => {},
      // The page acknowledges each frame a turn of the event loop after it arrives.
      frame: (f) => { frames.push(f); setTimeout(() => loop.shown(f.serial), 0); },
      notice: (t) => assert.fail(t),
      stop: (r) => { stops.push(r); resolve(); },
    }, { ...DEFAULT_OPTIONS, stepLimit: 2_000_000n });
    loop.start();
  });
  assert.deepEqual(stops, [{ kind: "budget", steps: 2_000_000n }]);
  assert.ok(frames.length >= 1 && frames[0].rows.length === 963);
  assert.ok(frames.every((f, i) => f.serial === i + 1 && f.words.length === f.rows.length * 24));
});
