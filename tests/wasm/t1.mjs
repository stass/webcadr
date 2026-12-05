// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// T1's module on the Wasm core (plan.md S6.5; docs/design-ucode-compiler.md
// 3.3, 7 and 11). Instances of the core boot the release disk from the
// PROM in deterministic time, each loaded by section 7's steps 2 to 6:
//
// * t0 is offered no module, and runs T0;
// * t1 is offered the module, which must come into force once the boot
//   has loaded MCR1 and retire steps;
// * digest is offered the module with one byte of its key's control-store
//   digest changed: the claim is granted, and it must retire no step;
// * abi is offered the module with one byte of its key's ABI version
//   changed: the loader must refuse it at step 3, before it writes a slot,
//   and it must retire no step.
//
// A second module offered to t1 must be refused at the claim with the
// table unchanged. All four must reach the same step count, stop, record
// digest and state digest (lm_t1_state_digest) at each of ten checkpoints
// of the slice, the microload's boundaries found through its record; then
// t1 takes single blocks (lm_t1_retire) and t0 runs to the same step count
// after each, with the state digests equal at every exit. Prints the steps
// t1 retired in blocks. Exits non-zero on failure.
//
//   node tests/wasm/t1.mjs CORE MODULE PROM DISK [STEPS [EXITS]]

import { closeSync, fstatSync, openSync, readFileSync, readSync } from "node:fs";

const BLOCK_BYTES = 1024;
const KEY_SECTION = "lm.t1.key";
const KEY_BYTES = 64;
const HALF = 32;
const SLOT_BASE = 1;
const SLOT_COUNT = 16384;
const STATUS = ["OK", "UNIMPLEMENTED", "HALT", "FAULT", "BUDGET", "BOUNDARY"];
const CHECKPOINTS = 10n;

function fail(message) {
  console.error(`t1: ${message}`);
  process.exit(1);
}

const [corePath, modulePath, promPath, diskPath, stepsArg, exitsArg] = process.argv.slice(2);
if (diskPath === undefined) fail("usage: node tests/wasm/t1.mjs CORE MODULE PROM DISK [STEPS [EXITS]]");
const STEPS = BigInt(stepsArg ?? "20000000");
const EXITS = Number(exitsArg ?? "40");

const coreModule = new WebAssembly.Module(readFileSync(corePath));
const prom = readFileSync(promPath);
const moduleBytes = new Uint8Array(readFileSync(modulePath));
const diskFd = openSync(diskPath, "r");
const diskBlocks = fstatSync(diskFd).size / BLOCK_BYTES;
if (!Number.isInteger(diskBlocks) || diskBlocks === 0) fail(`${diskPath}: not a whole number of blocks`);

/* The download sink's imports (src/host/wasm.c), refusing every file. */
const REFUSING_SINK = { download_begin: () => 0, download_append: () => 0, download_finish: () => {}, download_discard: () => {} };
/* A declared base identity, so a state image needs no hash of the whole disk; the same for every instance. */
const BASE = new Uint8Array(32).fill(0x5a);

function place(core, bytes) {
  const address = core.lm_alloc(bytes.length) >>> 0;
  if (address === 0) fail("lm_alloc refused a small buffer");
  new Uint8Array(core.memory.buffer, address, bytes.length).set(bytes);
  return address;
}

function readCString(memory, address) {
  const bytes = new Uint8Array(memory.buffer);
  return new TextDecoder("ascii").decode(bytes.subarray(address, bytes.indexOf(0, address)));
}

const hex = (bytes) => Buffer.from(bytes).toString("hex");
const same = (a, b) => a.length === b.length && a.every((v, i) => v === b[i]);

// A powered-on machine on a new instance of the core, its disk read from the file.
function machine(name) {
  let core;
  const diskRead = (block, count, dst) => {
    const view = new Uint8Array(core.memory.buffer, dst >>> 0, (count >>> 0) * BLOCK_BYTES);
    return readSync(diskFd, view, 0, view.length, (block >>> 0) * BLOCK_BYTES) === view.length ? 0 : 1;
  };
  core = new WebAssembly.Instance(coreModule, {
    lm_host: { disk_read: diskRead, time_of_day: () => 0n, ...REFUSING_SINK },
  }).exports;
  if (!core.lm_create(place(core, prom), prom.length, diskBlocks, 0, 0, diskBlocks, 0n) ||
      !core.lm_declare_base(place(core, BASE)))
    fail(`${name}: ${readCString(core.memory, core.lm_error() >>> 0)}`);
  return { name, core };
}

// The module's bytes with one byte of its key flipped, at `offset` in the key.
function withKeyByte(offset) {
  const name = new TextEncoder().encode(KEY_SECTION);
  const at = moduleBytes.findIndex((_, i) => same(moduleBytes.subarray(i, i + name.length), name));
  if (at < 0) fail("the module has no key section");
  const bytes = moduleBytes.slice();
  bytes[at + name.length + offset] ^= 1;
  return bytes;
}

// The block region's slots, to show a refused load wrote none.
const slots = (core) => Array.from({ length: SLOT_COUNT }, (_, i) => core.__indirect_function_table.get(SLOT_BASE + i));

