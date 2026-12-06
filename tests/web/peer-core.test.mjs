// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// The Chaosnet peer in the Wasm core (src/host/wasm.c lm_peer_attach;
// docs/chaosnet-peer.md 6.5, 11) through a fake host: the release disk
// and the Listener checkpoint, a time of day that counts its calls, and
// the release pack served by a Range server on 127.0.0.1 and fetched by
// web/pack.ts. The guest asks for the time (the peer's TIME answer takes
// the host's time of day) and loads one QFASL file from the lazy pack
// (peer-session.mjs): the file's entry is fetched once, with its
// read-ahead, and verified. The attach's refusals are checked first.
// Skipped without the release files web-release puts in WEB_BUILD.

import assert from "node:assert/strict";
import { existsSync, readFileSync } from "node:fs";
import { createServer } from "node:http";
import { join } from "node:path";
import { test } from "node:test";
import { gunzipSync } from "node:zlib";
import { ASSETS } from "../../web/asset-manifest.ts";
import { attachPeer, BLOCK_BYTES, CoreError, KeyOffer, loadState, NO_DOWNLOADS, place, readCString, Status, upload } from "../../web/core.ts";
import { openPackIndex, PackFetcher } from "../../web/pack.ts";
import { codeFile } from "./code-names.mjs";
import { LOADED, pieces } from "./peer-session.mjs";

const dir = process.env.WEB_BUILD ?? "build/web";
const files = [ASSETS.disk.path, ASSETS.checkpoint.path, ASSETS.pack.path].map((path) => join(dir, path));
const skip = files.every((file) => existsSync(file)) ? false : `no ${files.join(", ")}: run make web-release`;

/* A core over the release disk whose time of day is TIME_OF_DAY, counting its calls. */
const TIME_OF_DAY = 4_005_244_800n - 2_208_988_800n;
async function instance(disk) {
  let core;
  const clock = { calls: 0 };
  const read = (block, n, dst) => {
    new Uint8Array(core.memory.buffer, dst >>> 0, n * BLOCK_BYTES).set(disk.subarray(block * BLOCK_BYTES, (block + n) * BLOCK_BYTES));
    return 0;
  };
  const time = () => {
    clock.calls++;
    return TIME_OF_DAY;
  };
  ({ exports: core } = (await WebAssembly.instantiate(readFileSync(codeFile(dir, "lm-core.wasm")),
    { lm_host: { disk_read: read, time_of_day: time, ...NO_DOWNLOADS } })).instance);
  const prom = readFileSync(join(dir, ASSETS.prom.path));
  const blocks = disk.length / BLOCK_BYTES;
  assert.ok(core.lm_create(place(core, prom), prom.length, blocks, 0, 0, blocks, 0n), readCString(core.memory, core.lm_error() >>> 0));
  return { core, clock };
}

/* A static Range server for the pack, with an ETag, on 127.0.0.1. */
async function packServer(bytes) {
  const server = createServer((request, response) => {
    const [, a, b] = /^bytes=(\d+)-(\d+)$/.exec(request.headers.range ?? "") ?? [];
    if (a === undefined || Number(b) >= bytes.length) return response.writeHead(416).end();
    response.writeHead(206, { "content-range": `bytes ${a}-${b}/${bytes.length}`, etag: '"pack"' })
      .end(bytes.subarray(Number(a), Number(b) + 1));
  });
  await new Promise((done) => server.listen(0, "127.0.0.1", done));
  return { url: `http://127.0.0.1:${server.address().port}/pack`, close: () => new Promise((done) => server.close(done)) };
}

const error = (core) => readCString(core.memory, core.lm_error() >>> 0);

