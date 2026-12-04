// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// lm boot on the Wasm core under Node (plan.md S3.7, gate G2w): powers on
// the machine of src/host/wasm.c from a PROM image and a disk image,
// replays an event log in deterministic time, saves state images at
// boundaries and at the stop, and dumps the screen, as `lm boot` does with
// the same options, so the two runs' files can be compared byte for byte.
// It prints lm boot's lines in lm boot's order: the stop, with its cause
// number and address only (not lm boot's access detail), the counts, the
// record digest at each image saved on the way and at the stop; and the
// run's speed on stderr. The module, the PROM, the event log and the disk
// must be regular files, the first three of bounded size (the PROM and
// the log no larger than the core accepts).
//
//   node tools/wasm-boot.mjs [--steps N] [--boundaries B] [--events LOG]
//       [--save-state-at B:OUT ...] [--save-state OUT] [--screen OUT]
//       [--overlay-blocks N] MODULE PROM DISK
//
// The disk image stays on disk: the core reads its blocks through the
// lm_host.disk_read import, which reads them from the file. The overlay
// holds every block of the disk unless --overlay-blocks bounds it; a run
// that fills it stops FAULT. An output file is created, never replaced.
// No npm dependencies.

import { closeSync, constants, fstatSync, lstatSync, openSync, readSync, writeFileSync } from "node:fs";

const BLOCK_BYTES = 1024;
// The core's limits (include/lm/cadr.h LM_CADR_PROM_IMAGE_BYTES,
// include/lm/events.h LM_EVENTS_MAX_BYTES), checked here before a read.
const PROM_BYTES = 20480;
const EVENTS_MAX_BYTES = 64 * 1024 * 1024;
// The core module, ample for T0's: a bound that keeps a wrong file from being read whole.
const MODULE_MAX_BYTES = 64 * 1024 * 1024;
const STATUS = ["OK", "UNIMPLEMENTED", "HALT", "FAULT", "BUDGET", "BOUNDARY"];
const BUDGET = 4;
const BOUNDARY = 5;
const UINT64_MAX = (1n << 64n) - 1n;
// Non-blocking, so a FIFO is refused as not a regular file rather than waited on.
const OPEN_INPUT = constants.O_RDONLY | constants.O_NONBLOCK;
const USAGE =
  "usage: node tools/wasm-boot.mjs [--steps N] [--boundaries B] [--events LOG] " +
  "[--save-state-at B:OUT ...] [--save-state OUT] [--screen OUT] [--overlay-blocks N] MODULE PROM DISK";

function die(message, code = 2) {
  console.error(`wasm-boot: ${message}`);
  process.exit(code);
}

// A positive decimal count, as a BigInt.
function count(text, name) {
  if (!/^[1-9][0-9]*$/.test(text ?? "") || BigInt(text) > UINT64_MAX) die(`${name} takes a positive count`);
  return BigInt(text);
}

function parseOptions(argv) {
  const o = { steps: 0n, boundaries: 0n, saves: [], overlay: 0 };
  let i = 0;
  for (; i < argv.length && argv[i].startsWith("--"); i += 2) {
    const [name, value] = [argv[i], argv[i + 1]];
    if (value === undefined) die(USAGE);
    switch (name) {
      case "--steps": o.steps = count(value, name); break;
      case "--boundaries": o.boundaries = count(value, name); break;
      case "--events": o.events = value; break;
      case "--save-state": o.save = value; break;
      case "--screen": o.screen = value; break;
      case "--overlay-blocks": {
        const blocks = count(value, name);
        if (blocks > 0xffffffffn) die("--overlay-blocks takes at most 4294967295");
        o.overlay = Number(blocks);
        break;
      }
      case "--save-state-at": {
        const m = /^([1-9][0-9]*):(.+)$/.exec(value);
        if (m === null) die("--save-state-at takes B:OUT");
        const boundary = count(m[1], name);
        if (o.saves.length > 0 && boundary <= o.saves.at(-1).boundary) die("--save-state-at boundaries increase");
        o.saves.push({ boundary, path: m[2] });
        break;
      }
      default: die(USAGE);
    }
  }
  if (argv.length - i !== 3 || (o.steps === 0n && o.boundaries === 0n)) die(USAGE);
  if (o.saves.length > 0 && o.boundaries !== 0n && o.saves.at(-1).boundary >= o.boundaries)
    die("--save-state-at boundaries lie before --boundaries");
  [o.module, o.prom, o.disk] = argv.slice(i);
  const outputs = [o.save, o.screen, ...o.saves.map((s) => s.path)].filter((p) => p !== undefined);
  // As lm boot, refused now rather than at its boundary; lstat, so a dangling link counts too.
  for (const path of outputs) {
    let found;
    try {
      found = lstatSync(path, { throwIfNoEntry: false }) !== undefined;
    } catch (error) {
      die(`${path}: ${error.message}`);
    }
    if (found) die(`${path}: exists`);
  }
  if (new Set(outputs).size !== outputs.length) die("an output file is named twice");
  return o;
}

