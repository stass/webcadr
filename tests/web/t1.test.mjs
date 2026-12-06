// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// The worker's loading of T1's module (web/t1.ts;
// docs/design-ucode-compiler.md 7) over a scripted core: the page's tier=0
// switch, the asset's digest check before anything compiles the module,
// the key's checks before the claim, and the claim before the offer.

import assert from "node:assert/strict";
import { createHash } from "node:crypto";
import { test } from "node:test";
import { ASSETS } from "../../web/asset-manifest.ts";
import { wantsT1 } from "../../web/page.ts";
import { offerT1, T1_KEY_SECTION, T1Error } from "../../web/t1.ts";

const BASE = "https://page.test/webcadr/";
const ABI = new Uint8Array(32).fill(0xab);
const DIGEST = new Uint8Array(32).map((_, i) => i);
const ABI_AT = 64;
const ERROR_AT = 128;

const leb = (n) => (n < 0x80 ? [n] : [(n & 0x7f) | 0x80, ...leb(n >>> 7)]);

/* A Wasm module holding nothing but the given custom sections, each [name, payload]. */
function moduleWith(...sections) {
  const bytes = [0x00, 0x61, 0x73, 0x6d, 0x01, 0x00, 0x00, 0x00];
  for (const [name, payload] of sections) {
    const content = [...leb(name.length), ...Buffer.from(name, "latin1"), ...payload];
    bytes.push(0x00, ...leb(content.length), ...content);
  }
  return new Uint8Array(bytes);
}

const keyed = (abi = ABI, digest = DIGEST) => moduleWith([T1_KEY_SECTION, [...abi, ...digest]]);

/* The manifest's entry for bytes, at the real entry's path. */
const assetOf = (bytes) => ({ ...ASSETS.t1, size: bytes.length,
  sha256: createHash("sha256").update(bytes).digest("hex") });

/* A host that serves served at every URL and records each fetch. */
function host(served) {
  const fetched = [];
  return { fetched, manifest: ASSETS, cache: undefined, base: BASE, notice: () => undefined,
    fetch: async (url) => {
      fetched.push(url);
      return new Response(served);
    } };
}

/* A core that grants the claim when claims, and records the calls a loading makes. */
function scriptedCore({ claims = true } = {}) {
  const memory = new WebAssembly.Memory({ initial: 1 });
  new Uint8Array(memory.buffer).set(ABI, ABI_AT);
  new Uint8Array(memory.buffer).set(Buffer.from("refused\0", "latin1"), ERROR_AT);
  let next = 1024;
  const calls = [];
  return { calls, memory, __indirect_function_table: new WebAssembly.Table({ initial: 1, element: "anyfunc" }),
    lm_alloc: (size) => (next += size) - size,
    lm_error: () => ERROR_AT,
    lm_t1_abi: () => ABI_AT,
    lm_t1_claim: (at) => {
      calls.push(["claim", [...new Uint8Array(memory.buffer, at, 32)]]);
      return claims ? 1 : 0;
    },
    lm_t1_offer: () => {
      calls.push(["offer"]);
      return 1;
    } };
}

async function refusedAt(step, promise) {
  await assert.rejects(promise, (error) => error instanceof T1Error && error.step === step &&
    /the machine runs the emulator alone/.test(error.message));
}

test("a page's URL lets the worker offer T1's module unless it carries tier=0", () => {
  assert.equal(wantsT1(""), true);
  assert.equal(wantsT1("?test-hook"), true);
  assert.equal(wantsT1("?tier=1"), true);
  assert.equal(wantsT1("?tier=0"), false);
  assert.equal(wantsT1("?test-hook&tier=0"), false);
});

test("the manifest's module is served under assets/ with the release's notice, licence and source", () => {
  assert.equal(ASSETS.t1.path, `assets/${ASSETS.t1.file}`);
  assert.match(ASSETS.t1.sha256, /^[0-9a-f]{64}$/);
  assert.equal(ASSETS.t1.license, "AGPL-3.0-or-later");
  assert.equal(ASSETS.t1.source, ASSETS.disk.source);
  assert.match(ASSETS.t1.notice, /corresponding source .* src\/aot, .* tools\/lm, .* t1-module recipe\) at the commit that built it/);
});

test("a module whose bytes are not the manifest's digest is never compiled, claimed or offered", async () => {
  const core = scriptedCore();
  const bytes = keyed();
  const asset = { ...assetOf(bytes), sha256: "0".repeat(64) };
  const h = host(bytes);
  await refusedAt("fetch", offerT1(core, asset, h));
  assert.deepEqual(h.fetched, [new URL(ASSETS.t1.path, BASE).href]);
  assert.deepEqual(core.calls, []);
});

test("a module longer than the manifest's size is refused at the fetch", async () => {
  const core = scriptedCore();
  const bytes = keyed();
  await refusedAt("fetch", offerT1(core, { ...assetOf(bytes), size: bytes.length - 1 }, host(bytes)));
  assert.deepEqual(core.calls, []);
});

test("bytes that are not a Wasm module are refused at the compile, before the claim", async () => {
  const core = scriptedCore();
  const bytes = new Uint8Array([1, 2, 3, 4]);
  await refusedAt("compile", offerT1(core, assetOf(bytes), host(bytes)));
  assert.deepEqual(core.calls, []);
});

test("a module without exactly one 64-byte key section, or for another ABI version, is never claimed", async () => {
  for (const bytes of [moduleWith(), moduleWith([T1_KEY_SECTION, [...ABI]]),
    moduleWith([T1_KEY_SECTION, [...ABI, ...DIGEST]], [T1_KEY_SECTION, [...ABI, ...DIGEST]]),
    keyed(new Uint8Array(32).fill(0xac))]) {
    const core = scriptedCore();
    await refusedAt("key", offerT1(core, assetOf(bytes), host(bytes)));
    assert.deepEqual(core.calls, []);
  }
});

test("a refused claim is told with the core's reason and the module is never offered", async () => {
  const core = scriptedCore({ claims: false });
  const bytes = keyed();
  await assert.rejects(offerT1(core, assetOf(bytes), host(bytes)), /claim: refused/);
  assert.deepEqual(core.calls, [["claim", [...DIGEST]]]);
});

test("a module whose instantiation throws is claimed but never offered", async () => {
  const core = scriptedCore();
  /* The key, then an import of env.missing, a function the loader does not give. */
  const key = keyed();
  const imports = [0x02, 0x0f, 0x01, 0x03, ...Buffer.from("env"), 0x07, ...Buffer.from("missing"), 0x00, 0x00];
  const types = [0x01, 0x04, 0x01, 0x60, 0x00, 0x00];
  const bytes = new Uint8Array([...key.subarray(0, 8), ...types, ...imports, ...key.subarray(8)]);
  await refusedAt("instantiate", offerT1(core, assetOf(bytes), host(bytes)));
  assert.deepEqual(core.calls, [["claim", [...DIGEST]]]);
});

test("a checked module is claimed with its key's digest, instantiated, then offered", async () => {
  const core = scriptedCore();
  const bytes = keyed();
  await offerT1(core, assetOf(bytes), host(bytes));
  assert.deepEqual(core.calls, [["claim", [...DIGEST]], ["offer"]]);
});
