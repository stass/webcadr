// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// Instantiates the Wasm core, runs its self-test and reads its version line
// out of the exported memory; then checks that lm_create refuses what it
// must, with a reason: a PROM image that is not the profile's, a disk with
// no label (unreadable, or all zero), a buffer outside the memory, and
// a second machine in one instance. The disk is served by a lm_host.disk_read
// over zero blocks, or one that always fails. Exits non-zero on failure.
//
//   node tests/wasm/selftest.mjs build/wasm/lm-core.wasm [PROM]

import { readFileSync } from "node:fs";

const BLOCK_BYTES = 1024;

function fail(message) {
  console.error(`wasm selftest: ${message}`);
  process.exit(1);
}

function readCString(memory, address) {
  const bytes = new Uint8Array(memory.buffer);
  const end = bytes.indexOf(0, address);
  if (address >= bytes.length || end < 0) fail(`no string at ${address}`);
  return new TextDecoder("ascii").decode(bytes.subarray(address, end));
}

const [path, promPath] = process.argv.slice(2);
if (path === undefined) fail("usage: node tests/wasm/selftest.mjs MODULE [PROM]");
const module = new WebAssembly.Module(readFileSync(path));

// A new instance whose disk reads zero blocks, or fails when `broken`.
function instantiate(broken = false) {
  let core;
  const diskRead = (block, count, dst) => {
    if (broken) return 1;
    new Uint8Array(core.memory.buffer, dst >>> 0, (count >>> 0) * BLOCK_BYTES).fill(0);
    return 0;
  };
  core = new WebAssembly.Instance(module, { lm_host: { disk_read: diskRead, time_of_day: () => 0n } }).exports;
  return core;
}

function place(core, bytes) {
  const address = core.lm_alloc(bytes.length) >>> 0;
  if (address === 0) fail("lm_alloc refused a small buffer");
  new Uint8Array(core.memory.buffer, address, bytes.length).set(bytes);
  return address;
}

// lm_create must refuse, giving a reason that matches `reason`.
function refuses(core, args, reason) {
  if (core.lm_create(...args)) fail(`lm_create accepted ${reason}`);
  const text = readCString(core.memory, core.lm_error() >>> 0);
  if (!reason.test(text)) fail(`lm_create's reason ${JSON.stringify(text)} does not match ${reason}`);
  if (core.lm_run(1n, 0n) !== -1) fail("lm_run ran a refused machine");
  if (core.lm_save_state() !== 0) fail("lm_save_state saved a refused machine");
  // The interactive host's exports (web/core.ts) refuse too, changing nothing.
  if (core.lm_set_interactive()) fail("lm_set_interactive accepted a refused machine");
  if (core.lm_advance_time(1n) || core.lm_mouse(1, 0, 0)) fail("a refused machine took the host's time or a mouse event");
  if (core.lm_offer_key(1) !== -1) fail("a refused machine took a key");
  if (core.lm_peer_attach(0, 0, 0) || core.lm_pack_next_fetch() !== 0 || core.lm_pack_fetched(0) !== -1 ||
      core.lm_pack_fetch_failed(0)) fail("a refused machine attached a peer or handed out a fetch");
  if (core.lm_framebuffer() !== 0 || core.lm_framebuffer_words() !== 0) fail("a refused machine has a framebuffer");
}

const core = instantiate();
const status = core.lm_selftest();
if (status !== 0) fail(`lm_selftest returned ${status}`);
const line = readCString(core.memory, core.lm_version() >>> 0);
if (!line.startsWith("lm ")) fail(`unexpected version line ${JSON.stringify(line)}`);

const junk = place(core, new Uint8Array(16).fill(1));
refuses(core, [junk, 16, 1000, 0, 0, 1000, 0n], /PROM image/);
refuses(core, [junk, 16, 1000, 0, 0, 1000, 0n], /one machine/);
const outside = core.memory.buffer.byteLength - 8;
refuses(instantiate(), [outside, 16, 1000, 0, 0, 1000, 0n], /outside the memory/);

if (promPath !== undefined) {
  const prom = readFileSync(promPath);
  const placed = (c) => [place(c, prom), prom.length];
  let c = instantiate();
  refuses(c, [...placed(c), 1000, 0, 0, 1000, 0n], /label is refused/);
  c = instantiate(true);
  refuses(c, [...placed(c), 1000, 0, 0, 1000, 0n], /label is refused/);
}
console.log(`wasm selftest: ok (${line})`);
