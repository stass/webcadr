// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// The disk's persistent overlay (web/block-store.ts) over the in-memory
// storage of memory-storage.mjs and a scripted disk: open, save and
// reopen; a crash at every storage step of a session, in each crash mode,
// recovering to the last header that landed or the one being written;
// quota exhaustion and a failed write, reported and stopping the
// write-behind; and the checks a saved overlay must pass before it
// changes the base.
//
//   node --test tests/web/

import assert from "node:assert/strict";
import { test } from "node:test";
import {
  BlockStore, crc32, decodeHeader, decodeSlot, diskImage, encodeSlot, EXTENT_BLOCKS, FOREIGN_NAMES_MAX, HEADER_FILE,
  OtherDiskError, OVERLAY_DIRECTORY, resetOverlay, SEQ_LIMIT, SLOT_BYTES, StoreError, WRITE_BEHIND_MS, WriteBehind,
} from "../../web/block-store.ts";
import { BLOCK_BYTES } from "../../web/core.ts";
import { CRASH_MODES, CrashError, MemoryStorage } from "./memory-storage.mjs";

// Three whole extents and a short one, so the last extent is cut at the disk's end.
const BLOCKS = 3 * EXTENT_BLOCKS + 8;
const DIGEST = new Uint8Array(32).fill(7);

function base() {
  const bytes = new Uint8Array(BLOCKS * BLOCK_BYTES);
  for (let b = 0; b < BLOCKS; b++) bytes.fill(b & 0xff, b * BLOCK_BYTES, (b + 1) * BLOCK_BYTES);
  return bytes;
}

// The core's disk as a pass reads it: writes change the content, mark the
// block and advance the generation.
class ScriptedDisk {
  constructor(bytes, generation) {
    this.bytes = bytes.slice();
    this.gen = generation;
    this.dirty = new Set();
    this.blocks = bytes.length / BLOCK_BYTES;
  }

  write(block, value) {
    assert.ok(Number.isInteger(block) && block >= 0 && block < this.blocks, `block ${block} is on the disk`);
    this.bytes.fill(value, block * BLOCK_BYTES, (block + 1) * BLOCK_BYTES);
    this.dirty.add(block);
    this.gen++;
  }

  generation() {
    return this.gen;
  }

  takeDirty(from) {
    const next = Math.min(...[...this.dirty].filter((b) => b >= from), this.blocks);
    this.dirty.delete(next);
    return next;
  }

  read(block, into) {
    into.set(this.bytes.subarray(block * BLOCK_BYTES, (block + 1) * BLOCK_BYTES));
  }
}

// The writes of each pass of the session: blocks in the first and last
// extents, a rewrite of a saved block, and a block in an extent already saved.
const PASSES = [[[0, 0xa1], [70, 0xa2], [BLOCKS - 1, 0xa3]], [[70, 0xb1], [130, 0xb2]], [[5, 0xc1]]];

// Ends the session holding the storage, opens the overlay over a fresh
// base and returns it with the base it applied to.
async function reopen(storage) {
  storage.endSession();
  const bytes = base();
  const store = await BlockStore.open(storage, bytes, DIGEST);
  return { store, bytes };
}

// A session: open, then each pass's writes and a save. onState(i, state)
// receives the disk's content and generation once pass i has saved (i 0: at
// open), and the run stops at the first throw.
async function session(storage, onState) {
  const { store, bytes } = await reopen(storage);
  const disk = new ScriptedDisk(bytes, store.generation);
  onState(0, { bytes: disk.bytes.slice(), generation: disk.gen, id: store.id });
  for (const [i, writes] of PASSES.entries()) {
    for (const [block, value] of writes) disk.write(block, value);
    await store.save(disk);
    onState(i + 1, { bytes: disk.bytes.slice(), generation: disk.gen, id: store.id });
  }
}

// The files a recovered overlay holds: the header and one live file per saved extent.
function assertOnlyLiveFiles(storage) {
  const names = [...storage.snapshot(OVERLAY_DIRECTORY).keys()];
  const extents = names.filter((n) => n !== HEADER_FILE).map((n) => n.split(".")[0]);
  assert.ok(names.includes(HEADER_FILE));
  assert.equal(new Set(extents).size, extents.length, `one file per extent: ${names}`);
}