// Section 7's steps 2 to 6. Returns null when the module is offered, else the step that refused it.
function load(core, bytes) {
  const module = new WebAssembly.Module(bytes);
  const keys = WebAssembly.Module.customSections(module, KEY_SECTION);
  if (keys.length !== 1 || keys[0].byteLength !== KEY_BYTES) return "step 3: the key section";
  const key = new Uint8Array(keys[0]);
  if (!same(key.subarray(0, HALF), new Uint8Array(core.memory.buffer, core.lm_t1_abi() >>> 0, HALF)))
    return "step 3: another ABI version";
  if (!core.lm_t1_claim(place(core, key.subarray(HALF)))) return "step 4: the claim";
  new WebAssembly.Instance(module, { env: { memory: core.memory, table: core.__indirect_function_table } });
  if (!core.lm_t1_offer()) return "step 6: the offer";
  return null;
}

function stateDigest(m) {
  const address = m.core.lm_t1_state_digest() >>> 0;
  if (address === 0) fail(`${m.name}: ${readCString(m.core.memory, m.core.lm_error() >>> 0)}`);
  return hex(new Uint8Array(m.core.memory.buffer, address, HALF));
}

// What two instances must agree on; a stopped machine's stop record too.
function view(m, status) {
  const c = m.core;
  return { status: STATUS[status] ?? status, steps: c.lm_steps(), icount: c.lm_icount(), record: c.lm_digest(),
           records: c.lm_digest_records(), cause: c.lm_stop_cause(), upc: c.lm_stop_upc(), word: c.lm_stop_word(),
           state: stateDigest(m) };
}

function agree(where, reference, other) {
  for (const field of Object.keys(reference))
    if (field !== "name" && reference[field] !== other[field])
      fail(`${where}: ${other.name} ${field} ${other[field]}, ${reference.name} ${reference[field]}`);
}

const t0 = machine("t0");
const t1 = machine("t1");
const digest = machine("digest");
const abi = machine("abi");

let refused = load(t1.core, moduleBytes);
if (refused !== null) fail(`the module was refused at ${refused}`);
refused = load(digest.core, withKeyByte(HALF));
if (refused !== null) fail(`the module with another digest was refused at ${refused}; the claim must be granted`);
const before = slots(abi.core);
refused = load(abi.core, withKeyByte(0));
if (refused !== "step 3: another ABI version") fail(`the module with another ABI version: ${refused ?? "offered"}`);
if (!slots(abi.core).every((f, i) => f === before[i])) fail("the refused module wrote a slot");
const inForce = slots(t1.core);
refused = load(t1.core, withKeyByte(HALF));
if (refused !== "step 4: the claim") fail(`a second module: ${refused ?? "offered"}`);
if (!slots(t1.core).every((f, i) => f === inForce[i])) fail("the second module changed the block region");

const machines = [t0, t1, digest, abi];
for (let k = 1n; k <= CHECKPOINTS; k++) {
  const target = (STEPS * k) / CHECKPOINTS;
  const views = machines.map((m) => ({ name: m.name, ...view(m, m.core.lm_run(target - m.core.lm_steps(), 0n)) }));
  for (const v of views.slice(1)) agree(`checkpoint ${k} (step ${target})`, views[0], v);
  if (views[0].status !== "BUDGET") fail(`checkpoint ${k}: the boot stopped ${views[0].status}`);
}
for (const m of [digest, abi])
  if (m.core.lm_t1_compiled_steps() !== 0n) fail(`${m.name} retired ${m.core.lm_t1_compiled_steps()} steps compiled`);
const compiled = t1.core.lm_t1_compiled_steps();
if (compiled === 0n) fail("the module retired no step");
if (t0.core.lm_digest_records() === 0n) fail("the slice passed no boundary, so the record was never in force");

// Every exit of the next blocks, against T0 at the same step count.
for (let i = 0; i < EXITS; i++) {
  const status = t1.core.lm_t1_retire();
  const steps = t1.core.lm_steps();
  let reached = 4; // BUDGET
  while (STATUS[reached] === "BUDGET" && t0.core.lm_steps() < steps)
    reached = t0.core.lm_run(steps - t0.core.lm_steps(), 0n);
  // A stop at an exit is S6.6's terminal comparison; this slice of the boot has none. The state
  // digest leaves out the stop record, so both runs must end at their budgets.
  if (STATUS[status] !== "BUDGET") fail(`exit ${i}: t1 stopped ${STATUS[status]}`);
  if (STATUS[reached] !== "BUDGET") fail(`exit ${i}: t0 stopped ${STATUS[reached]}`);
  if (t0.core.lm_steps() !== steps) fail(`exit ${i}: t0 at step ${t0.core.lm_steps()}, t1 at ${steps}`);
  if (stateDigest(t0) !== stateDigest(t1)) fail(`exit ${i}, step ${steps}: the state digests differ`);
}

closeSync(diskFd);
const share = Number((compiled * 10000n) / STEPS) / 100;
console.log(`t1: ${STEPS} steps equal to T0's at ${CHECKPOINTS} checkpoints and ${EXITS} exits; ` +
            `${compiled} retired in blocks (${share}%); the mismatched keys retired none`);
