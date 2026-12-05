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
// t1 takes single blocks (lm_t1_retire) and t0 follows each (exitAgrees).
// Prints the steps t1 retired in blocks. Exits 3 when t1 differs from t0
// (a difference of exitAgrees or agree, or a count of steps retired in
// blocks other than the one expected), 1 on any other failure, so that
// make check-seeded counts only a difference as a seed caught.
//
// With `programs`, it runs instead each generated microprogram that
// tests/wasm/t1_programs.c wrote in DIR, once with its module and once
// with the module that calls every operation (rule 1 of 5.4): t0 and t1
// load the program's state image, and t1 is offered the module; they
// must agree at every exit up to the program's terminal stop, which must be
// the stop the program states, at the address and after the steps it states, and t1 must have
// retired in blocks exactly those steps less the ones it states T0 takes
// (its MANIFEST line: NAME T0_STEPS STEPS STATUS CAUSE UPC).
//
//   node tests/wasm/t1.mjs CORE MODULE PROM DISK [STEPS [EXITS]]
//   node tests/wasm/t1.mjs programs CORE PROM DISK DIR

import { createHash } from "node:crypto";
import { closeSync, fstatSync, openSync, readFileSync, readSync } from "node:fs";

const BLOCK_BYTES = 1024;
const KEY_SECTION = "lm.t1.key";
const KEY_BYTES = 64;
const HALF = 32;
const SLOT_BASE = 1;
const SLOT_COUNT = 16384;
const STATUS = ["OK", "UNIMPLEMENTED", "HALT", "FAULT", "BUDGET", "BOUNDARY"];
const CHECKPOINTS = 10n;
// lm_t1_retire's budget: LM_CADR_DIGEST_UNITS + LM_T1_BLOCK_STEPS + 1.
const RETIRE_BUDGET = 16384n + 32n + 1n;
const PROGRAM_EXITS = 5000;

function fail(message) {
  console.error(`t1: ${message}`);
  process.exit(1);
}

function differ(message) {
  console.error(`t1: ${message}`);
  process.exit(3);
}

const programs = process.argv[2] === "programs";
const [corePath, modulePath, promPath, diskPath, stepsArg, exitsArg] = programs
  ? [process.argv[3], null, process.argv[4], process.argv[5]] : process.argv.slice(2);
const programsDir = programs ? process.argv[6] : null;
if (diskPath === undefined || (programs && programsDir === undefined))
  fail("usage: node tests/wasm/t1.mjs CORE MODULE PROM DISK [STEPS [EXITS]] | programs CORE PROM DISK DIR");
const STEPS = BigInt(stepsArg ?? "20000000");
const EXITS = Number(exitsArg ?? "40");

const coreModule = new WebAssembly.Module(readFileSync(corePath));
const prom = readFileSync(promPath);
const diskFd = openSync(diskPath, "r");
const diskBlocks = fstatSync(diskFd).size / BLOCK_BYTES;
if (!Number.isInteger(diskBlocks) || diskBlocks === 0) fail(`${diskPath}: not a whole number of blocks`);

/* The download sink's imports (src/host/wasm.c), refusing every file. */
const REFUSING_SINK = { download_begin: () => 0, download_append: () => 0, download_finish: () => {}, download_discard: () => {} };
/*
 * The declared base identity, the same for every instance: for the boot a
 * stand-in, so a state image needs no hash of the whole disk; for the
 * programs the disk's SHA-256, which the images the writer made carry.
 */
function diskSha256() {
  const hash = createHash("sha256");
  const chunk = Buffer.alloc(BLOCK_BYTES * 4096);
  for (let at = 0, got; (got = readSync(diskFd, chunk, 0, chunk.length, at)) > 0; at += got)
    hash.update(chunk.subarray(0, got));
  return new Uint8Array(hash.digest());
}
const BASE = programs ? diskSha256() : new Uint8Array(32).fill(0x5a);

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
function withKeyByte(moduleBytes, offset) {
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
      differ(`${where}: ${other.name} ${field} ${other[field]}, ${reference.name} ${reference[field]}`);
}

