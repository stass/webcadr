// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// Host checkpoints (web/checkpoint.ts) over the in-memory storage and a
// scripted machine whose image names the overlay and write generation it
// was saved at, and whose load refuses another, as the core's does: the
// slots' alternation and their refusal of a torn or foreign slot after a
// crash at every step; a checkpoint pairs with the write-behind pass it
// starts, and one whose pass fails is answered and leaves the machine
// running; a session save holds the run loop until it is stored, and
// releases it when it is not; the start point resume chooses; and kill-and-reload, which
// resumes the checkpoint over the saved disk, or cold boots once the disk
// has moved past it. tests/web/checkpoint-core.test.mjs runs the real core.
//
//   node --test tests/web/

import assert from "node:assert/strict";
import { test } from "node:test";
import { BlockStore, crc32, EXTENT_BLOCKS, OVERLAY_DIRECTORY, WriteBehind } from "../../web/block-store.ts";
import { CHECKPOINT_FILES, CHECKPOINT_MAX_BYTES, CHECKPOINT_MS, Checkpointer, CheckpointSlots, holdAndTake, QUIET_MS, RECORD_FILE, resume,
  resumedNote, sessionOrigin, startedText, SLOT_HEADER_BYTES } from "../../web/checkpoint.ts";
import { BLOCK_BYTES } from "../../web/core.ts";
import { CRASH_MODES, MemoryStorage } from "./memory-storage.mjs";

const BLOCKS = 2 * EXTENT_BLOCKS;
const DIGEST = new Uint8Array(32).fill(3);

/* A disk the scripted machine writes: its write generation counts block writes, as the core's does. */
class Disk {
  constructor(bytes, generation) {
    this.bytes = bytes;
    this.gen = generation;
    this.dirty = new Set();
    this.blocks = bytes.length / BLOCK_BYTES;
  }