test("a saved overlay reopens as the disk the session left, at its generation", async () => {
  const storage = new MemoryStorage();
  const states = [];
  await session(storage, (i, state) => states.push(state));
  const { store, bytes } = await reopen(storage);
  assert.deepEqual(bytes, states.at(-1).bytes);
  assert.equal(store.generation, states.at(-1).generation);
  assert.deepEqual(store.id, states[0].id);
  assert.ok(store.id.some((b) => b !== 0));
  assertOnlyLiveFiles(storage);
  // Pass 2 superseded extent 1's file from pass 1; extents 2 and 3 keep theirs.
  assert.deepEqual([...storage.snapshot(OVERLAY_DIRECTORY).keys()].sort(), ["e0.3", "e1.2", "e2.2", "e3.1", "header"]);
});

test("an overlay that never saved claims nothing: another disk may open it", async () => {
  const storage = new MemoryStorage();
  await reopen(storage);
  storage.endSession();
  const other = await BlockStore.open(storage, base(), new Uint8Array(32).fill(9));
  assert.equal(other.generation, 0n);
});

test("a save with no write since the last does nothing", async () => {
  const storage = new MemoryStorage();
  const { store, bytes } = await reopen(storage);
  const steps = storage.steps;
  await store.save(new ScriptedDisk(bytes, store.generation));
  assert.equal(storage.steps, steps);
});

test("a crash at every storage step recovers to the last header that landed or the one being written", async () => {
  const counted = new MemoryStorage();
  const states = [];
  await session(counted, (i, state) => states.push(state));
  const total = counted.steps;
  assert.ok(total > 10, `a session of ${total} steps`);
  for (const mode of CRASH_MODES) {
    const outcomes = new Set();
    for (let k = 1; k <= total; k++) {
      const storage = new MemoryStorage();
      storage.crashAt = k;
      let saved = -1;
      let id;
      await assert.rejects(session(storage, (i, state) => {
        saved = i;
        id = state.id;
      }), (e) => e instanceof CrashError || /^CrashError/.test(e.message), `crash at step ${k}`);
      storage.restart(mode);
      const where = `${mode} crash at step ${k} of ${total}, ${saved} passes saved`;
      // A crash during the recovering open, at any of its steps, recovers the same.
      const plain = storage.clone();
      const expected = await reopen(plain);
      for (let j = 1; j <= plain.steps; j++) {
        const again = storage.clone();
        again.crashAt = j;
        await assert.rejects(reopen(again), CrashError, `${where}, open crashed at step ${j}`);
        again.restart(mode);
        const got = await reopen(again);
        assert.deepEqual(got.bytes, expected.bytes, `${where}, open crashed at step ${j}`);
        assert.equal(got.store.generation, expected.store.generation, `${where}, open crashed at step ${j}`);
      }
      const { store, bytes } = await reopen(storage);
      const recovered = states.findIndex((s) => s.generation === store.generation);
      assert.ok(recovered === Math.max(saved, 0) || recovered === saved + 1, `${where}: recovered ${recovered}`);
      outcomes.add(recovered === saved + 1 ? "new" : "old");
      assert.deepEqual(bytes, states[recovered].bytes, where);
      if (saved >= 0 && recovered > 0) assert.deepEqual(store.id, id, where);
      assertOnlyLiveFiles(storage);
      // The recovered overlay goes on saving.
      const disk = new ScriptedDisk(bytes, store.generation);
      disk.write(100, 0xee);
      await store.save(disk);
      assert.deepEqual((await reopen(storage)).bytes, disk.bytes, where);
    }
    assert.deepEqual([...outcomes].sort(), ["new", "old"], `${mode}: crashes recover to both states`);
  }
});