// The disk image, read-only, and the import that serves its blocks into the core's memory.
function openDisk(path, memory) {
  const fd = openSync(path, OPEN_INPUT);
  const stat = fstatSync(fd);
  if (!stat.isFile()) die(`${path}: not a regular file`);
  const size = stat.size;
  if (size % BLOCK_BYTES !== 0) die(`${path}: not a whole number of ${BLOCK_BYTES}-byte blocks`);
  const blocks = size / BLOCK_BYTES;
  if (blocks > 0xffffffff) die(`${path}: too large`);
  // The import's contract (src/host/wasm.c): 0 when every block is read, else 1; it never throws.
  const read = (block, n, dst) => {
    [block, n, dst] = [block >>> 0, n >>> 0, dst >>> 0];
    const length = n * BLOCK_BYTES;
    if (n === 0 || block + n > blocks || dst + length > memory().buffer.byteLength) return 1;
    const view = new Uint8Array(memory().buffer, dst, length);
    try {
      for (let done = 0; done < length; ) {
        const got = readSync(fd, view, done, length - done, block * BLOCK_BYTES + done);
        if (got <= 0) return 1;
        done += got;
      }
    } catch {
      return 1;
    }
    return 0;
  };
  return { fd, blocks, read };
}

// The whole of a regular file of at most `limit` bytes, refused by its
// size before anything is read; a file that grows meanwhile is read to
// the size it had.
function readBounded(path, limit, what) {
  let fd;
  try {
    fd = openSync(path, OPEN_INPUT);
    const stat = fstatSync(fd);
    if (!stat.isFile()) die(`${path}: not a regular file`);
    if (stat.size > limit) die(`${path}: ${what} is larger than ${limit} bytes`);
    const bytes = new Uint8Array(stat.size);
    let done = 0;
    while (done < bytes.length) {
      const got = readSync(fd, bytes, done, bytes.length - done, done);
      if (got <= 0) break;
      done += got;
    }
    return bytes.subarray(0, done);
  } catch (error) {
    die(`${path}: ${error.message}`);
  } finally {
    if (fd !== undefined) closeSync(fd);
  }
}

function readCString(memory, address) {
  const bytes = new Uint8Array(memory.buffer);
  const end = bytes.indexOf(0, address);
  return new TextDecoder("ascii").decode(bytes.subarray(address, end < 0 ? address : end));
}

// Copies bytes into a buffer the core allocates; returns its address.
function place(core, bytes) {
  const address = core.lm_alloc(bytes.length) >>> 0;
  if (address === 0 && bytes.length > 0) die("out of Wasm memory");
  new Uint8Array(core.memory.buffer, address, bytes.length).set(bytes);
  return address;
}

function write(path, core, address, size) {
  // A copy, since the core's buffer is its memory, which a later grow detaches.
  const bytes = new Uint8Array(core.memory.buffer, address, size).slice();
  try {
    writeFileSync(path, bytes, { flag: "wx", mode: 0o600 });
  } catch (error) {
    die(`cannot write ${path}: ${error.message}`);
  }
}

