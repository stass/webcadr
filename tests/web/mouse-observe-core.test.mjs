// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// lm_mouse_observe on the real core (src/host/wasm.c), from the Listener
// checkpoint under interactive time, as the page starts: the seven words
// are A memory 115, 116, 117, 552, 553 and the board's 764104 and 764106
// words (profiles/100/evidence/mouse-position.md); the five A-memory words
// agree with the saved state image's AMEM section (docs/state-contract.md
// 2 and 3.3, decoded here independently of the core); reading them
// changes nothing, and once the guest has read the counters
// after a mouse event its 552 and 553 are the board's words. The pointer
// tracker (web/pointer.ts), in the worker's run loop, brings the arrow to
// each place on the real guest under the compiled microcode.
// Skipped when
// LM_REF holds no release disk or the checkpoint is not built.

import assert from "node:assert/strict";
import { createHash } from "node:crypto";
import { existsSync, readFileSync } from "node:fs";
import { join } from "node:path";
import { test } from "node:test";
import { createInteractive, declareBase, loadState, saveState } from "../../web/core.ts";
import { ASSETS } from "../../web/asset-manifest.ts";
import { DEFAULT_OPTIONS, RunLoop } from "../../web/machine.ts";
import { offerT1 } from "../../web/t1.ts";
import { codeFile } from "./code-names.mjs";

const diskPath = join(process.env.LM_REF ?? "", "disk-sys-100-0.img");
const web = process.env.WEB_BUILD ?? "build/web";
const pin = JSON.parse(readFileSync("web/listener-checkpoint.json", "utf8"));
const listenerPath = join(web, "assets", pin.file);
const t1Path = join(web, ASSETS.t1.path);
const skip = process.env.LM_REF === undefined || !existsSync(diskPath) ? "LM_REF holds no release disk"
  : existsSync(listenerPath) ? false : `${listenerPath} is not built (make web-checkpoint)`;
const PROM = "tests/fixtures/100/microload/promh.mcr";

/* A fixnum's value: the 25-bit pointer field, bit 24 its sign. */
const fixnum = (word) => ((word & 0x1ffffff) << 7) >> 7;

/* Where the five words live in A memory (octal; the evidence's Addresses). */
const A_MOUSE = [0o115, 0o116, 0o117, 0o552, 0o553];

/*
 * The A-memory words a state image holds at the given addresses: a
 * 32-byte file header, then sections of a 16-byte header (4-byte tag,
 * u32 reserved, u64 payload length) and the payload; AMEM is 1,024 u32
 * words, location 0 first (docs/state-contract.md 2 and 3.3).
 */
function imageAMemory(image, addresses) {
  const view = new DataView(image.buffer, image.byteOffset, image.byteLength);
  for (let at = 32; at + 16 <= image.byteLength;) {
    const tag = String.fromCharCode(...image.subarray(at, at + 4));
    const length = Number(view.getBigUint64(at + 8, true));
    if (tag === "AMEM") {
      assert.equal(length, 4096, "AMEM holds 1,024 words");
      return addresses.map((a) => view.getUint32(at + 16 + 4 * a, true));
    }
    at += 16 + length;
  }
  assert.fail("the image has an AMEM section");
}

test("lm_mouse_observe reads the cursor and the counters without changing the machine", { skip }, async () => {
  const disk = readFileSync(diskPath);
  const core = await createInteractive(readFileSync(codeFile(web, "lm-core.wasm")), readFileSync(PROM), new Uint8Array(disk));
  declareBase(core, createHash("sha256").update(disk).digest());
  loadState(core, readFileSync(listenerPath));
  const observe = () => {
    const address = core.lm_mouse_observe() >>> 0;
    assert.notEqual(address, 0, "a machine is present");
    return [...new Uint32Array(core.memory.buffer, address, 7)];
  };

  const before = saveState(core);
  const first = observe();
  assert.deepEqual(first.slice(0, 5), imageAMemory(before, A_MOUSE), "the A-memory words are the image's");
  assert.notEqual(fixnum(first[0]), 0, "(si:setup-cpt) left the cursor tracked");
  assert.deepEqual(observe(), first);
  assert.deepEqual(saveState(core), before, "observing changes no state");

  assert.ok(core.lm_mouse(-40, 25, 0));
  /* CSR bit 4 is set now: a bus read of 764104 would clear it. */
  const pending = saveState(core);
  const moved = observe();
  assert.deepEqual(saveState(core), pending, "observing leaves the pending mouse word");
  assert.deepEqual(moved.slice(0, 5), first.slice(0, 5), "the event reaches the board, not A memory");
  assert.equal(moved[6], (first[6] - 40) & 0o7777);
  assert.equal(moved[5], (first[5] + 25) & 0o7777);
  assert.notDeepEqual([moved[3], moved[4]], [moved[5], moved[6]], "the guest has not read the new words yet");

  let vtime = core.lm_vtime();
  let now = moved;
  for (let slice = 0; slice < 120 && !(now[3] === now[5] && now[4] === now[6]); slice++) {
    vtime += 16_667n;
    assert.ok(core.lm_advance_time(vtime));
    core.lm_run(100_000n, 0n);
    now = observe();
  }
  assert.deepEqual([now[3], now[4]], [now[5], now[6]], "the guest read the counters");
  assert.deepEqual(now.slice(0, 5), imageAMemory(saveState(core), A_MOUSE), "the A-memory words are the image's after the reading");
  const [x, y] = [fixnum(now[1]), fixnum(now[2])];
  assert.ok(x >= 0 && x <= 767, `X ${x} on the 768-wide sheet`);
  assert.ok(y >= 0 && y <= 938, `Y ${y} on the 939-row sheet`);
  assert.ok(x < fixnum(first[1]) && y > fixnum(first[2]), `the cursor moved left and down to ${x}, ${y}`);
});

