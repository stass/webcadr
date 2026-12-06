// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// State images on the real core (src/host/wasm.c lm_save_state,
// lm_load_state, lm_declare_base, lm_set_overlay) over the release disk in
// LM_REF: an image saved and loaded into a fresh core is the same state,
// and the two machines run on alike, as lm boot does from the same image
// when LM names it; an image of a persistent overlay loads only against
// that overlay at its write generation, and a refused load changes
// nothing; and, with the Listener checkpoint built (make web-checkpoint),
// the page's start: the Listener's screen is the pinned one, and a
// checkpoint taken over the saved disk resumes after kill-and-reload.
// Skipped when LM_REF holds no release disk.

import assert from "node:assert/strict";
import { execFileSync } from "node:child_process";
import { createHash } from "node:crypto";
import { existsSync, mkdtempSync, readFileSync, writeFileSync } from "node:fs";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { test } from "node:test";
import { BlockStore, OVERLAY_DIRECTORY, WriteBehind } from "../../web/block-store.ts";
import { Checkpointer, CheckpointSlots, resume } from "../../web/checkpoint.ts";
import { BLOCK_BYTES, coreDisk, CoreError, createInteractive, declareBase, loadState, NO_DOWNLOADS, place, readCString, saveState,
  setOverlay } from "../../web/core.ts";
import { codeFile } from "./code-names.mjs";
import { MemoryStorage } from "./memory-storage.mjs";

const diskPath = join(process.env.LM_REF ?? "", "disk-sys-100-0.img");
const skip = process.env.LM_REF === undefined || !existsSync(diskPath) ? "LM_REF holds no release disk" : false;
const web = process.env.WEB_BUILD ?? "build/web";
const module = () => readFileSync(codeFile(web, "lm-core.wasm"));
const PROM = "tests/fixtures/100/microload/promh.mcr";
const pin = JSON.parse(readFileSync("web/listener-checkpoint.json", "utf8"));
const listenerPath = join(web, "assets", pin.file);
const listenerSkip = skip || (existsSync(listenerPath) ? false : `${listenerPath} is not built (make web-checkpoint)`);

const disk = skip ? new Uint8Array(0) : readFileSync(diskPath);
const sha256 = (bytes) => createHash("sha256").update(bytes).digest();

/* A machine under deterministic time with no log, its overlay holding the whole disk from writeGeneration. */
async function deterministic(writeGeneration = 0n) {
  let core;
  const read = (block, n, dst) => {
    new Uint8Array(core.memory.buffer, dst >>> 0, n * BLOCK_BYTES).set(disk.subarray(block * BLOCK_BYTES, (block + n) * BLOCK_BYTES));
    return 0;
  };
  ({ exports: core } = (await WebAssembly.instantiate(module(), { lm_host: { disk_read: read, time_of_day: () => 0n, ...NO_DOWNLOADS } })).instance);
  const prom = readFileSync(PROM);
  const blocks = disk.length / BLOCK_BYTES;
  assert.ok(core.lm_create(place(core, prom), prom.length, blocks, 0, 0, blocks, writeGeneration),
    readCString(core.memory, core.lm_error() >>> 0));
  return core;
}

test("an image saved and loaded into a fresh core is the same state, and both run on alike, as lm boot does", { skip },
  async () => {
    const first = await deterministic();
    first.lm_run(1_000_000n, 0n);
    const image = saveState(first);

    const second = await deterministic();
    declareBase(second, sha256(disk));
    loadState(second, image);
    assert.deepEqual(saveState(second), image, "the identity the first save hashed is the one declared");
    assert.equal(second.lm_steps(), first.lm_steps());
    first.lm_run(500_000n, 0n);
    second.lm_run(500_000n, 0n);
    const after = saveState(first);
    assert.deepEqual(saveState(second), after);

    if (process.env.LM === undefined) return;
    const dir = mkdtempSync(join(tmpdir(), "checkpoint-core-"));
    writeFileSync(join(dir, "in.state"), image);
    execFileSync(process.env.LM, ["boot", "--steps", "500000", "--load-state", join(dir, "in.state"),
      "--save-state", join(dir, "out.state"), PROM, diskPath], { stdio: "ignore" });
    assert.deepEqual(readFileSync(join(dir, "out.state")), Buffer.from(after), "lm boot from the same image");
  });