function saveState(core, path) {
  const address = core.lm_save_state() >>> 0;
  if (address === 0) die(readCString(core.memory, core.lm_error() >>> 0));
  write(path, core, address, core.lm_saved_size() >>> 0);
}

const o = parseOptions(process.argv.slice(2));
let core;
const disk = openDisk(o.disk, () => core.memory);
const { instance } = await WebAssembly.instantiate(readBounded(o.module, MODULE_MAX_BYTES, "the module"), {
  lm_host: { disk_read: disk.read },
});
core = instance.exports;

const prom = readBounded(o.prom, PROM_BYTES, "the PROM image");
const log = o.events !== undefined ? readBounded(o.events, EVENTS_MAX_BYTES, "the event log") : new Uint8Array(0);
const overlay = o.overlay !== 0 ? o.overlay : disk.blocks;
if (!core.lm_create(place(core, prom), prom.length, disk.blocks, place(core, log), log.length, overlay))
  die(readCString(core.memory, core.lm_error() >>> 0));

// As lm boot: a run to each image's boundary saves it there, or misses it
// once a run has ended (BUDGET or a stop); then the run goes on to its own
// stop unless it stands there already.
const started = process.hrtime.bigint();
let left = o.steps !== 0n ? o.steps : UINT64_MAX;
let status = BUDGET;
let atBoundary = false;
let ended = false;
let missed = 0;
const run = (boundary) => {
  const before = core.lm_steps();
  status = core.lm_run(left, boundary);
  left -= core.lm_steps() - before;
  atBoundary = status === BOUNDARY;
  ended = !atBoundary;
};
// The record digest of the run so far, as lm boot prints it; an i64 export
// reaches JavaScript signed.
const digest = () => {
  const value = BigInt.asUintN(64, core.lm_digest()).toString(16).padStart(16, "0");
  return `digest ${value} records ${core.lm_digest_records()}`;
};
// The digest at each image written, printed after the stop as lm boot does.
const written = [];
const standsAt = (boundary) => atBoundary && core.lm_icount() + 1n >= boundary;
for (const at of o.saves) {
  if (!ended && !standsAt(at.boundary)) run(at.boundary);
  if (!atBoundary || core.lm_icount() + 1n !== at.boundary) {
    missed++;
    console.error(`wasm-boot: the run did not stand at boundary ${at.boundary}: ${at.path} not written`);
  } else {
    written.push(`boundary ${at.boundary} ${digest()}`);
    saveState(core, at.path);
  }
}
if (!ended && !(o.boundaries !== 0n && standsAt(o.boundaries))) run(o.boundaries);
const seconds = Number(process.hrtime.bigint() - started) / 1e9;

const name = STATUS[status] ?? `status ${status}`;
console.log(`stop ${name}: cause ${core.lm_stop_cause()} upc ${core.lm_stop_upc().toString(8)}`);
console.log(`steps ${core.lm_steps()}\nicount ${core.lm_icount()}\nvtime ${core.lm_vtime()}`);
console.log(`events ${core.lm_events_delivered()}\ntv mode ${core.lm_tv_mode().toString(8)}`);
for (const line of written) console.log(line);
console.log(digest());
const steps = core.lm_steps();
console.error(`wasm-boot: ${steps} steps in ${seconds.toFixed(1)} s, ${(Number(steps) / seconds / 1e6).toFixed(2)} M steps/s`);
if (o.screen !== undefined) {
  const address = core.lm_screen() >>> 0;
  if (address === 0) die(readCString(core.memory, core.lm_error() >>> 0));
  write(o.screen, core, address, core.lm_screen_size() >>> 0);
}
if (o.save !== undefined) saveState(core, o.save);
closeSync(disk.fd);
process.exit(missed > 0 || (status !== BUDGET && status !== BOUNDARY) ? 1 : 0);
