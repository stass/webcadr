// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// The machine's assets (web/assets.ts) over a scripted fetch and an
// in-memory Cache: a checked asset is cached and used again with the
// network gone; a wrong digest, a short or long body, a failed fetch are
// refused and nothing is cached; a damaged cached copy is deleted and
// fetched again; the release disk is decompressed within its bounds; a
// user's disk gets its own overlay, apart from the release disk's. And the
// manifest: generated reproducibly from sources.lock, and naming the
// files `make web` puts beside the page.
//
//   node --test tests/web/

import assert from "node:assert/strict";
import { execFileSync } from "node:child_process";
import { createHash } from "node:crypto";
import { existsSync, mkdtempSync, readFileSync, writeFileSync } from "node:fs";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { test } from "node:test";
import { gzipSync } from "node:zlib";
import { ASSETS, SOURCE_ARCHIVE, WORLDS } from "../../web/asset-manifest.ts";
import { AssetError, gunzipDisk, loadAsset, loadImages, pruneCache } from "../../web/assets.ts";
import { BlockStore, OVERLAY_DIRECTORY, USER_OVERLAY_DIRECTORY } from "../../web/block-store.ts";
import { BLOCK_BYTES, createInteractive, Status } from "../../web/core.ts";
import { codeFile } from "./code-names.mjs";
import { MemoryStorage } from "./memory-storage.mjs";

const BASE = "https://page.test/webcadr/";
const sha256 = (bytes) => createHash("sha256").update(bytes).digest("hex");

function asset(file, bytes) {
  return {
    name: file, file, path: `assets/${file}`, size: bytes.length, sha256: sha256(bytes), license: "AGPL-3.0-or-later",
    notice: "a notice", licenseText: "assets/COPYING.AGPL-3.0.txt", source: "https://source.test/sys.tar.gz",
  };
}

/* The part of a Cache the loader uses, keyed by URL like the real one. */
class MemoryCache {
  entries = new Map();
  failPut = false;
  async match(key) {
    const bytes = this.entries.get(key);
    return bytes === undefined ? undefined : new Response(bytes);
  }
  async put(key, response) {
    if (this.failPut) throw new DOMException("quota", "QuotaExceededError");
    this.entries.set(key, new Uint8Array(await response.arrayBuffer()));
  }
  async delete(key) {
    return this.entries.delete(key);
  }
  async keys() {
    return [...this.entries.keys()].map((url) => new Request(url));
  }
}

/* A host whose fetch serves files (path to bytes) and records each URL; with files null, every fetch fails as offline. */
function host(manifest, files, cache = new MemoryCache()) {
  const fetched = [];
  const notices = [];
  return {
    fetched, notices,
    manifest, cache, base: BASE, notice: (text) => notices.push(text),
    fetch: async (url, init) => {
      fetched.push(url);
      assert.deepEqual(init, { mode: "same-origin", cache: "no-store" });
      if (files === null) throw new TypeError("Failed to fetch");
      const bytes = files.get(new URL(url).pathname.replace("/webcadr/", ""));
      return bytes === undefined ? new Response(null, { status: 404, statusText: "Not Found" }) : new Response(bytes);
    },
  };
}

const prom = new Uint8Array(512).map((_, i) => i * 7);
const blocks = 3;
const disk = new Uint8Array(blocks * BLOCK_BYTES).map((_, i) => (i >> 10) + 1);
const packed = new Uint8Array(gzipSync(disk));
const manifest = { disk: asset("disk.img.gz", packed), prom: asset("prom.mcr", prom),
  checkpoint: asset("listener.state", Uint8Array.of(1, 2, 3)), t1: asset("lm-t1.wasm", Uint8Array.of(4, 5)) };
const served = () => new Map([["assets/prom.mcr", prom], ["assets/disk.img.gz", packed]]);

