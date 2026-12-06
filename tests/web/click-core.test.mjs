// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// A click on the real core through the page's run loop (web/machine.ts),
// from the shipped Listener checkpoint, which has run (si:setup-cpt), so
// TRACK-MOUSE reads the switches at every 60 Hz frame (device contract
// 7.3). The browser can report a click's press and release together, as
// a tap or a short trackpad click does; the loop holds them a switch
// spacing of guest time apart, so a reading falls between them and the
// right button brings up the System menu. The host clock is fake: each
// chunk of lm_run takes 2 ms of it, so the guest's time is deterministic.
// Skipped when LM_REF holds no release disk or the checkpoint is not
// built (make web-checkpoint).

import assert from "node:assert/strict";
import { createHash } from "node:crypto";
import { existsSync, readFileSync } from "node:fs";
import { join } from "node:path";
import { test } from "node:test";
import { BlockStore, OVERLAY_DIRECTORY } from "../../web/block-store.ts";
import { CheckpointSlots, resume } from "../../web/checkpoint.ts";
import { createInteractive, declareBase, loadState, setOverlay } from "../../web/core.ts";
import { DEFAULT_OPTIONS, RunLoop } from "../../web/machine.ts";
import { LINE_WORDS } from "../../web/protocol.ts";
import { codeFile } from "./code-names.mjs";
import { MemoryStorage } from "./memory-storage.mjs";

const diskPath = join(process.env.LM_REF ?? "", "disk-sys-100-0.img");
const web = process.env.WEB_BUILD ?? "build/web";
const pin = JSON.parse(readFileSync("web/listener-checkpoint.json", "utf8"));
const listenerPath = join(web, "assets", pin.file);
const skip = process.env.LM_REF === undefined || !existsSync(diskPath) ? "LM_REF holds no release disk"
  : existsSync(listenerPath) ? false : `${listenerPath} is not built (make web-checkpoint)`;

const MS_PER_CHUNK = 2;
const WHO_LINE_TOP = 938;
const BAND = 14;

/* The run loop over the Listener checkpoint, with a fake clock and a scheduler the test pumps. */
async function listener() {
  const disk = readFileSync(diskPath);
  const sha256 = createHash("sha256").update(disk).digest();
  const storage = new MemoryStorage();
  const base = new Uint8Array(disk);
  const store = await BlockStore.open(storage, base, sha256);
  const core = await createInteractive(readFileSync(codeFile(web, "lm-core.wasm")),
    readFileSync("tests/fixtures/100/microload/promh.mcr"), base, store.generation);
  declareBase(core, sha256);
  const notices = [];
  const point = await resume({
    core: { setOverlay: (id) => setOverlay(core, id), loadState: (image) => loadState(core, image) },
    saved: { id: store.id, generation: store.generation, slots: new CheckpointSlots(await storage.directory(OVERLAY_DIRECTORY)) },
    listener: async () => readFileSync(listenerPath),
    coldBoot: false,
    notice: (text) => notices.push(text),
  });
  assert.equal(point, "listener");
  const clock = { t: 0 };
  const pending = [];
  const timed = { ...core, lm_run(steps, boundary) { clock.t += MS_PER_CHUNK; return core.lm_run(steps, boundary); } };
  let loop;
  const host = {
    now: () => clock.t,
    schedule: (_delay, fn) => pending.push(fn),
    status() {},
    frame: (frame) => loop.shown(frame.serial),
    notice: (text) => notices.push(text),
    stop: (report) => notices.push(`stopped: ${JSON.stringify(report, (_k, v) => (typeof v === "bigint" ? `${v}` : v))}`),
  };
  loop = new RunLoop(timed, host, DEFAULT_OPTIONS);
  loop.start();
  /* Runs slices until ms of the fake clock have passed. */
  const run = (ms) => { for (const end = clock.t + ms; clock.t < end && pending.length > 0;) pending.shift()(); };
  const screen = () => new Uint32Array(core.memory.buffer, core.lm_framebuffer() >>> 0, WHO_LINE_TOP * LINE_WORDS).slice();
  return { loop, run, screen, notices };
}

/* The bands of BAND rows above the who-line that differ between two screens' TV memory. */
function bandsChanged(a, b) {
  const size = BAND * LINE_WORDS;
  let changed = 0;
  for (let at = 0; at + size <= a.length; at += size)
    if (a.subarray(at, at + size).some((word, i) => word !== b[at + i])) changed++;
  return changed;
}

test("a right click whose press and release arrive together brings up the System menu", { skip, timeout: 600_000 }, async () => {
  const machine = await listener();
  machine.run(1000);
  machine.loop.input({ type: "mouse", dx: 200, dy: 200, switches: 0 });
  machine.run(300);
  const before = machine.screen();
  machine.loop.input({ type: "mouse", dx: 0, dy: 0, switches: 4 });
  machine.loop.input({ type: "mouse", dx: 0, dy: 0, switches: 0 });
  machine.run(2000);
  const changed = bandsChanged(before, machine.screen());
  assert.ok(changed >= 6, `the System menu: ${changed} bands changed`);
  assert.deepEqual(machine.notices, []);
});
