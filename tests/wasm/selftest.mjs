// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// Instantiates the Wasm core with no imports, runs its self-test and reads
// its version line out of the exported memory. Exits non-zero on failure.
//
//   node tests/wasm/selftest.mjs build/wasm/lm-core.wasm

import { readFileSync } from "node:fs";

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

const [path] = process.argv.slice(2);
if (path === undefined) fail("usage: node tests/wasm/selftest.mjs MODULE");

const { instance } = await WebAssembly.instantiate(readFileSync(path), {});
const { memory, lm_selftest, lm_version } = instance.exports;

const status = lm_selftest();
if (status !== 0) fail(`lm_selftest returned ${status}`);

const line = readCString(memory, lm_version() >>> 0);
if (!line.startsWith("lm ")) fail(`unexpected version line ${JSON.stringify(line)}`);
console.log(`wasm selftest: ok (${line})`);
