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
//       [--rows-screen OUT] [--overlay-blocks N] MODULE PROM DISK
//
// --rows-screen (plan.md S5.2) writes the screen as the page builds it:
// the run goes in chunks of the browser run loop's size, after each the
// worker's display (web/display.ts) notes the TV memory and posts its
// changed rows when the page holds no frame unacknowledged, and the page
// (web/protocol.ts checkFrame, web/screen.ts) checks and applies each
// frame, received through a structured clone, and acknowledges it a chunk
// later, so some chunks find the credit out. At the stop the last rows are
// posted, and the page's pixels are written as a PBM in --screen's form.
//
// The disk image stays on disk: the core reads its blocks through the
// lm_host.disk_read import, which reads them from the file. The overlay
// holds every block of the disk unless --overlay-blocks bounds it; a run
// that fills it stops FAULT. An output file is created, never replaced.
// No npm dependencies.

import { closeSync, constants, fstatSync, lstatSync, openSync, readSync, writeFileSync } from "node:fs";
// The pieces every host of the core shares with the browser worker.
import { BLOCK_BYTES, CoreError, diskReader, place as placeIn, readCString } from "../web/core.ts";
import { ScreenRows } from "../web/display.ts";
import { DEFAULT_OPTIONS } from "../web/machine.ts";
import { checkFrame, SCREEN_HEIGHT, SCREEN_WIDTH } from "../web/protocol.ts";
import { BLACK, Screen, WHITE } from "../web/screen.ts";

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
  "[--save-state-at B:OUT ...] [--save-state OUT] [--screen OUT] [--rows-screen OUT] [--overlay-blocks N] " +
  "MODULE PROM DISK";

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
      case "--rows-screen": o.rowsScreen = value; break;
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
  const outputs = [o.save, o.screen, o.rowsScreen, ...o.saves.map((s) => s.path)].filter((p) => p !== undefined);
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
  const read = diskReader(blocks, memory, (view, offset) => {
    for (let done = 0; done < view.length; ) {
      const got = readSync(fd, view, done, view.length - done, offset + done);
      if (got <= 0) return false;
      done += got;
    }
    return true;
  });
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

// Copies bytes into a buffer the core allocates; returns its address.
function place(core, bytes) {
  try {
    return placeIn(core, bytes);
  } catch (error) {
    if (error instanceof CoreError) die(error.message);
    throw error;
  }
}

function write(path, core, address, size) {
  // A copy, since the core's buffer is its memory, which a later grow detaches.
  writeNew(path, new Uint8Array(core.memory.buffer, address, size).slice());
}

// The display of --rows-screen: the worker's rows and the page's screen,
// each frame crossing between them as a structured clone, as postMessage
// carries it. chunk() follows every chunk; finish() posts the last rows
// and returns the page's pixels as a PBM.
function pageDisplay(core) {
  const rows = new ScreenRows();
  const screen = new Screen();
  let chunks = 0;
  let unshown = 0; // the frame the page has applied and not acknowledged; 0 for none
  const note = () => rows.note(new Uint32Array(core.memory.buffer, core.lm_framebuffer() >>> 0,
    core.lm_framebuffer_words() >>> 0), core.lm_tv_mode() >>> 0);
  const acknowledge = () => {
    if (unshown !== 0 && !rows.acknowledge(unshown)) die(`--rows-screen: frame ${unshown} was refused`, 1);
    unshown = 0;
  };
  const post = () => {
    const frame = rows.take();
    if (frame === null) return;
    const sent = structuredClone(frame, { transfer: [frame.rows.buffer, frame.words.buffer] });
    const checked = checkFrame(sent, screen.next);
    if (!checked.ok) die(`--rows-screen: ${checked.reason}`, 1);
    screen.apply(checked.frame);
    unshown = checked.frame.serial;
  };
  return {
    // Every other chunk the page acknowledges; on the rest the credit is out.
    chunk() {
      note();
      if (++chunks % 2 === 0) acknowledge();
      post();
    },
    finish() {
      note();
      acknowledge();
      post();
      acknowledge();
      return pbmOf(screen);
    },
  };
}

// The page's pixels as lm_cadr_tv_pbm writes the memory: '1' for a 1 bit
// under the screen's polarity, a newline after pixel i whenever i is a
// positive multiple of 70, none after the last.
function pbmOf(screen) {
  const header = `P1\n${SCREEN_WIDTH} ${SCREEN_HEIGHT}\n`;
  const pixels = SCREEN_WIDTH * SCREEN_HEIGHT;
  const rgba = new Uint32Array(screen.pixels.buffer);
  const one = screen.blackOnWhiteShown ? BLACK : WHITE;
  const out = new Uint8Array(header.length + pixels + Math.floor((pixels - 1) / 70));
  let n = 0;
  for (const c of header) out[n++] = c.charCodeAt(0);
  for (let i = 0; i < pixels; i++) {
    out[n++] = rgba[i] === one ? 0x31 : 0x30;
    if (i !== 0 && i % 70 === 0) out[n++] = 0x0a;
  }
  return out;
}

function writeNew(path, bytes) {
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
if (!core.lm_create(place(core, prom), prom.length, disk.blocks, place(core, log), log.length, overlay, 0n))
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
const display = o.rowsScreen !== undefined ? pageDisplay(core) : undefined;
// lm_run of steps to boundary in the browser run loop's chunks, the display following each.
const runInChunks = (steps, boundary) => {
  const chunk = BigInt(DEFAULT_OPTIONS.chunkSteps);
  for (;;) {
    const before = core.lm_steps();
    const chunkStatus = core.lm_run(steps < chunk ? steps : chunk, boundary);
    steps -= core.lm_steps() - before;
    display.chunk();
    if (chunkStatus !== BUDGET || steps === 0n) return chunkStatus;
  }
};
const run = (boundary) => {
  const before = core.lm_steps();
  status = display !== undefined ? runInChunks(left, boundary) : core.lm_run(left, boundary);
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
if (display !== undefined) writeNew(o.rowsScreen, display.finish());
if (o.save !== undefined) saveState(core, o.save);
closeSync(disk.fd);
process.exit(missed > 0 || (status !== BUDGET && status !== BOUNDARY) ? 1 : 0);