// One exit (design 11): t1 retires one block and t0 runs to t1's step
// count, where the state digests must agree. When t1 stops, t0 instead
// runs with the budget the retire had, so it also attempts the instruction
// that stopped, and the stop records, step counts and state digests must
// agree. Returns that terminal stop's status, or null when the run goes on.
function exitAgrees(where, t0, t1) {
  const status = t1.core.lm_t1_retire();
  if (STATUS[status] !== "BUDGET") {
    const reached = t0.core.lm_run(RETIRE_BUDGET, 0n);
    agree(`${where}: the terminal stop`, { name: t0.name, ...view(t0, reached) }, { name: t1.name, ...view(t1, status) });
    return status;
  }
  const steps = t1.core.lm_steps();
  let reached = 4; // BUDGET
  while (STATUS[reached] === "BUDGET" && t0.core.lm_steps() < steps)
    reached = t0.core.lm_run(steps - t0.core.lm_steps(), 0n);
  if (STATUS[reached] !== "BUDGET") differ(`${where}: t0 stopped ${STATUS[reached]}, t1 ran on`);
  if (t0.core.lm_steps() !== steps) differ(`${where}: t0 at step ${t0.core.lm_steps()}, t1 at ${steps}`);
  if (stateDigest(t0) !== stateDigest(t1)) differ(`${where}, step ${steps}: the state digests differ`);
  return null;
}

// Each generated microprogram, with each of its two modules.
function runPrograms() {
  const lines = readFileSync(`${programsDir}/MANIFEST`, "ascii").trim().split("\n");
  for (const [name, t0Steps, steps, status, cause, upc] of lines.map((line) => line.split(" "))) {
    const image = readFileSync(`${programsDir}/${name}.lmstate`);
    for (const suffix of ["", "-calls"]) {
      const t0 = machine(`${name} t0`);
      const t1 = machine(`${name}${suffix} t1`);
      for (const m of [t0, t1])
        if (!m.core.lm_load_state(place(m.core, image), image.length) || !m.core.lm_set_interactive())
          fail(`${m.name}: ${readCString(m.core.memory, m.core.lm_error() >>> 0)}`);
      const refused = load(t1.core, new Uint8Array(readFileSync(`${programsDir}/${name}${suffix}.wasm`)));
      if (refused !== null) fail(`${t1.name}: the module was refused at ${refused}`);
      let exits = 0, stopped;
      while ((stopped = exitAgrees(`${t1.name} exit ${exits}`, t0, t1)) === null)
        if (++exits > PROGRAM_EXITS) fail(`${t1.name}: no terminal stop in ${PROGRAM_EXITS} exits`);
      // t0 and t1 agreed on the whole stop (view); it must also be the one the program states.
      const ended = { steps: t1.core.lm_steps(), status: STATUS[stopped], cause: t1.core.lm_stop_cause(),
                      upc: t1.core.lm_stop_upc() };
      const stated = { steps: BigInt(steps), status: STATUS[Number(status)], cause: Number(cause), upc: Number(upc) };
      for (const field of Object.keys(stated))
        if (ended[field] !== stated[field]) fail(`${t1.name}: ${field} ${ended[field]} at the stop, ${stated[field]} stated`);
      const expected = stated.steps - BigInt(t0Steps);
      if (t1.core.lm_t1_compiled_steps() !== expected)
        differ(`${t1.name}: ${t1.core.lm_t1_compiled_steps()} of ${t1.core.lm_steps()} steps retired in blocks, ` +
             `${expected} expected`);
      console.log(`t1: ${t1.name}: equal to T0's at ${exits + 1} exits; ${expected} steps retired in blocks`);
    }
  }
  closeSync(diskFd);
}

if (programs) {
  runPrograms();
  process.exit(0);
}
const moduleBytes = new Uint8Array(readFileSync(modulePath));

const t0 = machine("t0");
const t1 = machine("t1");
const digest = machine("digest");
const abi = machine("abi");

let refused = load(t1.core, moduleBytes);
if (refused !== null) fail(`the module was refused at ${refused}`);
refused = load(digest.core, withKeyByte(moduleBytes, HALF));
if (refused !== null) fail(`the module with another digest was refused at ${refused}; the claim must be granted`);
const before = slots(abi.core);
refused = load(abi.core, withKeyByte(moduleBytes, 0));
if (refused !== "step 3: another ABI version") fail(`the module with another ABI version: ${refused ?? "offered"}`);
if (!slots(abi.core).every((f, i) => f === before[i])) fail("the refused module wrote a slot");
const inForce = slots(t1.core);
refused = load(t1.core, withKeyByte(moduleBytes, HALF));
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

// Every exit of the next blocks; a terminal stop ends them.
let exits = 0;
while (exits < EXITS && !exitAgrees(`exit ${exits}`, t0, t1)) exits++;

closeSync(diskFd);
const share = Number((compiled * 10000n) / STEPS) / 100;
console.log(`t1: ${STEPS} steps equal to T0's at ${CHECKPOINTS} checkpoints and ${exits} exits; ` +
            `${compiled} retired in blocks (${share}%); the mismatched keys retired none`);
