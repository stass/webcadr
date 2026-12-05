// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// Runs the browser worker's loop (web/machine.ts) under Node on the real
// core, in interactive time, for SECONDS of host time with no input, and
// prints one line a second: steps, steps per second, the slices of that
// second, how many were quiet (no input taken, no screen change; the
// loop's own record) and how many frames of changed rows the loop posted,
// at most one each 50 ms and each after the last was acknowledged. It is the instrument for the idle policy's trace (engine 9.2;
// TODO.md) and a smoke test of the worker's path that needs no browser.
// Node yields between slices with setImmediate.
//
//   node tools/web-loop.mjs MODULE PROM DISK SECONDS

import { readFileSync } from "node:fs";
import { createInteractive } from "../web/core.ts";
import { DEFAULT_OPTIONS, RunLoop } from "../web/machine.ts";

const [modulePath, promPath, diskPath, secondsText] = process.argv.slice(2);
const seconds = Number(secondsText);
if (diskPath === undefined || !Number.isInteger(seconds) || seconds <= 0) {
  console.error("usage: node tools/web-loop.mjs MODULE PROM DISK SECONDS");
  process.exit(2);
}

const core = await createInteractive(readFileSync(modulePath), readFileSync(promPath), readFileSync(diskPath));
const begin = performance.now();
let nextReport = begin + 1000;
let second = { slices: 0, quiet: 0, frames: 0, steps: core.lm_steps() };
let ended = false;

const report = (now) => {
  const steps = core.lm_steps();
  console.log(`t ${((now - begin) / 1000).toFixed(0)} s, steps ${steps}, ` +
    `${Number(steps - second.steps)} steps/s, slices ${second.slices}, quiet ${second.quiet}, frames ${second.frames}`);
  second = { slices: 0, quiet: 0, frames: 0, steps };
};

const loop = new RunLoop(core, {
  now: () => performance.now(),
  schedule: (delayMs, fn) => {
    const now = performance.now();
    if (ended || now - begin >= seconds * 1000) {
      if (!ended) report(now);
      ended = true;
      return;
    }
    if (now >= nextReport) {
      report(now);
      nextReport += 1000;
    }
    if (delayMs > 0) setTimeout(fn, delayMs);
    else setImmediate(fn);
  },
  sliceEnded: (slice) => {
    second.slices++;
    if (!slice.tookInput && !slice.changed) second.quiet++;
  },
  status: () => {},
  // A page that acknowledges each frame a turn of the event loop after it arrives.
  frame: (frame) => {
    second.frames++;
    setImmediate(() => loop.shown(frame.serial));
  },
  notice: (text) => console.log(`notice: ${text}`),
  stop: (r) => {
    ended = true;
    console.log(`stop: ${r.kind} after ${r.steps} steps${r.kind === "error" ? `: ${r.message}` : ""}`);
  },
}, DEFAULT_OPTIONS);
loop.start();