test("a checked asset is cached, and a later load with the network gone uses the cached copy", async () => {
  const first = host(manifest, served());
  assert.deepEqual(await loadAsset(manifest.prom, first), prom);
  assert.deepEqual(first.fetched, [`${BASE}assets/prom.mcr`]);
  assert.deepEqual([...first.cache.entries.keys()], [`${BASE}assets/prom.mcr?sha256=${manifest.prom.sha256}`]);

  const offline = host(manifest, null, first.cache);
  assert.deepEqual(await loadAsset(manifest.prom, offline), prom);
  assert.deepEqual(offline.fetched, []);
});

test("both disks boot offline after one load each: the release disk and the PROM come from the cache", async () => {
  const cache = new MemoryCache();
  await loadImages({ kind: "release", world: "100" }, host(manifest, served(), cache), OVERLAY_DIRECTORY);
  const offline = host(manifest, null, cache);
  const release = await loadImages({ kind: "release", world: "100" }, offline, OVERLAY_DIRECTORY);
  assert.deepEqual(release.disk, disk);
  const user = await loadImages({ kind: "user", bytes: disk.slice().buffer }, offline, OVERLAY_DIRECTORY);
  assert.deepEqual(user.prom, prom);
  assert.deepEqual(offline.fetched, []);
});

