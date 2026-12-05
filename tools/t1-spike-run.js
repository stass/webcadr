// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// The H16 spike's timing harness (engine 4.5, 11.3), one plain script for
// three shells: node (V8), js (SpiderMonkey) and jsc (JavaScriptCore).
//
//   node tools/t1-spike-run.js CORE T1 BUDGET CALLS
//   js tools/t1-spike-run.js CORE T1 BUDGET CALLS
//   jsc tools/t1-spike-run.js -- CORE T1 BUDGET CALLS
//
// CORE and T1 are the modules tools/t1-spike writes. The harness compiles
// T1 asynchronously as a worker would, instantiates it over the core's
// memory and table, then calls the core's dispatcher, run(BUDGET), CALLS
// times, timing each call.
// It prints one JSON line: the compile and instantiate times, the first
// call's time (cold: any lazy or baseline compile it triggers included),
// the median of the last half of the calls (warm), the instructions each
// call executed, and a checksum of the state the calls left, which every
// engine must agree on. Times are milliseconds.

"use strict";

const shell = typeof process !== "undefined" ? "node" : typeof scriptArgs !== "undefined" ? "spidermonkey" : "jsc";
const args = shell === "node" ? process.argv.slice(2) : shell === "spidermonkey" ? scriptArgs : arguments;
const out = typeof print === "function" ? print : console.log;
const now = typeof performance !== "undefined" && performance.now ? () => performance.now()
  : () => preciseTime() * 1000;

function readBytes(path) {
  if (shell === "node")
    return new Uint8Array(require("fs").readFileSync(path));
  if (shell === "spidermonkey")
    return os.file.readFile(path, "binary");
  return new Uint8Array(read(path, "binary"));
}

function median(values) {
  const sorted = [...values].sort((a, b) => a - b);
  return sorted[Math.floor(sorted.length / 2)];
}

function fail(message) {
  out(JSON.stringify({ shell, error: message }));
  if (shell === "node")
    process.exitCode = 1;
  else
    quit(1);
}

// A positive count; run() takes and returns an i32, so a budget stays
// below 2**30 to leave room for a block's overrun.
function count(text) {
  const n = Number(text);
  if (!Number.isSafeInteger(n) || n < 1 || n >= 2 ** 30)
    throw new Error(`not a positive count: ${text}`);
  return n;
}

async function main() {
  if (args.length !== 4)
    throw new Error("usage: t1-spike-run.js CORE T1 BUDGET CALLS");
  const [corePath, t1Path] = args;
  const budget = count(args[2]);
  const calls = count(args[3]);
  const core = new WebAssembly.Instance(new WebAssembly.Module(readBytes(corePath)), {}).exports;
  const bytes = readBytes(t1Path);

  let start = now();
  const module = await WebAssembly.compile(bytes);
  const compileMs = now() - start;
  start = now();
  await WebAssembly.instantiate(module, { core: { memory: core.memory, table: core.table } });
  const instantiateMs = now() - start;

  const times = [];
  let executed = 0;
  for (let i = 0; i < calls; i++) {
    start = now();
    executed += core.run(budget);
    times.push(now() - start);
  }
  const words = new Uint32Array(core.memory.buffer, 0x10000, 0x10000 / 4);
  const checksum = words.reduce((sum, word) => (Math.imul(sum, 31) + word) >>> 0, 0);
  const warm = median(times.slice(Math.floor(calls / 2)));
  out(JSON.stringify({
    shell, bytes: bytes.length, compileMs, instantiateMs, firstMs: times[0], warmMs: warm,
    executedPerCall: executed / calls, warmMInstrPerS: executed / calls / warm / 1000, checksum,
  }));
}

// Node exits with an eager compile still pending (--no-wasm-lazy-compilation)
// unless something holds its event loop, so a timer does until main settles.
const hold = shell === "node" ? setInterval(() => {}, 1000) : null;
main().catch((error) => fail(String(error))).finally(() => hold && clearInterval(hold));