/*
 * The page's path without the DOM: the worker's run loop (web/machine.ts)
 * on the real core with the compiled microcode offered as the worker
 * offers it (web/t1.ts), a host clock that advances 2 ms a chunk, and
 * pointer places as the page posts them. The status the loop posts
 * carries the arrow (web/page.ts shows it to the test hook).
 */
test("the run loop brings the arrow to each place under T1 and reports it in its status",
  { skip: skip || (existsSync(t1Path) ? false : `${t1Path} is not built (make web-t1)`), timeout: 300_000 }, async (t) => {
    const disk = readFileSync(diskPath);
    const core = await createInteractive(readFileSync(codeFile(web, "lm-core.wasm")), readFileSync(PROM), new Uint8Array(disk));
    declareBase(core, createHash("sha256").update(disk).digest());
    loadState(core, readFileSync(listenerPath));
    const t1 = readFileSync(t1Path);
    /* The manifest pins the published module's size and digest; the module offered is the one this tree built, so the module's own size and digest replace them. */
    await offerT1(core, { ...ASSETS.t1, size: t1.length, sha256: createHash("sha256").update(t1).digest("hex") },
      { manifest: ASSETS, cache: undefined, base: "http://127.0.0.1/", notice: () => undefined,
        fetch: async () => new Response(t1) });

    const clock = { t: 0 };
    const pending = [];
    const notices = [];
    let status = null;
    let loop;
    const host = {
      now: () => clock.t,
      schedule: (_delay, fn) => pending.push(fn),
      status: (posted) => { status = posted; },
      frame: (frame) => loop.shown(frame.serial),
      notice: (text) => notices.push(text),
      stop: (report) => notices.push(`stopped: ${report.kind}`),
    };
    const timed = { ...core, lm_run(steps, boundary) { clock.t += 2; return core.lm_run(steps, boundary); } };
    loop = new RunLoop(timed, host, DEFAULT_OPTIONS);
    loop.tier = 1;
    loop.start();
    /* Runs slices until the arrow the last status carries is within a pixel of (x, y), or ms of the clock pass. */
    const reach = (x, y, ms) => {
      for (const end = clock.t + ms; clock.t < end && pending.length > 0;) {
        pending.shift()();
        const at = status?.arrow;
        if (at && Math.abs(at.x - x) <= 1 && Math.abs(at.y - y) <= 1) return at;
      }
      return status?.arrow ?? null;
    };

    for (const [x, y] of [[1, 1], [767, 938], [400, 300]]) {
      const started = clock.t;
      loop.input({ type: "pointer", x, y });
      const at = reach(x, y, 5_000);
      t.diagnostic(`arrow at ${JSON.stringify(at)} for ${x}, ${y} after ${clock.t - started} ms of host time`);
      assert.ok(at !== null && Math.abs(at.x - x) <= 1 && Math.abs(at.y - y) <= 1, `the arrow at ${JSON.stringify(at)}, not ${x}, ${y}`);
      /* The guest's own X and Y, read from the state image rather than through web/pointer.ts, are there too. */
      const [gx, gy] = imageAMemory(saveState(core), A_MOUSE).slice(1, 3).map(fixnum);
      assert.ok(Math.abs(gx - x) <= 1 && Math.abs(gy - y) <= 1, `the guest's X and Y are ${gx}, ${gy}, not ${x}, ${y}`);
    }
    assert.ok(status.compiledSteps > 0n, "the compiled microcode ran");
    assert.deepEqual(notices, []);
  });