test("an exhausted quota fails the pass, stops the store and keeps the last saved overlay", async () => {
  const storage = new MemoryStorage();
  const states = [];
  const { store, bytes } = await reopen(storage);
  const disk = new ScriptedDisk(bytes, store.generation);
  disk.write(3, 0x11);
  await store.save(disk);
  states.push(disk.bytes.slice());
  storage.quota = storage.used + EXTENT_BLOCKS * BLOCK_BYTES + 100;
  disk.write(3, 0x22);
  disk.write(EXTENT_BLOCKS + 3, 0x33);
  await assert.rejects(store.save(disk), (e) => e instanceof StoreError && /quota is exhausted/.test(e.message));
  disk.write(4, 0x44);
  await assert.rejects(store.save(disk), /quota is exhausted/);
  storage.quota = Infinity;
  const reopened = await reopen(storage);
  assert.deepEqual(reopened.bytes, states[0]);
  assert.equal(reopened.store.generation, 1n);
  assertOnlyLiveFiles(storage);
});

test("a failed write is reported once by the write-behind, which then stops", async () => {
  const storage = new MemoryStorage();
  const { store, bytes } = await reopen(storage);
  const disk = new ScriptedDisk(bytes, store.generation);
  const reports = [];
  const writer = new WriteBehind(store, disk, (text) => reports.push(text));
  storage.failWrite = (name) => name.startsWith("e1.");
  disk.write(EXTENT_BLOCKS, 1);
  writer.tick();
  writer.tick();
  await new Promise((resolve) => setTimeout(resolve, 0));
  assert.equal(reports.length, 1);
  assert.match(reports[0], /no longer saved.*: InvalidStateError: the write failed/);
  storage.failWrite = () => false;
  disk.write(0, 2);
  writer.tick();
  await new Promise((resolve) => setTimeout(resolve, 0));
  assert.equal(reports.length, 1);
  assert.equal((await reopen(storage)).store.generation, 0n);
});

test("the write-behind saves when the generation moves and not otherwise", async () => {
  const storage = new MemoryStorage();
  const { store, bytes } = await reopen(storage);
  const disk = new ScriptedDisk(bytes, store.generation);
  const writer = new WriteBehind(store, disk, (text) => assert.fail(text));
  writer.tick();
  await new Promise((resolve) => setTimeout(resolve, 0));
  assert.equal(store.generation, 0n);
  disk.write(9, 9);
  writer.tick();
  // A write while the pass runs is saved by the pass that follows it, with no tick.
  disk.write(BLOCKS - 1, 3);
  await new Promise((resolve) => setTimeout(resolve, 0));
  assert.equal(store.generation, 2n);
  assert.deepEqual((await reopen(storage)).bytes, disk.bytes);
});

// A saved overlay with one pass, and a function that rewrites its files.
async function savedOverlay() {
  const storage = new MemoryStorage();
  const { store, bytes } = await reopen(storage);
  const disk = new ScriptedDisk(bytes, store.generation);
  disk.write(1, 0x5a);
  disk.write(EXTENT_BLOCKS * 3 + 1, 0x5b);
  await store.save(disk);
  const files = storage.snapshot(OVERLAY_DIRECTORY);
  const put = (name, bytes) => storage.put(OVERLAY_DIRECTORY, name, bytes);
  return { storage, files, put, disk };
}

async function assertRefused(storage, reason) {
  storage.endSession();
  const bytes = base();
  await assert.rejects(BlockStore.open(storage, bytes, DIGEST), (e) => e instanceof StoreError && reason.test(e.message));
  assert.deepEqual(bytes, base(), "a refused overlay leaves the base unchanged");
}

test("a slot that fails its check is passed over for the other", async () => {
  const { storage, files, put } = await savedOverlay();
  const header = files.get(HEADER_FILE).slice();
  header[SLOT_BYTES + 40] ^= 1; // pass 1's slot: its identifier, under the CRC
  put(HEADER_FILE, header);
  const { store, bytes } = await reopen(storage);
  assert.equal(store.generation, 0n);
  assert.deepEqual(bytes, base());
  assertOnlyLiveFiles(storage);
});