test("an asset whose SHA-256 is not the manifest's is refused and not cached", async () => {
  const wrong = prom.slice();
  wrong[100] ^= 1;
  const h = host(manifest, new Map([["assets/prom.mcr", wrong]]));
  await assert.rejects(loadAsset(manifest.prom, h), (e) => e instanceof AssetError && /SHA-256 is [0-9a-f]{64}, not the manifest's/.test(e.message));
  assert.equal(h.cache.entries.size, 0);
});

test("a body longer or shorter than the manifest's size is refused, the longer one cancelled at its first byte too many", async () => {
  let pulled = 0;
  let cancelled = false;
  const endless = new ReadableStream({
    pull: (c) => { pulled += 1; c.enqueue(new Uint8Array(400)); },
    cancel: () => { cancelled = true; },
  }, { highWaterMark: 0 });
  const long = { ...host(manifest, served()), fetch: async () => new Response(endless) };
  await assert.rejects(loadAsset(manifest.prom, long), /longer than 512 bytes/);
  assert.ok(cancelled);
  assert.ok(pulled <= 3, `read ${pulled} chunks`);

  const short = host(manifest, new Map([["assets/prom.mcr", prom.subarray(0, 511)]]));
  await assert.rejects(loadAsset(manifest.prom, short), /511 bytes, not 512/);
  assert.equal(short.cache.entries.size + long.cache.entries.size, 0);
});

test("a missing asset or a failed fetch with nothing cached is an AssetError naming the file", async () => {
  await assert.rejects(loadAsset(manifest.prom, host(manifest, new Map())), (e) => e instanceof AssetError && /prom.mcr: 404/.test(e.message));
  await assert.rejects(loadAsset(manifest.prom, host(manifest, null)),
    (e) => e instanceof AssetError && /prom.mcr: the fetch failed .*needs the network/.test(e.message));
});

test("a damaged cached copy is never used: it is deleted, told, and the asset fetched again", async () => {
  const cache = new MemoryCache();
  const key = `${BASE}assets/prom.mcr?sha256=${manifest.prom.sha256}`;
  cache.entries.set(key, prom.map((b) => b ^ 0xff));
  const h = host(manifest, served(), cache);
  assert.deepEqual(await loadAsset(manifest.prom, h), prom);
  assert.equal(h.fetched.length, 1);
  assert.match(h.notices.join("\n"), /cached copy failed its check/);
  assert.deepEqual(cache.entries.get(key), prom);

  // A body the cache cannot read back is treated the same way.
  const unreadable = {
    match: async () => new Response(new ReadableStream({ pull: (c) => c.error(new TypeError("backend")) })),
    put: (k, r) => cache.put(k, r), delete: (k) => cache.delete(k), keys: () => cache.keys(),
  };
  const again = host(manifest, served(), unreadable);
  assert.deepEqual(await loadAsset(manifest.prom, again), prom);
  assert.match(again.notices.join("\n"), /cached copy failed its check.*backend/);

  cache.entries.set(key, prom.subarray(1));
  await assert.rejects(loadAsset(manifest.prom, host(manifest, null, cache)), /the fetch failed/);
  assert.equal(cache.entries.has(key), false);
});

test("a cache that cannot store is told to the page, and the checked asset is still used", async () => {
  const cache = new MemoryCache();
  cache.failPut = true;
  const h = host(manifest, served(), cache);
  assert.deepEqual(await loadAsset(manifest.prom, h), prom);
  assert.match(h.notices.join("\n"), /prom.mcr is not kept for offline use: .*quota/);

  const uncached = host(manifest, served(), undefined);
  assert.deepEqual(await loadAsset(manifest.prom, uncached), prom);
  assert.deepEqual(uncached.notices, []);
});

test("pruning deletes the manifest's assets cached under another digest and keeps every other key", async () => {
  const cache = new MemoryCache();
  const h = host(manifest, served(), cache);
  await loadImages({ kind: "release", world: "100" }, h, OVERLAY_DIRECTORY);
  const stale = `${BASE}assets/disk.img.gz?sha256=${"0".repeat(64)}`;
  const others = [`${BASE}assets/checkpoint.lms?sha256=${"1".repeat(64)}`,
    `${BASE}assets/lm-t1.wasm?sha256=${manifest.t1.sha256}`,
    `https://page.test/v2/assets/disk.img.gz?sha256=${"2".repeat(64)}`];
  for (const key of [stale, ...others]) cache.entries.set(key, packed);
  await pruneCache(h);
  assert.deepEqual([...cache.entries.keys()].sort(), [
    `${BASE}assets/disk.img.gz?sha256=${manifest.disk.sha256}`, `${BASE}assets/prom.mcr?sha256=${manifest.prom.sha256}`, ...others,
  ].sort());
});

test("the release disk decompresses to exactly the gzip trailer's size, whole blocks within the bound", async () => {
  assert.deepEqual(await gunzipDisk(packed, disk.length), disk);
  await assert.rejects(gunzipDisk(packed, disk.length - BLOCK_BYTES), /not whole 1024-byte blocks of at most/);
  const lying = (size) => {
    const copy = packed.slice();
    new DataView(copy.buffer).setUint32(copy.length - 4, size, true);
    return copy;
  };
  // A second gzip member, whose trailer would understate the whole output, is refused.
  const twoMembers = new Uint8Array([...packed, ...gzipSync(disk.subarray(0, BLOCK_BYTES))]);
  await assert.rejects(gunzipDisk(twoMembers, 1 << 20), (e) => e instanceof AssetError);
  await assert.rejects(gunzipDisk(lying(disk.length - BLOCK_BYTES), disk.length), (e) => e instanceof AssetError);
  await assert.rejects(gunzipDisk(lying(disk.length + BLOCK_BYTES), 1 << 20), (e) => e instanceof AssetError);
  await assert.rejects(gunzipDisk(lying(disk.length + 1), 1 << 20), /not whole/);
  await assert.rejects(gunzipDisk(lying(0), 1 << 20), /not whole/);
  await assert.rejects(gunzipDisk(disk.slice(), 1 << 20), /not a gzip file/);
});

test("the release disk is named by its manifest digest, a user's disk by its own, each in its own overlay", async () => {
  const release = await loadImages({ kind: "release", world: "100" }, host(manifest, served()), OVERLAY_DIRECTORY);
  assert.equal(Buffer.from(release.digest).toString("hex"), manifest.disk.sha256);
  assert.equal(Buffer.from(release.base).toString("hex"), sha256(disk), "a state image names the decompressed disk");
  assert.equal(release.release, true);
  assert.equal(release.overlay, OVERLAY_DIRECTORY);

  const mine = disk.map((b) => b ^ 0x5a);
  const user = await loadImages({ kind: "user", bytes: mine.slice().buffer }, host(manifest, served()), OVERLAY_DIRECTORY);
  assert.deepEqual(user.disk, mine);
  assert.equal(Buffer.from(user.digest).toString("hex"), sha256(mine));
  assert.deepEqual(user.base, user.digest);
  assert.equal(user.release, false);
  assert.equal(user.overlay, USER_OVERLAY_DIRECTORY);
  assert.notEqual(USER_OVERLAY_DIRECTORY, OVERLAY_DIRECTORY);
  await assert.rejects(loadImages({ kind: "user", bytes: new ArrayBuffer(BLOCK_BYTES + 1) }, host(manifest, served()), OVERLAY_DIRECTORY),
    /not whole 1024-byte blocks/);

  // Both overlays in one origin, each saved once: each reopens with its own identity and its own write.
  const storage = new MemoryStorage();
  const saved = async ({ disk: base, digest, overlay }, value) => {
    const store = await BlockStore.open(storage, base.slice(), digest, overlay);
    const bytes = base.slice().fill(value, 0, BLOCK_BYTES);
    let dirty = [0];
    await store.save({
      blocks, generation: () => store.generation + 1n, takeDirty: () => dirty.shift() ?? blocks,
      read: (block, into) => into.set(bytes.subarray(block * BLOCK_BYTES, (block + 1) * BLOCK_BYTES)),
    });
    store.close();
    return store.id;
  };
  const reopened = async ({ disk: base, digest, overlay }) => {
    const copy = base.slice();
    const store = await BlockStore.open(storage, copy, digest, overlay);
    store.close();
    return { id: store.id, first: copy[0] };
  };
  const releaseId = await saved(release, 0xa1);
  const userId = await saved(user, 0xb2);
  assert.notDeepEqual(releaseId, userId);
  assert.deepEqual(await reopened(release), { id: releaseId, first: 0xa1 });
  assert.deepEqual(await reopened(user), { id: userId, first: 0xb2 });
});

const PIN = "web/listener-checkpoint.json";
const PACK_PIN = "web/release-pack.json";
const T1_PIN = "web/t1-module.json";
const RECORD = "profiles/100/world.json";
const WORLD_304 = "profiles/304/world.json,web/release-pack-304.json,web/listener-checkpoint-304.json";
/* The generator on System 100's record, lock and pins, each replaceable, and System 304's as given. */
const gen = ({ record = RECORD, pin = PIN, packPin = PACK_PIN, t1Pin = T1_PIN } = {}) =>
  execFileSync(process.env.RUBY ?? "ruby", ["tools/gen-asset-manifest", "--t1", t1Pin,
    "--world", `${record},${packPin},${pin}`, "--world", WORLD_304], { encoding: "utf8", stdio: "pipe" });
/* A copy of a world's record and lock in a directory of its own, each changed by edit, for the generator. */
const worldCopy = (world, edit) => {
  const dir = mkdtempSync(join(tmpdir(), "assets-"));
  const record = JSON.parse(readFileSync(`profiles/${world}/world.json`, "utf8"));
  const lock = JSON.parse(readFileSync(`profiles/${world}/sources.lock`, "utf8"));
  edit({ record, lock });
  writeFileSync(join(dir, "world.json"), JSON.stringify(record));
  writeFileSync(join(dir, "sources.lock"), JSON.stringify(lock));
  return join(dir, "world.json");
};

test("the manifest is generated reproducibly from the world records, their locks and the pins, and the committed one is its output", () => {
  const first = gen();
  assert.equal(gen(), first);
  assert.equal(readFileSync("web/asset-manifest.ts", "utf8"), first);
  const lock = JSON.parse(readFileSync("profiles/100/sources.lock", "utf8"));
  const pinned = lock.artifacts.find((a) => a.name === "disk-sys-100-0.img.gz");
  assert.equal(ASSETS.disk.sha256, pinned.sha256);
  assert.equal(ASSETS.disk.size, pinned.size);
  const archive = lock.artifacts.find((a) => a.name === "sys-100-0.tar.gz");
  assert.deepEqual(SOURCE_ARCHIVE, { name: "source archive", file: archive.name, path: `assets/${archive.name}`,
    size: archive.size, sha256: archive.sha256, license: "AGPL-3.0-or-later", licenseText: ASSETS.prom.licenseText,
    upstream: archive.url });
  const pin = JSON.parse(readFileSync(PIN, "utf8"));
  assert.deepEqual([ASSETS.checkpoint.file, ASSETS.checkpoint.size, ASSETS.checkpoint.sha256], [pin.file, pin.size, pin.sha256]);
  assert.match(ASSETS.checkpoint.notice, /Listener/);
  assert.match(ASSETS.checkpoint.notice, /tools\/build-listener-checkpoint and its event log, .*, at the commit that built it/);
  const pack = JSON.parse(readFileSync(PACK_PIN, "utf8"));
  assert.deepEqual([ASSETS.pack.file, ASSETS.pack.size, ASSETS.pack.sha256, ASSETS.pack.index],
    [pack.file, pack.size, pack.sha256, pack.index]);
  assert.match(ASSETS.pack.notice, /tools\/build-pack at the commit that built it/);
  for (const a of [ASSETS.disk, ASSETS.prom, ASSETS.checkpoint, ASSETS.pack]) {
    assert.equal(a.license, "AGPL-3.0-or-later");
    assert.match(a.notice, /GNU Affero General Public License/);
    assert.equal(a.source, SOURCE_ARCHIVE.path, `${a.file}: its corresponding source is the copy served beside it`);
  }
});

test("each world gets its group: System 100 the default with its archive's URL, System 304 with its check-ins and licence notes", () => {
  assert.deepEqual(WORLDS.map((w) => [w.name, w.title, w.tree]),
    [["100", "System 100.0", ["/tree/"]], ["304", "System 304.0", ["/sys/", "/ams/site/"]]]);
  assert.equal(WORLDS[0].disk, ASSETS.disk);
  assert.equal(WORLDS[0].source, SOURCE_ARCHIVE);
  for (const world of WORLDS) {
    const lock = JSON.parse(readFileSync(`profiles/${world.name}/sources.lock`, "utf8"));
    const record = JSON.parse(readFileSync(`profiles/${world.name}/world.json`, "utf8"));
    const disk = lock.artifacts.find((a) => a.name === record.disk);
    assert.deepEqual([world.disk.file, world.disk.sha256, world.diskImageSha256], [disk.name, disk.sha256, disk.image_sha256]);
    assert.equal(world.source.file, record.source);
    for (const asset of [world.disk, world.checkpoint, world.pack]) assert.equal(asset.source, world.source.path);
    assert.match(world.checkpoint.notice, new RegExp(record.checkpoint.events));
    assert.equal(world.functionNames, `function-names-${record.source.replace(/\.tar\.gz$/, "")}.json`);
  }
  const [, sys304] = WORLDS;
  assert.equal(sys304.source.upstream, undefined);
  assert.deepEqual(sys304.source.inputs.map((i) => [i.name, i.directory]), [["sys", undefined], ["amssite", "site/"]]);
  for (const noted of [sys304.disk, sys304.checkpoint, sys304.pack, sys304.source, ...sys304.source.inputs]) {
    assert.match(noted.licenseNote, /by the owner's determination; LM-3 has published no licence statement/);
  }
  assert.ok([ASSETS.disk, ASSETS.checkpoint, ASSETS.pack, SOURCE_ARCHIVE].every((a) => a.licenseNote === undefined));
});

for (const [what, edit, pattern] of [
  ["leaves the licence of its disk empty", ({ lock }) => { lock.artifacts[0].license = ""; }, /license/],
  ["leaves the licence of a check-in empty", ({ lock }) => { lock.artifacts.find((a) => a.checkin).license = ""; }, /license/],
  ["names a source its lock does not pin", ({ record }) => { record.source = "sys-305-0.tar.gz"; }, /no artifact sys-305-0\.tar\.gz/],
  ["names a site the table lacks", ({ record }) => { record.site = "XYZ"; }, /no site XYZ/],
  ["serves a reserved first component", ({ record }) => { record.tree[1].served_at = "user/"; }, /reserved first component/],
  ["names another checkpoint boundary", ({ record }) => { record.checkpoint.boundary += 1; }, /not the record's/],
]) {
  test(`the generator refuses a world record that ${what}`, () => {
    const record = worldCopy("304", edit);
    const args = ["--t1", T1_PIN, "--world", `${RECORD},${PACK_PIN},${PIN}`,
      "--world", `${record},web/release-pack-304.json,web/listener-checkpoint-304.json`];
    assert.throws(() => execFileSync(process.env.RUBY ?? "ruby", ["tools/gen-asset-manifest", ...args],
      { encoding: "utf8", stdio: "pipe" }), pattern);
  });
}

test("the generator refuses a checkpoint pin that names a licence", () => {
  const path = join(mkdtempSync(join(tmpdir(), "assets-")), "pin.json");
  writeFileSync(path, JSON.stringify({ ...JSON.parse(readFileSync(PIN, "utf8")), license: "MIT" }));
  assert.throws(() => gen({ pin: path }), /its licence is the release's, not pinned/);
});

for (const [what, index, pattern] of [["no index", undefined, /its pin has no index size and SHA-256/],
  ["an index as long as the file", { size: 38477135, sha256: "0".repeat(64) }, /its index is not within the file/],
  ["an upper-case index digest", { size: 1, sha256: "A".repeat(64) }, /its pin has no index size and SHA-256/]]) {
  test(`the generator refuses a pack pin with ${what}`, () => {
    const path = join(mkdtempSync(join(tmpdir(), "assets-")), "pack.json");
    writeFileSync(path, JSON.stringify({ ...JSON.parse(readFileSync(PACK_PIN, "utf8")), size: 38477135, index }));
    assert.throws(() => gen({ packPin: path }), pattern);
  });
}

test("the generator refuses a pack pin that names a licence", () => {
  const path = join(mkdtempSync(join(tmpdir(), "assets-")), "pack.json");
  writeFileSync(path, JSON.stringify({ ...JSON.parse(readFileSync(PACK_PIN, "utf8")), license: "MIT" }));
  assert.throws(() => gen({ packPin: path }), /its licence is the release's, not pinned/);
});

test("the generator refuses a checkpoint pin with no size and SHA-256", () => {
  const path = join(mkdtempSync(join(tmpdir(), "assets-")), "pin.json");
  writeFileSync(path, JSON.stringify({ file: "x.state", boundary: 225000000, events: "tests/fixtures/100/listener-checkpoint.events" }));
  assert.throws(() => gen({ pin: path }), /x\.state: its pin has no/);
});

/* System 100's lock also refuses itself: its fixtures name both files as their sources. */
for (const [name, pattern] of [["disk-sys-100-0.img.gz", /bad source "disk-sys-100-0\.img\.gz"/],
  ["sys-100-0.tar.gz", /bad source "sys-100-0\.tar\.gz"/]]) {
  test(`the generator refuses a lock that pins no ${name}`, () => {
    const record = worldCopy("100", ({ lock }) => { lock.artifacts = lock.artifacts.filter((a) => a.name !== name); });
    assert.throws(() => gen({ record }), pattern);
  });
}

test("the built page serves the PROM and the licence text the manifest names, and the release files if present", () => {
  const dir = process.env.WEB_BUILD ?? "build/web";
  const prom = readFileSync(join(dir, ASSETS.prom.path));
  assert.equal(prom.length, ASSETS.prom.size);
  assert.equal(sha256(prom), ASSETS.prom.sha256);
  assert.deepEqual(readFileSync(join(dir, ASSETS.prom.licenseText)), readFileSync("tests/fixtures/COPYING.AGPL-3.0"));
  for (const pinned of [ASSETS.disk, ASSETS.checkpoint, ASSETS.pack, SOURCE_ARCHIVE]) {
    if (existsSync(join(dir, pinned.path))) assert.equal(sha256(readFileSync(join(dir, pinned.path))), pinned.sha256);
  }
});

const sources = process.env.LM_SOURCES ?? "var/sources";
const releaseSkip = existsSync(join(sources, ASSETS.disk.file)) ? false : "LM_SOURCES holds no release disk";
const releaseFiles = [ASSETS.disk.file, SOURCE_ARCHIVE.file].every((file) => existsSync(join(sources, file)));

/*
 * check-web builds web-release first when LM_SOURCES holds both release
 * files; web-release itself runs this test by its name's start, so a
 * published tree is always checked.
 */
/*
 * The world whose release files web-release-files copied (its WORLD, by
 * default System 100, the default world). The machine's assets link to the
 * default world's archive, so they are checked with that world.
 */
const releaseWorld = WORLDS.find((w) => w.name === (process.env.WORLD ?? "100"));
const releaseWorldFiles = releaseWorld !== undefined &&
  [releaseWorld.disk.file, releaseWorld.source.file].every((file) => existsSync(join(sources, file)));

test("the release build serves the release disk, the Listener checkpoint, the release pack and, at every asset's source link, the pinned source archive",
  { skip: releaseWorldFiles ? false : "LM_SOURCES lacks the world's release disk or source archive" }, () => {
    const dir = process.env.WEB_BUILD ?? "build/web";
    const world = releaseWorld;
    assert.equal(sha256(readFileSync(join(dir, world.disk.path))), world.disk.sha256);
    // web-release builds the checkpoint first; check-web's run checks it only once built.
    const checkpoint = world.checkpoint && join(dir, world.checkpoint.path);
    if (checkpoint && existsSync(checkpoint)) assert.equal(sha256(readFileSync(checkpoint)), world.checkpoint.sha256);
    // web-release builds T1's module (web-t1); check-web's run checks it only once built.
    const t1 = join(dir, ASSETS.t1.path);
    if (existsSync(t1)) assert.equal(sha256(readFileSync(t1)), ASSETS.t1.sha256);
    // web-release-files builds the pack from the archive (make pack): the pin must be the build's.
    const pack = readFileSync(join(dir, world.pack.path));
    assert.equal(sha256(pack), world.pack.sha256);
    assert.equal(sha256(pack.subarray(0, world.pack.index.size)), world.pack.index.sha256);
    const linked = [world.disk, world.checkpoint, world.pack, ...(world === WORLDS[0] ? [ASSETS.prom, ASSETS.t1] : [])];
    for (const asset of linked.filter((a) => a !== null)) {
      const served = readFileSync(join(dir, asset.source));
      assert.equal(served.length, world.source.size, `${asset.file}: ${asset.source}`);
      assert.equal(sha256(served), world.source.sha256, `${asset.file}: ${asset.source}`);
    }
  });

test("a clean origin powers on from the real release disk and PROM, and again with the network gone",
  { skip: releaseSkip }, async () => {
    const dir = process.env.WEB_BUILD ?? "build/web";
    const files = new Map([[ASSETS.prom.path, readFileSync(join(dir, ASSETS.prom.path))],
      [ASSETS.disk.path, readFileSync(join(sources, ASSETS.disk.file))]]);
    const cache = new MemoryCache();
    const boot = async (h) => {
      const images = await loadImages({ kind: "release", world: "100" }, h, OVERLAY_DIRECTORY);
      assert.equal(images.disk.length % BLOCK_BYTES, 0);
      const core = await createInteractive(new Uint8Array(readFileSync(codeFile(dir, "lm-core.wasm"))), images.prom, images.disk);
      assert.equal(core.lm_run(100_000n, 0n), Status.BUDGET);
    };
    await boot(host(ASSETS, files, cache));
    const offline = host(ASSETS, null, cache);
    await boot(offline);
    assert.deepEqual(offline.fetched, []);
  });
