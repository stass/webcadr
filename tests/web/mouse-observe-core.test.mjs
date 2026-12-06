// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// lm_mouse_observe on the real core (src/host/wasm.c), from the Listener
// checkpoint under interactive time, as the page starts: the seven words
// are A memory 115, 116, 117, 552, 553 and the board's 764104 and 764106
// words (include/lm/guest_mouse.h, profiles/100/evidence/mouse-position.md);
// reading them changes nothing, and once the guest has read the counters
// after a mouse event its 552 and 553 are the board's words. Skipped when
// LM_REF holds no release disk or the checkpoint is not built.

import assert from "node:assert/strict";
import { createHash } from "node:crypto";
import { existsSync, readFileSync } from "node:fs";
import { join } from "node:path";
import { test } from "node:test";
import { createInteractive, declareBase, loadState, saveState } from "../../web/core.ts";
import { codeFile } from "./code-names.mjs";

const diskPath = join(process.env.LM_REF ?? "", "disk-sys-100-0.img");
const web = process.env.WEB_BUILD ?? "build/web";
const pin = JSON.parse(readFileSync("web/listener-checkpoint.json", "utf8"));
const listenerPath = join(web, "assets", pin.file);
const skip = process.env.LM_REF === undefined || !existsSync(diskPath) ? "LM_REF holds no release disk"
  : existsSync(listenerPath) ? false : `${listenerPath} is not built (make web-checkpoint)`;
const PROM = "tests/fixtures/100/microload/promh.mcr";

/* A fixnum's value: the 24-bit pointer field, bit 23 its sign. */
const fixnum = (word) => ((word & 0xffffff) << 8) >> 8;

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
  const [x, y] = [fixnum(now[1]), fixnum(now[2])];
  assert.ok(x >= 0 && x <= 767, `X ${x} on the 768-wide sheet`);
  assert.ok(y >= 0 && y <= 938, `Y ${y} on the 939-row sheet`);
  assert.ok(x < fixnum(first[1]) && y > fixnum(first[2]), `the cursor moved left and down to ${x}, ${y}`);
});