  write(block, value) {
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

/*
 * The machine: its state is a counter. An image records the counter, the
 * overlay named and the disk's generation, or the blocks themselves when
 * no overlay is named; a load refuses an image of another overlay or
 * generation, and one with blocks once an overlay is named, as
 * lm_load_state does.
 */
class Machine {
  state = 0;
  overlay = null;
  calls = [];

  constructor(disk) {
    this.disk = disk;
  }

  setOverlay(id) {
    this.calls.push("overlay");
    this.overlay = Buffer.from(id).toString("hex");
  }

  save() {
    return new TextEncoder().encode(JSON.stringify({ state: this.state, overlay: this.overlay,
      generation: String(this.disk.generation()) }));
  }

  loadState(image) {
    const saved = JSON.parse(new TextDecoder().decode(image));
    if (saved.overlay !== this.overlay || (saved.overlay !== null && BigInt(saved.generation) !== this.disk.generation()))
      throw new Error("the state image is refused: overlay-generation");
    this.calls.push("load");
    this.state = saved.state;
  }
}

const bytesOf = (text) => new TextEncoder().encode(text);

test("the newer whole slot is current, and slots are written alternately", async () => {
  const storage = new MemoryStorage();
  const dir = await storage.directory(OVERLAY_DIRECTORY);
  const slots = new CheckpointSlots(dir);
  assert.equal(await slots.read(), null);
  await slots.write(bytesOf("one"));
  await slots.write(bytesOf("two"));
  assert.deepEqual(await new CheckpointSlots(dir).read(), bytesOf("two"));
  const again = new CheckpointSlots(dir);
  await again.read();
  await again.write(bytesOf("three"));
  assert.deepEqual(await new CheckpointSlots(dir).read(), bytesOf("three"));
  assert.deepEqual([...storage.dirs.get(OVERLAY_DIRECTORY).keys()].sort(), [...CHECKPOINT_FILES].sort());
});

test("a write cut short at any step, in any crash mode, leaves the previous checkpoint or the new one whole", async () => {
  for (const mode of CRASH_MODES) {
    for (let k = 1; ; k++) {
      const storage = new MemoryStorage();
      const slots = new CheckpointSlots(await storage.directory(OVERLAY_DIRECTORY));
      await slots.write(bytesOf("previous checkpoint"));
      storage.steps = 0;
      storage.crashAt = k;
      let crashed = false;
      await slots.write(bytesOf("the next checkpoint, longer")).catch(() => (crashed = true));
      storage.restart(mode);
      const read = new TextDecoder().decode(await new CheckpointSlots(await storage.directory(OVERLAY_DIRECTORY)).read());
      if (!crashed) {
        assert.equal(read, "the next checkpoint, longer");
        break;
      }
      assert.ok(["previous checkpoint", "the next checkpoint, longer"].includes(read), `${mode} at step ${k}: ${read}`);
    }
  }
});

test("a slot that is torn, foreign, oversized or of another size than its header says is refused", async () => {
  const storage = new MemoryStorage();
  const dir = await storage.directory(OVERLAY_DIRECTORY);
  const slots = new CheckpointSlots(dir);
  await slots.write(bytesOf("an image"));
  const good = storage.dirs.get(OVERLAY_DIRECTORY).get(CHECKPOINT_FILES[1]).bytes;
  const variants = {
    magic: (b) => { b[0] ^= 1; },
    "header CRC": (b) => { b[9] ^= 1; },
    "image CRC": (b) => { b[SLOT_HEADER_BYTES] ^= 1; },
    "short file": (b) => b.subarray(0, b.length - 1),
    "long file": (b) => Uint8Array.of(...b, 0),
    "oversized header": (b) => {
      const view = new DataView(b.buffer, b.byteOffset);
      view.setUint32(16, CHECKPOINT_MAX_BYTES + 1, true);
      view.setUint32(28, crc32(b.subarray(0, 28)), true);
    },
  };
  for (const [name, change] of Object.entries(variants)) {
    const bytes = good.slice();
    const changed = change(bytes) ?? bytes;
    const fresh = new MemoryStorage();
    const freshDir = await fresh.directory(OVERLAY_DIRECTORY);
    fresh.put(OVERLAY_DIRECTORY, CHECKPOINT_FILES[1], changed);
    assert.equal(await new CheckpointSlots(freshDir).read(), null, name);
  }
  await assert.rejects(slots.write(new Uint8Array(0)), /is not from 1/);
});

/* A session over storage: the saved disk opened over a fresh base, the machine at the saved generation, a checkpointer. */
async function session(storage, { reports = [] } = {}) {
  storage.endSession();
  const store = await BlockStore.open(storage, new Uint8Array(BLOCKS * BLOCK_BYTES), DIGEST);
  const disk = new Disk(new Uint8Array(BLOCKS * BLOCK_BYTES), store.generation);
  const machine = new Machine(disk);
  const slots = new CheckpointSlots(await storage.directory(OVERLAY_DIRECTORY));
  const writer = new WriteBehind(store, disk, (text) => reports.push(text));
  const checkpointer = new Checkpointer({ writer, slots, save: () => machine.save(), report: (text) => reports.push(text),
    origin: "power-on", clock: () => 0 });
  return { store, disk, machine, slots, writer, checkpointer, reports };
}

test("a checkpoint lands only after the pass that saves its disk, so the two name one state", async () => {
  const storage = new MemoryStorage();
  const s = await session(storage);
  s.machine.setOverlay(s.store.id);
  s.disk.write(1, 0x11);
  s.disk.write(EXTENT_BLOCKS + 2, 0x22);
  s.machine.state = 41;
  assert.deepEqual(await s.checkpointer.take(), { saved: true });
  assert.equal(s.store.generation, 2n);
  const image = JSON.parse(new TextDecoder().decode(await new CheckpointSlots(await storage.directory(OVERLAY_DIRECTORY)).read()));
  assert.deepEqual(image, { state: 41, overlay: Buffer.from(s.store.id).toString("hex"), generation: "2" });
  assert.deepEqual(s.reports, []);
});

test("a checkpoint whose pass fails is answered as the storage's failure, writes no slot and leaves the machine running", async () => {
  const storage = new MemoryStorage();
  const s = await session(storage);
  s.machine.setOverlay(s.store.id);
  storage.failWrite = (name) => name.startsWith("e");
  s.disk.write(3, 0x33);
  const failed = await s.checkpointer.take();
  assert.equal(failed.saved, false);
  assert.equal(failed.refused, false, "a failed pass is the storage's, not the core's refusal");
  assert.match(failed.reason, /./);
  assert.equal(await s.slots.read(), null);
  assert.equal(s.reports.length, 1, "take() leaves telling the user to its caller");
  assert.match(s.reports[0], /changes are no longer saved/);
  await s.checkpointer.take();
  assert.equal(s.reports.length, 1, "the writer reports its failure once");
  s.machine.state++;
});

test("a refused save is answered as the core's refusal, a periodic one is reported, and the disk is still saved", async () => {
  const storage = new MemoryStorage();
  const s = await session(storage);
  let now = 0;
  const checkpointer = new Checkpointer({ writer: s.writer, slots: s.slots, origin: "power-on", clock: () => now,
    save: () => { throw new Error("the state is not saved: stopped"); }, report: (text) => s.reports.push(text) });
  s.disk.write(3, 0x33);
  const refused = await checkpointer.take();
  assert.deepEqual(refused, { saved: false, refused: true, reason: "the state is not saved: stopped" });
  assert.deepEqual(s.reports, []);
  now = CHECKPOINT_MS;
  checkpointer.sliceEnded();
  await checkpointer.close();
  assert.equal(s.reports.length, 1);
  assert.match(s.reports[0], /not checkpointed.*stopped/);
  assert.equal(await s.slots.read(), null);
});

test("checkpoints are taken every CHECKPOINT_MS of slices after the last, one at a time, those asked for meanwhile once after, and none after close", async () => {
  const storage = new MemoryStorage();
  const s = await session(storage);
  let saves = 0;
  let now = 1000;
  const checkpointer = new Checkpointer({ writer: s.writer, slots: s.slots, origin: "power-on", clock: () => now,
    report: (text) => s.reports.push(text), save: () => { saves++; return s.machine.save(); } });
  now += CHECKPOINT_MS - 1;
  checkpointer.sliceEnded();
  assert.equal(saves, 0);
  const first = checkpointer.take();
  const next = checkpointer.take();
  assert.equal(checkpointer.take(), next, "the callers meanwhile share one next checkpoint");
  assert.equal(saves, 1, "one runs");
  await Promise.all([first, next]);
  assert.equal(saves, 2);
  now += CHECKPOINT_MS - 1;
  checkpointer.sliceEnded();
  assert.equal(saves, 2, "the interval restarts at the last checkpoint asked for");
  now += 1;
  checkpointer.sliceEnded();
  assert.equal(saves, 3, "the slice took one");
  checkpointer.sliceEnded();
  await checkpointer.take();
  assert.equal(saves, 4, "and one after it for the caller");
  await checkpointer.close();
  await checkpointer.take();
  now += CHECKPOINT_MS;
  checkpointer.sliceEnded();
  assert.equal(saves, 4);
  assert.deepEqual(s.reports, []);
});

/* A checkpointer over session s on the clock c.now, counting in c.saves the images it takes (save in place of the machine's). */
function counted(s, { save = () => s.machine.save() } = {}) {
  const c = { now: 1000, saves: 0 };
  c.checkpointer = new Checkpointer({ writer: s.writer, slots: s.slots, origin: "power-on", clock: () => c.now,
    report: (text) => s.reports.push(text), save: () => { c.saves++; return save(); } });
  /* Advances the clock by ms and ends a slice. */
  c.slice = (ms) => {
    c.now += ms;
    c.checkpointer.sliceEnded();
  };
  return c;
}

test("a disk written and then quiet for QUIET_MS of slices takes one checkpoint, at the generation written", async () => {
  const storage = new MemoryStorage();
  const s = await session(storage);
  s.machine.setOverlay(s.store.id);
  const c = counted(s);
  c.slice(100);
  s.disk.write(1, 0x11);
  s.disk.write(2, 0x22);
  c.slice(100);
  c.slice(QUIET_MS - 1);
  assert.equal(c.saves, 0, "not quiet for QUIET_MS yet");
  c.slice(1);
  assert.equal(c.saves, 1);
  await c.checkpointer.close();
  const image = JSON.parse(new TextDecoder().decode(await s.slots.read()));
  assert.equal(image.generation, "2");
  assert.equal(s.store.generation, 2n);
  assert.deepEqual(s.reports, []);
});

test("a quiet disk takes no second checkpoint for the generation it took one at", async () => {
  const storage = new MemoryStorage();
  const s = await session(storage);
  const c = counted(s);
  s.disk.write(1, 0x11);
  c.slice(100);
  c.slice(QUIET_MS);
  assert.equal(c.saves, 1);
  for (let t = 0; t < 20; t++) c.slice(QUIET_MS);
  assert.equal(c.saves, 1);
  await c.checkpointer.close();
});

test("a disk that keeps changing takes no checkpoint until it is quiet for QUIET_MS", async () => {
  const storage = new MemoryStorage();
  const s = await session(storage);
  const c = counted(s);
  for (let t = 0; t < 20; t++) {
    s.disk.write(t % BLOCKS, t);
    c.slice(QUIET_MS - 1);
  }
  assert.equal(c.saves, 0, "the collector's writes are left to the periodic checkpoint");
  c.slice(QUIET_MS - 1);
  assert.equal(c.saves, 0, "quiet from the slice that saw the last write");
  c.slice(1);
  assert.equal(c.saves, 1);
  await c.checkpointer.close();
});

test("a disk not written takes no checkpoint before the periodic one", async () => {
  const storage = new MemoryStorage();
  const s = await session(storage);
  const c = counted(s);
  for (let t = QUIET_MS; t < CHECKPOINT_MS; t += QUIET_MS) c.slice(QUIET_MS);
  assert.equal(c.saves, 0);
  c.slice(QUIET_MS);
  assert.equal(c.saves, 1, "the periodic checkpoint");
  await c.checkpointer.close();
});

test("a quiet checkpoint that is not stored is reported as a periodic one is, and not retried until the disk changes again", async () => {
  const storage = new MemoryStorage();
  const s = await session(storage);
  const c = counted(s, { save: () => { throw new Error("the state is not saved: stopped"); } });
  s.disk.write(1, 0x11);
  c.slice(100);
  c.slice(QUIET_MS);
  await new Promise(setImmediate);
  assert.equal(c.saves, 1);
  assert.equal(s.reports.length, 1);
  assert.match(s.reports[0], /not checkpointed.*stopped/);
  for (let t = 0; t < 4; t++) c.slice(QUIET_MS);
  assert.equal(c.saves, 1);
  s.disk.write(2, 0x22);
  c.slice(100);
  c.slice(QUIET_MS);
  await c.checkpointer.close();
  assert.equal(c.saves, 2);
  assert.equal(s.reports.length, 2);
  assert.equal(await s.slots.read(), null);
});

test("the machine takes no checkpoint by itself once a failed pass has stopped the saved disk", async () => {
  const storage = new MemoryStorage();
  const s = await session(storage);
  storage.failWrite = (name) => name.startsWith("e");
  s.disk.write(1, 0x11);
  assert.equal((await s.checkpointer.take()).saved, false);
  assert.equal(s.reports.length, 1, "the writer's one report");
  const c = counted(s);
  s.disk.write(2, 0x22);
  c.slice(100);
  c.slice(QUIET_MS);
  c.slice(CHECKPOINT_MS);
  await c.checkpointer.close();
  assert.equal(c.saves, 0);
  assert.equal(s.reports.length, 1);
});

/* A run loop that records its hold and release (web/machine.ts RunLoop). */
function fakeLoop() {
  const loop = { calls: [] };
  loop.hold = () => loop.calls.push("hold");
  loop.release = () => loop.calls.push("release");
  return loop;
}

test("a session save holds the loop before the image is taken and keeps it held once stored", async () => {
  const storage = new MemoryStorage();
  const s = await session(storage);
  s.machine.setOverlay(s.store.id);
  const loop = fakeLoop();
  const checkpointer = { take: () => (loop.calls.push("take"), s.checkpointer.take()) };
  assert.deepEqual(await holdAndTake(loop, checkpointer), { saved: true });
  assert.deepEqual(loop.calls, ["hold", "take"]);
  assert.notEqual(await s.slots.read(), null);
});

test("a session save that is not stored releases the loop and answers why", async () => {
  const storage = new MemoryStorage();
  const s = await session(storage);
  s.machine.setOverlay(s.store.id);
  storage.failWrite = (name) => name.startsWith("e");
  s.disk.write(3, 0x33);
  const loop = fakeLoop();
  const failed = await holdAndTake(loop, s.checkpointer);
  assert.equal(failed.saved, false);
  assert.equal(failed.refused, false);
  assert.deepEqual(loop.calls, ["hold", "release"]);
  const refusing = fakeLoop();
  const refused = await holdAndTake(refusing, { take: async () => ({ saved: false, refused: true, reason: "busy" }) });
  assert.deepEqual(refused, { saved: false, refused: true, reason: "busy" });
  assert.deepEqual(refusing.calls, ["hold", "release"]);
});

/* The resume options for a machine, with the notices kept. */
function options(machine, more) {
  const notices = [];
  return { notices, options: { core: machine, saved: undefined, listener: undefined, coldBoot: false,
    notice: (text) => notices.push(text), ...more } };
}

test("resume chooses the saved checkpoint, then the Listener for a disk with no saved overlay, then power-on", async () => {
  const storage = new MemoryStorage();
  const s = await session(storage);
  s.machine.setOverlay(s.store.id);
  s.disk.write(0, 1);
  s.machine.state = 7;
  await s.checkpointer.take();

  const resumed = new Machine(new Disk(new Uint8Array(0), 1n));
  const saved = { id: s.store.id, generation: 1n, slots: s.slots };
  const listener = async () => { throw new Error("not to be fetched"); };
  let r = options(resumed, { saved, listener });
  assert.equal(await resume(r.options), "checkpoint");
  assert.equal(resumed.state, 7);
  assert.deepEqual(resumed.calls, ["overlay", "load", "overlay"]);
  assert.deepEqual(r.notices, []);

  const cold = new Machine(new Disk(new Uint8Array(0), 1n));
  r = options(cold, { saved, listener, coldBoot: true });
  assert.equal(await resume(r.options), "power-on");
  assert.deepEqual(cold.calls, ["overlay"]);

  const fresh = new Machine(new Disk(new Uint8Array(0), 0n));
  const shipped = new Machine(new Disk(new Uint8Array(0), 0n));
  shipped.state = 99;
  r = options(fresh, { saved: { ...saved, generation: 0n }, listener: async () => shipped.save() });
  assert.equal(await resume(r.options), "listener");
  assert.equal(fresh.state, 99);
  assert.deepEqual(fresh.calls, ["load", "overlay"], "the Listener loads before the overlay is named");

  const memoryOnly = new Machine(new Disk(new Uint8Array(0), 0n));
  r = options(memoryOnly, { listener: async () => shipped.save() });
  assert.equal(await resume(r.options), "listener");
  assert.deepEqual(memoryOnly.calls, ["load"]);

  r = options(new Machine(new Disk(new Uint8Array(0), 0n)), {});
  assert.equal(await resume(r.options), "power-on");
  assert.deepEqual(r.notices, []);
});

test("a refused, missing or unreadable checkpoint, or a Listener that does not load, cold boots with a notice", async () => {
  const storage = new MemoryStorage();
  const s = await session(storage);
  s.machine.setOverlay(s.store.id);
  s.disk.write(0, 1);
  await s.checkpointer.take();

  const moved = new Machine(new Disk(new Uint8Array(0), 2n));
  let r = options(moved, { saved: { id: s.store.id, generation: 2n, slots: s.slots } });
  assert.equal(await resume(r.options), "power-on");
  assert.match(r.notices[0], /not resumed \(the state image is refused: overlay-generation\), so the machine cold boots/);
  assert.equal(moved.state, 0);

  const empty = new CheckpointSlots(await new MemoryStorage().directory(OVERLAY_DIRECTORY));
  r = options(new Machine(new Disk(new Uint8Array(0), 1n)), { saved: { id: s.store.id, generation: 1n, slots: empty } });
  assert.equal(await resume(r.options), "power-on");
  assert.match(r.notices[0], /has no checkpoint/);

  const broken = { read: async () => { throw new DOMException("gone", "NotReadableError"); } };
  r = options(new Machine(new Disk(new Uint8Array(0), 1n)), { saved: { id: s.store.id, generation: 1n, slots: broken } });
  assert.equal(await resume(r.options), "power-on");
  assert.match(r.notices[0], /not resumed \(gone\)/);

  r = options(new Machine(new Disk(new Uint8Array(0), 0n)), { listener: async () => { throw new Error("404 Not Found"); } });
  assert.equal(await resume(r.options), "power-on");
  assert.match(r.notices[0], /Listener checkpoint is not used \(404 Not Found\)/);
});

test("kill-and-reload resumes the checkpoint, and cold boots once the saved disk has moved past it", async () => {
  const storage = new MemoryStorage();
  const first = await session(storage);
  first.machine.setOverlay(first.store.id);
  first.disk.write(5, 0x55);
  first.machine.state = 1234;
  await first.checkpointer.take();
  /* Killed: nothing is closed. */
  storage.restart("keep");

  let second = await session(storage);
  let r = options(second.machine, { saved: { id: second.store.id, generation: second.store.generation, slots: second.slots } });
  assert.equal(await resume(r.options), "checkpoint");
  assert.equal(second.machine.state, 1234);
  assert.deepEqual(r.notices, []);

  /* The guest writes, the write-behind saves it, and the tab is killed before the next checkpoint. */
  second.disk.write(6, 0x66);
  await second.writer.saveWith(() => undefined);
  storage.restart("keep");
  const third = await session(storage);
  r = options(third.machine, { saved: { id: third.store.id, generation: third.store.generation, slots: third.slots } });
  assert.equal(await resume(r.options), "power-on");
  assert.match(r.notices[0], /overlay-generation/);
  assert.equal(third.machine.state, 0);
});

/* The blocks the shipped Listener's image holds, written by its build: loading it leaves the disk this far ahead of a fresh overlay. */
const LISTENER_BLOCKS = 3;

/*
 * A start as the worker makes one (web/worker.ts): the saved disk opened,
 * resume with the shipped Listener on offer, the write-behind and a
 * checkpointer, told the machine starts before its first slice. slice(ms)
 * moves the clock and ends a slice for both, as the worker's sliceEnded
 * does.
 */
async function start(storage) {
  storage.endSession();
  const store = await BlockStore.open(storage, new Uint8Array(BLOCKS * BLOCK_BYTES), DIGEST);
  const disk = new Disk(new Uint8Array(BLOCKS * BLOCK_BYTES), store.generation);
  const machine = new Machine(disk);
  const slots = new CheckpointSlots(await storage.directory(OVERLAY_DIRECTORY));
  const shipped = new Machine(new Disk(new Uint8Array(0), 0n));
  shipped.state = 99;
  const r = options(machine, { saved: { id: store.id, generation: store.generation, slots },
    listener: async () => shipped.save() });
  const from = await resume(r.options);
  if (from === "listener") for (let b = 0; b < LISTENER_BLOCKS; b++) disk.write(b, 0x40 + b);
  const s = { store, disk, machine, slots, reports: [], notices: r.notices, from };
  s.writer = new WriteBehind(store, disk, (text) => s.reports.push(text));
  const c = counted(s);
  s.checkpointer = c.checkpointer;
  s.saves = () => c.saves;
  s.slice = (ms) => {
    c.now += ms;
    s.writer.sliceEnded(c.now);
    c.checkpointer.sliceEnded();
  };
  c.checkpointer.started();
  return s;
}

test("a session started from the shipped Listener is checkpointed before its first slice, so a reload after typing resumes it, not a cold boot", async () => {
  const storage = new MemoryStorage();
  const first = await start(storage);
  assert.equal(first.from, "listener");
  assert.equal(first.saves(), 1, "checkpointed before any slice");
  /* The user types for three seconds, which writes nothing; the page is hidden and the tab reloads. */
  for (let t = 0; t < 30; t++) first.slice(100);
  first.writer.tick();
  await first.checkpointer.close();
  await first.store.idle();
  assert.equal(first.store.generation, BigInt(LISTENER_BLOCKS));
  storage.restart("keep");
  const second = await start(storage);
  assert.equal(second.from, "checkpoint");
  assert.equal(second.machine.state, 99);
  assert.deepEqual(second.notices, []);
  assert.deepEqual(first.reports, []);
});

test("a resumed session, level with its saved disk, takes no checkpoint at the start", async () => {
  const storage = new MemoryStorage();
  const first = await start(storage);
  await first.checkpointer.close();
  storage.restart("keep");
  const second = await start(storage);
  assert.equal(second.from, "checkpoint");
  assert.equal(second.saves(), 0);
  await second.checkpointer.close();
});

test("writes the guest makes during a checkpoint's pass are saved after it, with no slice to tick", async () => {
  const storage = new MemoryStorage();
  const s = await session(storage);
  s.machine.setOverlay(s.store.id);
  s.disk.write(1, 0x11);
  const taking = s.checkpointer.take();
  /* The pass has copied the disk at generation 1; the guest writes once more and stops. */
  await Promise.resolve();
  s.disk.write(2, 0x22);
  await taking;
  for (let i = 0; i < 10 && (s.store.busy || s.store.generation !== 2n); i++) await s.store.idle();
  assert.equal(s.store.generation, 2n);
});

test("a session that wrote no slot before its first checkpoint still writes the newest one", async () => {
  const storage = new MemoryStorage();
  const first = await session(storage);
  for (const state of [1, 2, 3]) {
    first.machine.state = state;
    await first.checkpointer.take();
  }
  const cold = await session(storage);
  cold.machine.state = 4;
  await cold.checkpointer.take();
  storage.endSession();
  const image = await new CheckpointSlots(await storage.directory(OVERLAY_DIRECTORY)).read();
  assert.equal(JSON.parse(new TextDecoder().decode(image)).state, 4);
});

test("a slot whose sequence number belongs to the other file is refused", async () => {
  const storage = new MemoryStorage();
  const dir = await storage.directory(OVERLAY_DIRECTORY);
  await new CheckpointSlots(dir).write(bytesOf("one"));
  const files = storage.dirs.get(OVERLAY_DIRECTORY);
  files.set(CHECKPOINT_FILES[0], files.get(CHECKPOINT_FILES[1]));
  files.delete(CHECKPOINT_FILES[1]);
  assert.equal(await new CheckpointSlots(dir).read(), null);
});

test("a checkpoint asked for while one runs is taken after it, so a save after a guest's write is not left with the older one", async () => {
  const storage = new MemoryStorage();
  const s = await session(storage);
  s.machine.setOverlay(s.store.id);
  s.disk.write(1, 0x11);
  const periodic = s.checkpointer.take();
  /* The periodic pass has copied the disk at generation 1; the guest writes, then the page saves the session. */
  await Promise.resolve();
  s.disk.write(2, 0x22);
  s.machine.state = 7;
  await s.checkpointer.take();
  await periodic;
  const image = JSON.parse(new TextDecoder().decode(await s.slots.read()));
  assert.equal(image.generation, String(s.store.generation));
  assert.equal(image.generation, "2");
  assert.equal(image.state, 7);
});

const SHIPPED = "a".repeat(64);
const OLDER = "b".repeat(64);
const day = (ms) => `day ${ms}`;
const RESET = "Reset discards it and starts a fresh machine";

test("the start notice names the shipped checkpoint, power-on, or the saved session, its date and an older page", () => {
  assert.match(startedText("listener", null, SHIPPED, day), /^the machine starts from the shipped Listener checkpoint/);
  assert.equal(startedText("power-on", null, SHIPPED, day), "the machine cold boots from power-on");
  assert.equal(startedText("checkpoint", { origin: SHIPPED, savedAt: 5 }, SHIPPED, day),
    `the machine resumes your saved session of day 5; ${RESET}`);
  assert.equal(resumedNote({ origin: SHIPPED, savedAt: 5 }, SHIPPED, day), "your saved session of day 5");
  assert.equal(resumedNote({ origin: "power-on", savedAt: 6 }, SHIPPED, day), "your saved session of day 6");
  for (const origin of [OLDER, "unknown"])
    assert.equal(resumedNote({ origin, savedAt: 7 }, SHIPPED, day), "your saved session of day 7, made by an older page", origin);
  assert.equal(resumedNote(null, SHIPPED, day), "your saved session, made by an older page");
});

test("a session's origin is its shipped checkpoint, power-on, or the resumed checkpoint's", () => {
  assert.equal(sessionOrigin("listener", null, SHIPPED), SHIPPED);
  assert.equal(sessionOrigin("power-on", { origin: OLDER, savedAt: 1 }, SHIPPED), "power-on");
  assert.equal(sessionOrigin("checkpoint", { origin: OLDER, savedAt: 1 }, SHIPPED), OLDER);
  assert.equal(sessionOrigin("checkpoint", null, SHIPPED), "unknown");
});

test("a checkpoint writes its session record, and a missing or malformed record reads as absent", async () => {
  const storage = new MemoryStorage();
  const s = await session(storage);
  assert.equal(await s.slots.record(), null, "no record before the first checkpoint");
  const checkpointer = new Checkpointer({ writer: s.writer, slots: s.slots, save: () => s.machine.save(),
    report: (text) => s.reports.push(text), origin: SHIPPED, clock: () => 0 });
  const before = Date.now();
  s.machine.setOverlay(s.store.id);
  s.machine.state = 3;
  await checkpointer.take();
  assert.deepEqual(s.reports, []);
  const dir = await storage.directory(OVERLAY_DIRECTORY);
  const record = await new CheckpointSlots(dir).record();
  assert.equal(record.origin, SHIPPED);
  assert.ok(record.savedAt >= before && record.savedAt <= Date.now(), `savedAt ${record.savedAt}`);
  for (const text of ["not json", '{"origin":"x","savedAt":5}', '{"origin":"power-on","savedAt":-1}',
    '{"origin":"power-on"}', "[]", '{"origin":"power-on","savedAt":8640000000000001}',
    `{"origin":"power-on","savedAt":5,"pad":"${"x".repeat(256)}"}`]) {
    const file = await dir.open(RECORD_FILE, true);
    file.truncate(0);
    file.write(new TextEncoder().encode(text), { at: 0 });
    file.close();
    assert.equal(await new CheckpointSlots(dir).record(), null, text.slice(0, 40));
  }
});
