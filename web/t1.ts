// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// T1's module in the worker (docs/design-ucode-compiler.md 7): the
// microload compiled to Wasm when the page is built, which the worker
// loads beside a machine already running T0 and offers to its core.
// offerT1 takes the steps of section 7 in order; any failure leaves the
// tier as it was and is thrown as a T1Error naming the step, which the
// worker posts as a notice. The core is T0 until a module is offered, so
// a page that offers none (tier=0, web/page.ts wantsT1) runs T0 for its life.

import { type Asset, type AssetHost, loadAsset } from "./assets.ts";
import { type CoreExports, place, readCString } from "./core.ts";

/* The module's key: the core's code ABI version, then the control store's digest (6.1, 6.2). */
export const T1_KEY_SECTION = "lm.t1.key";
const KEY_HALF = 32;

/* The core's exports the loading uses. */
export type T1Core = Pick<CoreExports, "memory" | "lm_alloc" | "lm_error" | "__indirect_function_table" |
  "lm_t1_abi" | "lm_t1_claim" | "lm_t1_offer">;

/* A step of section 7 that failed, and why; the tier is as it was before the load. */
export class T1Error extends Error {
  readonly step: string;

  constructor(step: string, reason: string) {
    super(`the compiled microcode is not used (${step}: ${reason}); the machine runs the emulator alone`);
    this.step = step;
  }
}

/*
 * Section 7's steps: fetch the asset, checked against the manifest's size
 * and SHA-256 (web/assets.ts loadAsset); compile it; read its key; claim
 * the key's digest; instantiate it with the core's memory and table;
 * offer it. Steps 3 to 6 run in one task, between two slices.
 */
export async function offerT1(core: T1Core, asset: Asset, host: AssetHost): Promise<void> {
  const bytes = await step("fetch", () => loadAsset(asset, host));
  const module = await step("compile", () => WebAssembly.compile(bytes));
  const key = syncStep("key", () => {
    const keys = WebAssembly.Module.customSections(module, T1_KEY_SECTION);
    if (keys.length !== 1 || keys[0].byteLength !== 2 * KEY_HALF)
      throw new Error(`not exactly one ${T1_KEY_SECTION} section of ${2 * KEY_HALF} bytes`);
    const found = new Uint8Array(keys[0]);
    const abi = new Uint8Array(core.memory.buffer, core.lm_t1_abi() >>> 0, KEY_HALF);
    if (!found.subarray(0, KEY_HALF).every((byte, i) => byte === abi[i]))
      throw new Error("the module is for another code ABI version");
    return found;
  });
  syncStep("claim", () => {
    if (!core.lm_t1_claim(place(core, key.subarray(KEY_HALF)))) throw new Error(coreReason(core));
  });
  syncStep("instantiate", () =>
    new WebAssembly.Instance(module, { env: { memory: core.memory, table: core.__indirect_function_table } }));
  syncStep("offer", () => {
    if (!core.lm_t1_offer()) throw new Error(coreReason(core));
  });
}

/* What run returns, or its failure as a T1Error naming the step. */
async function step<T>(name: string, run: () => Promise<T>): Promise<T> {
  try {
    return await run();
  } catch (error) {
    throw new T1Error(name, error instanceof Error ? error.message : String(error));
  }
}

function syncStep<T>(name: string, run: () => T): T {
  try {
    return run();
  } catch (error) {
    throw new T1Error(name, error instanceof Error ? error.message : String(error));
  }
}

const coreReason = (core: T1Core) => readCString(core.memory, core.lm_error() >>> 0);