test("the peer attaches once, to an interactive machine, after any load, over a checked index", { skip }, async () => {
  const disk = gunzipSync(readFileSync(files[0]));
  const index = readFileSync(files[2]).subarray(0, ASSETS.pack.index.size);
  const deterministic = await instance(disk);
  assert.throws(() => attachPeer(deterministic.core, index, ASSETS.pack.size), (e) => e instanceof CoreError && /interactive time/.test(e.message));
  const { core } = await instance(disk);
  assert.ok(core.lm_set_interactive());
  const bad = Uint8Array.from(index);
  bad[0] ^= 1;
  assert.throws(() => attachPeer(core, bad, ASSETS.pack.size), /the pack's index is refused/);
  assert.throws(() => attachPeer(core, index, ASSETS.pack.size), /attaches its peer once/);
  const { core: other } = await instance(disk);
  assert.ok(other.lm_set_interactive());
  attachPeer(other, index, ASSETS.pack.size);
  assert.equal(other.lm_pack_next_fetch(), 0, "nothing is wanted before the guest reads");
  assert.equal(other.lm_pack_fetched(LOADED.entry), -1);
  assert.equal(other.lm_pack_fetch_failed(LOADED.entry), 0);
  const checkpoint = readFileSync(files[1]);
  assert.ok(!other.lm_load_state(place(other, checkpoint), checkpoint.length));
  assert.match(error(other), /before the peer is attached/);
});

test("the upload export needs the peer and refuses a range outside the memory and each name and size rule", { skip }, async () => {
  const disk = gunzipSync(readFileSync(files[0]));
  const index = readFileSync(files[2]).subarray(0, ASSETS.pack.index.size);
  const { core: bare } = await instance(disk);
  assert.ok(bare.lm_set_interactive());
  assert.throws(() => upload(bare, "notes.text", new Uint8Array(3)), /need the Chaosnet peer/);
  const { core } = await instance(disk);
  assert.ok(core.lm_set_interactive());
  attachPeer(core, index, ASSETS.pack.size);
  const size = core.memory.buffer.byteLength;
  const name = place(core, new TextEncoder().encode("notes.text"));
  assert.equal(core.lm_upload_reserve(size - 4, 10, 1), 0);
  assert.match(error(core), /outside the memory/);
  assert.equal(core.lm_upload_reserve(name, 10, 16 * 1024 * 1024 + 1), 0);
  assert.match(error(core), /over 16 MiB/);
  assert.equal(core.memory.buffer.byteLength, size, "a refused upload allocates nothing");
  assert.ok(!core.lm_upload_add());
  assert.match(error(core), /no upload is reserved/);
  for (const bad of ["", ".hidden", "a b", "a/b", "caf\u00e9", "x".repeat(256)])
    assert.throws(() => upload(core, bad, new Uint8Array(1)), /the upload is refused: the name is not one component/, JSON.stringify(bad));
  upload(core, "notes.text", new TextEncoder().encode("hi\n"));
  assert.equal(error(core), "");
  assert.throws(() => upload(core, "NOTES.TEXT", new Uint8Array(1)), /is uploaded already/);
  upload(core, "empty", new Uint8Array(0));
});

test("from the Listener the peer answers TIME with the host's time of day and serves a QFASL file from the lazy pack",
  { skip, timeout: 1_800_000 }, async (t) => {
    const { core, clock } = await instance(gunzipSync(readFileSync(files[0])));
    assert.ok(core.lm_set_interactive());
    loadState(core, readFileSync(files[1]));
    const server = await packServer(readFileSync(files[2]));
    t.after(() => server.close());
    const fetchHost = { fetch: (url, init) => fetch(url, init), now: () => performance.now() };
    const { index, validator } = await openPackIndex(fetchHost, server.url, ASSETS.pack);
    attachPeer(core, index, ASSETS.pack.size);
    const lines = [];
    const fetcher = new PackFetcher(core, fetchHost, server.url, ASSETS.pack.size, validator, (text) => lines.push(text));
    const start = Number(core.lm_icount());
    const keys = pieces(start).flatMap((piece) => piece.words.map((word) => ({ at: piece.at, word })));
    const end = keys.at(-1).at + 40_000_000;
    const begin = performance.now();
    const vtime0 = core.lm_vtime();
    let served;
    let servedAt = Infinity;
    /* Until the file is fetched and five million boundaries more see its load through, or at most to end. */
    while (Number(core.lm_icount()) < Math.min(end, servedAt + 5_000_000)) {
      assert.ok(core.lm_advance_time(vtime0 + BigInt(Math.floor((performance.now() - begin) * 1000))));
      while (keys.length > 0 && keys[0].at <= Number(core.lm_icount())) {
        const offered = core.lm_offer_key(keys[0].word);
        assert.notEqual(offered, KeyOffer.REFUSED);
        if (offered === KeyOffer.BUSY) break;
        keys.shift();
      }
      assert.equal(core.lm_run(200_000n, 0n), Status.BUDGET);
      fetcher.pump();
      /* Let the fetches' responses arrive between slices, as the worker's event loop does. */
      await new Promise((done) => setImmediate(done));
      if (served === undefined) {
        served = lines.find((text) => text.startsWith(`release pack: entries ${LOADED.entry}-`));
        if (served !== undefined) servedAt = Number(core.lm_icount());
      }
    }
    t.diagnostic(`${clock.calls} TIME answers; ${lines.join("; ")}; ${Number(core.lm_icount()) - start} boundaries in ` +
      `${Math.round(performance.now() - begin)} ms`);
    assert.ok(clock.calls >= 1, "the guest's TIME request reached the host's time of day");
    assert.match(served ?? "", /^release pack: entries 261-\d+, \d+ bytes in \d+ ms$/, lines.join("; "));
    assert.equal(fetcher.stats.failedRequests, 0);
    assert.equal(fetcher.stats.failedEntries, 0);
  });