test("an image of a persistent overlay loads only against that overlay at its generation; a refusal changes nothing",
  { skip }, async () => {
    const id = new Uint8Array(16).fill(0xa5);
    const saver = await deterministic(7n);
    declareBase(saver, sha256(disk));
    setOverlay(saver, id);
    saver.lm_run(200_000n, 0n);
    const generation = saver.lm_disk_write_generation();
    const image = saveState(saver);

    const refused = async (writeGeneration, overlay) => {
      const core = await deterministic(writeGeneration);
      declareBase(core, sha256(disk));
      if (overlay !== null) setOverlay(core, overlay);
      const before = saveState(core);
      assert.throws(() => loadState(core, image), (e) => e instanceof CoreError && /overlay-generation/.test(e.message));
      assert.deepEqual(saveState(core), before);
    };
    await refused(generation + 1n, id);
    await refused(generation, new Uint8Array(16).fill(0x5a));
    await refused(generation, null);

    const core = await deterministic(generation);
    declareBase(core, sha256(disk));
    setOverlay(core, id);
    loadState(core, image);
    assert.deepEqual(saveState(core), image);
    assert.throws(() => setOverlay(core, new Uint8Array(16)), /identifier is zero/);
    const other = disk.slice(0, 32);
    const wrongBase = await deterministic(generation);
    declareBase(wrongBase, sha256(other));
    setOverlay(wrongBase, id);
    assert.throws(() => loadState(wrongBase, image), /disk-other/);
    assert.throws(() => loadState(wrongBase, image.subarray(0, image.length - 1)), /refused/);
  });

test("the release disk starts at the Listener, and a checkpoint over its saved disk resumes after kill-and-reload",
  { skip: listenerSkip }, async () => {
    const listener = readFileSync(listenerPath);
    assert.equal(createHash("sha256").update(listener).digest("hex"), pin.sha256);
    const storage = new MemoryStorage();
    const notices = [];

    const start = async () => {
      storage.endSession();
      const base = new Uint8Array(disk); /* a copy: Buffer.slice would share the bytes the store writes */
      const store = await BlockStore.open(storage, base, sha256(disk));
      const core = await createInteractive(module(), readFileSync(PROM), base, store.generation);
      declareBase(core, sha256(disk));
      const slots = new CheckpointSlots(await storage.directory(OVERLAY_DIRECTORY));
      const point = await resume({
        core: { setOverlay: (id) => setOverlay(core, id), loadState: (image) => loadState(core, image) },
        saved: { id: store.id, generation: store.generation, slots },
        listener: async () => listener,
        coldBoot: false,
        notice: (text) => notices.push(text),
      });
      const writer = new WriteBehind(store, coreDisk(core, base), (text) => notices.push(text));
      const checkpointer = new Checkpointer({ writer, slots, save: () => saveState(core), report: (t) => notices.push(t),
        origin: "power-on", clock: () => 0 });
      return { core, point, checkpointer, store };
    };

    const first = await start();
    assert.equal(first.point, "listener");
    const screen = new Uint8Array(first.core.memory.buffer, first.core.lm_screen() >>> 0, first.core.lm_screen_size() >>> 0);
    assert.equal(createHash("sha256").update(screen).digest("hex"), pin.screen_sha256, "the pinned Listener screen");
    /* Taken after (si:setup-cpt) (design.md 11.2): mode bits 3-0 are 14 octal, the frame interrupt enabled and black on white. */
    assert.equal(first.core.lm_tv_mode() & 0o17, 0o14, "TV mode bits 3 and 2 set, 1 and 0 clear");
    first.core.lm_run(100_000n, 0n);
    await first.checkpointer.take();
    const checkpoint = saveState(first.core);
    assert.deepEqual(notices, []);
    assert.equal(first.store.generation, first.core.lm_disk_write_generation());
    /* Killed: nothing is closed, and every write the tab made stays. */
    storage.restart("keep");

    const second = await start();
    assert.equal(second.point, "checkpoint", notices.join("; "));
    assert.deepEqual(notices, []);
    assert.deepEqual(saveState(second.core), checkpoint);
  });
