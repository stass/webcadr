// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// The worker's run loop (web/machine.ts) with the Inside view's sampler
// (web/inside.ts) on the real core from the shipped Listener checkpoint
// (docs/inside-view.md 3.2, 4): a watched run posts inside messages that
// pass the page's check, with micro-PC samples and Lisp functions named or
// not resident; with the shipped function-name table (web/function-names.ts)
// most of the functions a watched run samples are named, and every name
// read resident agrees with the table; an unwatched run calls neither
// lm_micro_pc nor lm_observe; the Lisp tab lists the heaviest FEF in
// whole lines, none of them marked undefined or invalid.
// Skipped when LM_REF holds no release disk or the checkpoint is not built.

import assert from "node:assert/strict";
import { createHash } from "node:crypto";
import { existsSync, readFileSync } from "node:fs";
import { join } from "node:path";
import { test } from "node:test";
import { ASSETS } from "../../web/asset-manifest.ts";
import { createInteractive, declareBase, loadState } from "../../web/core.ts";
import { FunctionNames } from "../../web/function-names.ts";
import { InsideSampler } from "../../web/inside.ts";
import { hotRoutines } from "../../web/inside-micro.ts";
import { MicroLabels } from "../../web/micro-labels.ts";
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
async function run(core, watch, slices, sampler = undefined) {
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
  sampler ??= new InsideSampler(core, host.now, (m) => posted.push(m), (text) => assert.fail(text));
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

test("the Lisp tab lists the heaviest FEF: whole lines from its code, none marked undefined or invalid, with the samples' weights",
  { skip }, async () => {
    const { core } = await listener();
    const posted = await run(core, { tab: "lisp", selected: null, slow: false }, 100);
    const message = posted.findLast((m) => m.listing !== undefined);
    assert.ok(message !== undefined, "a message carries a listing");
    const { listing, functions } = message;
    assert.ok(functions.some((row) => row.address === listing.address && row.kind === "fef-pointer"), "the listed function is a sampled FEF");
    assert.ok(listing.end === null || listing.end === "cut", `the walk ended ${listing.end}`);
    assert.ok(listing.lines.length >= 3 && listing.lines.length <= 512, `${listing.lines.length} lines`);
    for (const [k, line] of listing.lines.entries()) {
      assert.ok(line.text.startsWith(`${line.pc.toString(8)}  `), `the line ${JSON.stringify(line.text)} begins with its PC`);
      assert.doesNotMatch(line.text, /; (undefined|invalid)/, line.text);
      if (k > 0) assert.ok(line.pc > listing.lines[k - 1].pc);
    }
    assert.ok(listing.lines.some((line) => line.weight > 0), "the heaviest function's samples fall on its lines");
  });

test("an unwatched run calls neither lm_micro_pc nor lm_observe", { skip }, async () => {
  const { core, counted } = await listener();
  const posted = await run(core, null, 50);
  assert.deepEqual([posted.length, counted.lm_micro_pc, counted.lm_observe], [0, 0, 0]);
});

test("a watched run's micro-PC weights name several routines from microcode 323's labels, none of them word 0's",
  { skip }, async () => {
    const labels = MicroLabels.parse(readFileSync("profiles/100/ucode-labels.txt"));
    const { core } = await listener();
    const posted = await run(core, { tab: "microcode", selected: null, slow: false }, 100);
    const top = hotRoutines(posted.at(-1).micro, labels, 5);
    assert.ok(top.length >= 3, `${top.length} routines sampled`);
    for (const routine of top) {
      assert.match(routine.label, /^[\x21-\x7e]{1,64}$/, JSON.stringify(routine));
      /* A sampler that read the stop record, whose address is 0 after a BUDGET stop, would weigh word 0 alone (docs/inside-view.md 13). */
      assert.ok(routine.start > 0, `${routine.label} holds word 0`);
    }
  });

const namesPath = join(web, "function-names-sys-100-0.json");

test("with the shipped function-name table most sampled functions are named, and every resident name agrees with it",
  { skip: skip || (existsSync(namesPath) ? false : `${namesPath} is not built (make web-release-files)`) }, async () => {
  const table = FunctionNames.parse(readFileSync(namesPath), ASSETS.disk.sha256);
  assert.ok(table.size > 10_000, `${table.size} names`);
  const { core } = await listener();
  const posted = [];
  const sampler = new InsideSampler(core, () => performance.now(), (m) => posted.push(m), (text) => assert.fail(text),
    async () => table);
  const resident = new Map();
  const sample = sampler.profile.functionSample.bind(sampler.profile);
  sampler.profile.functionSample = (reading) => {
    if (reading?.name.status === "text") resident.set(reading.address, reading.name.text);
    sample(reading);
  };
  await run(core, { tab: "lisp", selected: null, slow: false }, 100, sampler);
  const rows = sampler.profile.top(20);
  const named = rows.filter((row) => row.name !== null).length;
  sampler.profile.names = null;
  const unnamed = sampler.profile.top(20).filter((row) => row.name !== null).length;
  console.log(`named ${named} of ${rows.length} top functions with the table, ${unnamed} without`);
  assert.ok(named >= rows.length * 0.8, `${named} of ${rows.length} named`);
  assert.ok(resident.size > 0, "some name was read resident");
  for (const [address, text] of resident) {
    const listed = table.find(address);
          if (listed !== null && !text.includes("...")) assert.equal(listed, text, `the FEF at ${address.toString(8)}`);
  }
  assert.ok([...resident.keys()].some((address) => table.find(address) !== null), "a resident name is in the table");
});