test("an overlay for another disk, or with an unreadable header and extents, is refused", async () => {
  let { storage } = await savedOverlay();
  storage.endSession();
  await assert.rejects(BlockStore.open(storage, base(), new Uint8Array(32).fill(8)),
    (e) => e instanceof OtherDiskError && /another disk image/.test(e.message));
  await assert.rejects(BlockStore.open(storage, base().subarray(0, (BLOCKS - 1) * BLOCK_BYTES), DIGEST),
    /another disk image|past the disk/);
  let put;
  ({ storage, put } = await savedOverlay());
  put(HEADER_FILE, new Uint8Array(2 * SLOT_BYTES));
  await assertRefused(storage, /header is unreadable/);
});

test("a header whose overlay identifier is zero, which state contract 3.7 reserves, is refused", async () => {
  const { storage, files, put } = await savedOverlay();
  const header = files.get(HEADER_FILE).slice();
  const live = decodeHeader(header);
  header.set(encodeSlot({ ...live, id: new Uint8Array(live.id.length) }), (live.seq % 2) * SLOT_BYTES);
  put(HEADER_FILE, header);
  await assertRefused(storage, /identifier is zero/);
});

test("an extent of the wrong size, a name past the disk and two slots of one pass are refused", async () => {
  let { storage, files, put } = await savedOverlay();
  put("e3.1", files.get("e3.1").subarray(0, 8 * BLOCK_BYTES - 1));
  await assertRefused(storage, /e3\.1 is not 8192 bytes/);
  ({ storage, put } = await savedOverlay());
  put("e0.1", new Uint8Array(EXTENT_BLOCKS * BLOCK_BYTES + 1));
  await assertRefused(storage, /e0\.1 is not 65536 bytes/);
  ({ storage, put } = await savedOverlay());
  put("e4.1", new Uint8Array(BLOCK_BYTES));
  await assertRefused(storage, /e4\.1, past the disk's 4 extents/);
  // Pass 1's record copied into slot 0, where pass 1 never writes.
  ({ storage, files, put } = await savedOverlay());
  const header = files.get(HEADER_FILE).slice();
  header.copyWithin(0, SLOT_BYTES, 2 * SLOT_BYTES);
  put(HEADER_FILE, header);
  await assertRefused(storage, /slot 0 is not one this page writes/);
});

test("a header with a good CRC and a field this page never writes is refused, not reseeded", async () => {
  const { storage } = await savedOverlay();
  const header = storage.snapshot(OVERLAY_DIRECTORY).get(HEADER_FILE).slice();
  const view = new DataView(header.buffer);
  view.setUint32(8, 2, true);
  view.setUint32(92, crc32(header.subarray(0, 92)), true);
  storage.put(OVERLAY_DIRECTORY, HEADER_FILE, header);
  await assertRefused(storage, /slot 0 is not one this page writes/);
  assert.deepEqual(storage.snapshot(OVERLAY_DIRECTORY).get(HEADER_FILE), header);
});

test("a live extent file that is missing is refused, and so is a fallback to a header whose files are gone", async () => {
  let { storage } = await savedOverlay();
  storage.dirs.get(OVERLAY_DIRECTORY).delete("e3.1");
  await assertRefused(storage, /not the ones its header names/);
  // Pass 2 supersedes e0.1; with pass 2's slot unreadable, pass 1's header names a file that is gone.
  let disk;
  ({ storage, disk } = await savedOverlay());
  const { store, bytes } = await reopen(storage);
  disk = new ScriptedDisk(bytes, store.generation);
  disk.write(2, 0x77);
  await store.save(disk);
  await store.close();
  const files = storage.snapshot(OVERLAY_DIRECTORY);
  assert.ok(!files.has("e0.1") && files.has("e0.2"));
  const header = files.get(HEADER_FILE).slice();
  header[40] ^= 1; // pass 2's slot is slot 0
  storage.put(OVERLAY_DIRECTORY, HEADER_FILE, header);
  await assertRefused(storage, /not the ones its header names/);
  assert.ok(storage.snapshot(OVERLAY_DIRECTORY).has("e0.2"), "a refused overlay keeps its files");
});

test("a second store over an open overlay fails before it reads or removes anything", async () => {
  const { storage, put } = await savedOverlay();
  storage.endSession();
  put("e0.9", new Uint8Array(BLOCK_BYTES)); // a file a second store's cleanup would remove
  const first = await BlockStore.open(storage, base(), DIGEST);
  await assert.rejects(BlockStore.open(storage, base(), DIGEST), (e) => e.name === "NoModificationAllowedError");
  await first.close();
  await BlockStore.open(storage, base(), DIGEST);
});

test("short writes are completed", async () => {
  const storage = new MemoryStorage();
  storage.maxWrite = 1000;
  const states = [];
  await session(storage, (i, state) => states.push(state));
  const { store, bytes } = await reopen(storage);
  assert.deepEqual(bytes, states.at(-1).bytes);
  assert.equal(store.generation, states.at(-1).generation);
});

test("names that are not the overlay's are left alone", async () => {
  const { storage, put, disk } = await savedOverlay();
  for (const name of ["e1.0", "e01.1", "notes", "e1.1.bak"]) put(name, new Uint8Array(3));
  const { bytes } = await reopen(storage);
  assert.deepEqual(bytes, disk.bytes);
  assert.ok(["e1.0", "e01.1", "notes", "e1.1.bak"].every((n) => storage.snapshot(OVERLAY_DIRECTORY).has(n)));
});

test("a header slot holds its fields, and a slot with a good CRC and a field out of range is refused", () => {
  const h = {
    blocks: BLOCKS, digest: DIGEST, id: new Uint8Array(16).fill(3), seq: 5, generation: (1n << 63n) - 1n,
    liveCount: 2, liveCrc: 0x12345678,
  };
  const two = new Uint8Array(2 * SLOT_BYTES);
  two.set(encodeSlot(h), SLOT_BYTES);
  assert.deepEqual(decodeHeader(two), h);
  assert.equal(decodeHeader(two.subarray(0, SLOT_BYTES + 95)), null, "a slot cut short is no slot");
  assert.throws(() => decodeSlot(encodeSlot(h), 0), /slot 0 is not one/, "pass 5 belongs in slot 1");
  assert.throws(() => decodeSlot(encodeSlot({ ...h, generation: 1n << 63n }), 1), /slot 1 is not one/);
  const far = encodeSlot(h);
  const view = new DataView(far.buffer);
  view.setBigUint64(24, BigInt(SEQ_LIMIT) + 1n, true);
  view.setUint32(92, crc32(far.subarray(0, 92)), true);
  assert.throws(() => decodeSlot(far, 1), /slot 1 is not one/);
  view.setBigUint64(24, 5n, true);
  view.setUint32(92, crc32(far.subarray(0, 92)), true);
  assert.deepEqual(decodeSlot(far, 1), h);
});

test("a header write torn inside its record or its CRC leaves the older slot as the header", async () => {
  const counted = new MemoryStorage();
  const states = [];
  await session(counted, (i, state) => states.push(state));
  // Offsets inside the magic, the fields, the identifier, the digest and the record's CRC.
  for (const keep of [1, 8, 40, 88, 92, 95]) {
    for (let k = 1; k <= counted.steps; k++) {
      const storage = new MemoryStorage();
      storage.crashAt = k;
      let saved = -1;
      await assert.rejects(session(storage, (i) => {
        saved = i;
      }), (e) => e instanceof CrashError || /^CrashError/.test(e.message));
      storage.restart("torn", { keep });
      const { store, bytes } = await reopen(storage);
      const recovered = states.findIndex((s) => s.generation === store.generation);
      const where = `torn to ${keep} bytes at step ${k}, ${saved} passes saved: recovered ${recovered}`;
      assert.ok(recovered === Math.max(saved, 0) || recovered === saved + 1, where);
      assert.deepEqual(bytes, states[recovered].bytes, where);
    }
  }
});

const settle = () => new Promise((resolve) => setTimeout(resolve, 0));

test("a hidden page starts a pass at once, while slices start one at most once a WRITE_BEHIND_MS", async () => {
  const storage = new MemoryStorage();
  const { store, bytes } = await reopen(storage);
  const disk = new ScriptedDisk(bytes, store.generation);
  const writer = new WriteBehind(store, disk, (text) => assert.fail(text));
  disk.write(1, 1);
  writer.sliceEnded(0);
  await settle();
  assert.equal(store.generation, 1n);
  disk.write(2, 2);
  writer.sliceEnded(WRITE_BEHIND_MS - 1);
  await settle();
  assert.equal(store.generation, 1n, "a slice within the interval starts no pass");
  writer.tick(); // the page is hidden
  await settle();
  assert.equal(store.generation, 2n);
  disk.write(3, 3);
  writer.sliceEnded(WRITE_BEHIND_MS);
  await settle();
  assert.equal(store.generation, 3n);
  assert.deepEqual((await reopen(storage)).bytes, disk.bytes);
});

test("an exhausted quota is reported through the write-behind with its message", async () => {
  const storage = new MemoryStorage();
  const { store, bytes } = await reopen(storage);
  const disk = new ScriptedDisk(bytes, store.generation);
  const reports = [];
  const writer = new WriteBehind(store, disk, (text) => reports.push(text));
  storage.quota = storage.used + 2 * SLOT_BYTES;
  disk.write(0, 1);
  writer.tick();
  await settle();
  assert.deepEqual(reports, [
    "changes are no longer saved, and those since the last save are lost when this tab closes: " +
    "the browser's storage quota is exhausted",
  ]);
});

test("close lets the running pass land, then starts no more, reports nothing and lets the overlay go", async () => {
  const storage = new MemoryStorage();
  const { store, bytes } = await reopen(storage);
  const disk = new ScriptedDisk(bytes, store.generation);
  const writer = new WriteBehind(store, disk, (text) => assert.fail(text));
  disk.write(1, 1);
  writer.tick();
  assert.ok(store.busy);
  const closing = writer.close();
  const again = store.close();
  disk.write(2, 2);
  writer.tick();
  for (const promise of [again, closing]) {
    await promise;
    assert.equal(store.generation, 1n, "each close resolves after the running pass has landed");
  }
  await settle();
  assert.equal(store.generation, 1n);
  assert.ok(store.stopped && !store.busy);
  await assert.rejects(store.save(disk), /the saved disk is closed/);
  const reopened = await BlockStore.open(storage, base(), DIGEST);
  assert.equal(reopened.generation, 1n);
});

test("a reset discards the saved overlay's directory, and a new overlay follows over the base", async () => {
  const { storage, put } = await savedOverlay();
  put("notes", new Uint8Array([1, 2, 3]));
  const before = (await reopen(storage)).store.id;
  storage.endSession();
  await resetOverlay(storage, OVERLAY_DIRECTORY);
  assert.ok(!storage.dirs.has(OVERLAY_DIRECTORY));
  const { store, bytes } = await reopen(storage);
  assert.deepEqual(bytes, base());
  assert.equal(store.generation, 0n);
  assert.notDeepEqual(store.id, before);
  storage.endSession();
  await resetOverlay(storage, OVERLAY_DIRECTORY);
  await resetOverlay(storage, OVERLAY_DIRECTORY); // a reset of a missing overlay is no error
});

test("a reset while a pass runs follows close: the pass lands, then nothing of the overlay is left", async () => {
  const storage = new MemoryStorage();
  const { store, bytes } = await reopen(storage);
  const disk = new ScriptedDisk(bytes, store.generation);
  const writer = new WriteBehind(store, disk, (text) => assert.fail(text));
  disk.write(EXTENT_BLOCKS, 1);
  writer.tick();
  await writer.close();
  await resetOverlay(storage, OVERLAY_DIRECTORY);
  disk.write(0, 2);
  writer.tick();
  await settle();
  assert.ok(!storage.dirs.has(OVERLAY_DIRECTORY), "no pass wrote after the reset");
  assert.deepEqual((await reopen(storage)).bytes, base());
});

test("a reset of an open store's overlay is refused by the open header file", async () => {
  const storage = new MemoryStorage();
  const { store, bytes } = await reopen(storage);
  const disk = new ScriptedDisk(bytes, store.generation);
  disk.write(0, 1);
  await store.save(disk);
  await assert.rejects(resetOverlay(storage, OVERLAY_DIRECTORY), (e) => e.name === "NoModificationAllowedError");
});

test("a reset recovers a refused overlay, and a reset interrupted at any step leaves one whole, reset or refused", async () => {
  const { storage } = await savedOverlay();
  storage.endSession();
  storage.dirs.get(OVERLAY_DIRECTORY).delete("e0.1");
  await assertRefused(storage, /not the ones its header names/);
  await resetOverlay(storage, OVERLAY_DIRECTORY);
  assert.deepEqual((await reopen(storage)).bytes, base());

  const { storage: whole } = await savedOverlay();
  whole.endSession();
  const counted = whole.clone();
  await resetOverlay(counted, OVERLAY_DIRECTORY);
  assert.equal(counted.steps, 4, "a reset removes the header, two extents and the directory");
  for (let k = 1; k <= counted.steps; k++) {
    const crashed = whole.clone();
    crashed.crashAt = k;
    await assert.rejects(resetOverlay(crashed, OVERLAY_DIRECTORY), CrashError);
    crashed.restart("lose");
    const bytes = base();
    const opened = await BlockStore.open(crashed, bytes, DIGEST).catch((error) => error);
    if (opened instanceof BlockStore) {
      // Whole, or every file gone: a new overlay over the base.
      assert.ok(opened.generation === 2n || (opened.generation === 0n && Buffer.from(bytes).equals(Buffer.from(base()))),
        `crash at step ${k}: whole or reset, not generation ${opened.generation}`);
      await opened.close();
    } else {
      assert.ok(opened instanceof StoreError, `crash at step ${k}: refused, not ${opened}`);
    }
    await resetOverlay(crashed, OVERLAY_DIRECTORY);
    assert.deepEqual((await reopen(crashed)).bytes, base(), `crash at step ${k}: a second reset finishes`);
  }
});

test("an export is the base with the saved overlay and the session's writes, every block in order", async () => {
  const { storage } = await savedOverlay();
  const { bytes } = await reopen(storage);
  const written = new Map([[7, 0x77], [BLOCKS - 1, 0x78]].map(([b, v]) => [b, new Uint8Array(BLOCK_BYTES).fill(v)]));
  // The core's disk as web/core.ts coreDisk reads it: a block's overlay copy, else the applied base's.
  const source = {
    blocks: BLOCKS,
    generation: () => 4n,
    takeDirty: () => BLOCKS,
    read: (block, into) => into.set(written.get(block) ?? bytes.subarray(block * BLOCK_BYTES, (block + 1) * BLOCK_BYTES)),
  };
  const expected = base();
  for (const [block, value] of [[1, 0x5a], [EXTENT_BLOCKS * 3 + 1, 0x5b], [7, 0x77], [BLOCKS - 1, 0x78]])
    expected.fill(value, block * BLOCK_BYTES, (block + 1) * BLOCK_BYTES);
  assert.deepEqual(diskImage(source), expected);
});

test("a directory with more names than a pass can leave is refused without reading the rest", async () => {
  const storage = new MemoryStorage();
  await reopen(storage);
  const limit = 2 * Math.ceil(BLOCKS / EXTENT_BLOCKS) + 1 + FOREIGN_NAMES_MAX;
  for (let i = 1; i < limit; i++) storage.put(OVERLAY_DIRECTORY, `x${i}`, new Uint8Array(0));
  await (await reopen(storage)).store.close();
  storage.put(OVERLAY_DIRECTORY, "x0", new Uint8Array(0));
  await assertRefused(storage, new RegExp(`more than ${limit} names`));
  // A directory whose listing never ends is refused too.
  storage.endSession();
  const dir = await storage.directory(OVERLAY_DIRECTORY);
  const endless = {
    directory: async () => ({
      async *names() {
        for (let i = 0; ; i++) yield `y${i}`;
      },
      open: (name, create) => dir.open(name, create),
      remove: (name) => dir.remove(name),
    }),
  };
  await assert.rejects(BlockStore.open(endless, base(), DIGEST), /more than/);
});
