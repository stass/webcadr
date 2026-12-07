// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// lm_micro_pc and lm_observe on the real core (src/host/wasm.c), from the
// Listener checkpoint (docs/inside-view.md 3.2, 3.3): the micro-PCs taken
// at BUDGET stops are not zero and vary; at a boundary reached by a tail
// call, the snapshot holds every part, the function's name is printable
// text or "not resident", the counters are not zero and the collector is
// off, as the shipped checkpoint runs; and the state image is the same
// byte for byte before and after the reading. Skipped when LM_REF holds
// no release disk or the checkpoint is not built.

import assert from "node:assert/strict";
import { createHash } from "node:crypto";
import { existsSync, readFileSync } from "node:fs";
import { join } from "node:path";
import { test } from "node:test";
import { createInteractive, declareBase, loadState, place, saveState, Status } from "../../web/core.ts";
import { collectorView, spaceName } from "../../web/inside-collector.ts";
import { frameCounts } from "../../web/inside-memory.ts";
import { decodeSnapshot } from "../../web/inside-record.ts";
import { InsideSampler } from "../../web/inside.ts";
import { checkInside } from "../../web/protocol.ts";
import { codeFile } from "./code-names.mjs";

const diskPath = join(process.env.LM_REF ?? "", "disk-sys-100-0.img");
const web = process.env.WEB_BUILD ?? "build/web";
const pin = JSON.parse(readFileSync("web/listener-checkpoint.json", "utf8"));
const listenerPath = join(web, "assets", pin.file);
const skip = process.env.LM_REF === undefined || !existsSync(diskPath) ? "LM_REF holds no release disk"
  : existsSync(listenerPath) ? false : `${listenerPath} is not built (make web-checkpoint)`;
const PROM = "tests/fixtures/100/microload/promh.mcr";

/* include/lm/observe.h: the parts, the head, the name statuses. */
const ALL_PARTS = 0b11111;
const NAME_TEXT = 1;
const NAME_NOT_RESIDENT = 2;
const COLLECTOR_INHIBITED = 1;

/* The record's sections by part number: a 16-byte head, then part, bytes, body. */
function sections(bytes) {
  const view = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
  const length = view.getUint32(0, true);
  const found = new Map();
  for (let at = 16; at + 8 <= length;) {
    const size = view.getUint32(at + 4, true);
    found.set(view.getUint32(at, true), new DataView(bytes.buffer, bytes.byteOffset + at + 8, size));
    at += 8 + size;
  }
  return { present: view.getUint32(4, true), cut: view.getUint32(8, true), found };
}

test("lm_micro_pc varies across chunks and lm_observe reads the Listener without changing it", { skip }, async (t) => {
  const disk = readFileSync(diskPath);
  const core = await createInteractive(readFileSync(codeFile(web, "lm-core.wasm")), readFileSync(PROM), new Uint8Array(disk));
  declareBase(core, createHash("sha256").update(disk).digest());
  loadState(core, readFileSync(listenerPath));

  const samples = new Set();
  for (let i = 0; i < 20; i++) {
    assert.equal(core.lm_run(50_000n, 0n), Status.BUDGET);
    const upc = core.lm_micro_pc();
    assert.equal(upc & 0x4000, 0, "the control store is the fetch source");
    samples.add(upc);
  }
  assert.ok(samples.size > 1, `the samples vary: ${[...samples]}`);
  assert.ok(!samples.has(0), "no sample is zero");

  let status = Status.BUDGET;
  for (let i = 0; i < 50 && status === Status.BUDGET; i++)
    status = core.lm_run(4096n, core.lm_icount() + 1n);
  assert.equal(status, Status.BOUNDARY, "a tail call reaches a boundary");

  const capacity = 16384;
  const out = place(core, new Uint8Array(capacity));
  const before = saveState(core);
  const length = core.lm_observe(ALL_PARTS, 0, out, capacity) >>> 0;
  assert.deepEqual(saveState(core), before, "the reading changes nothing in the state image");
  assert.ok(length > 16);

  const record = sections(new Uint8Array(core.memory.buffer, out, length).slice());
  assert.equal(record.present, ALL_PARTS);
  assert.equal(record.cut, 0);

  const fn = record.found.get(0);
  const status_ = fn.getUint32(16, true);
  const name = String.fromCharCode(...new Uint8Array(fn.buffer, fn.byteOffset + 24, fn.getUint32(20, true)));
  assert.ok(status_ === NAME_NOT_RESIDENT || (status_ === NAME_TEXT && /^[\x20-\x7e]+$/.test(name)),
    `the name is text or not resident: ${status_} ${JSON.stringify(name)}`);
  assert.ok(fn.getUint32(0, true) < 32 && fn.getUint32(4, true) < 2 ** 24, "a type and an address");

  const counts = record.found.get(1);
  assert.equal(counts.byteLength, 39 * 4);
  assert.notEqual(counts.getUint32(0, true), 0, "A 146, first-level map reloads, has counted");

  const collector = record.found.get(2);
  assert.equal(collector.getUint32(0, true) & COLLECTOR_INHIBITED, COLLECTOR_INHIBITED, "the collector is off");
  assert.equal(collector.getUint32(8, true), 256, "every region is read");

  /* The page's decoder and the worker's sampler over the same machine: the collector is off, the regions plausible. */
  const snapshot = decodeSnapshot(new Uint8Array(core.memory.buffer, out, length).slice());
  assert.equal(collectorView(null, snapshot.collector).state, "off");
  const types = snapshot.collector.regions.reduce((tally, r) => tally.set(spaceName(r.bits), (tally.get(spaceName(r.bits)) ?? 0) + 1), new Map());
  assert.equal(snapshot.collector.regions.length, 256);
  assert.equal(types.get("old"), undefined, "no oldspace while the collector is off");
  /* The note's counts (section 4a): fixed 31, static 39, extra PDL 1, copy 1; free and new share the rest as consing turns one into the other. */
  assert.deepEqual([types.get("fixed"), types.get("static"), types.get("extra PDL"), types.get("copy")], [31, 39, 1, 1]);
  assert.equal((types.get("free") ?? 0) + (types.get("new") ?? 0), 184);
  assert.equal(snapshot.macro.length, 8, "the macro machine's registers at the boundary");
  assert.equal(snapshot.processor.stack.length, 32, "the processor's registers and micro stack");

  const posted = [];
  const sampler = new InsideSampler(core, () => 0, (m) => posted.push(m), (text) => assert.fail(text));
  sampler.setWatch({ tab: "memory", selected: null, slow: false });
  sampler.setWatch({ tab: "registers", selected: null, slow: false });
  assert.equal(posted[0].collector.state, "off");
  assert.equal(posted[0].regions.length, 256 - (types.get("free") ?? 0), "every region but the free slots");
  /* The Frames and Areas parts with the Memory tab open: a row a frame, and the regions named by their areas. */
  const frames = posted[0].frames;
  assert.equal(frames.length, 8192, "a row for each of the checkpoint's frames");
  const pages = frameCounts(frames).counts;
  assert.equal(pages.reduce((sum, c) => sum + c.frames, 0), frames.length, "every frame is counted once");
  const count = new Map(pages.map((c) => [c.state, c.frames]));
  assert.ok(count.get("normal") > 0 && count.get("flushable") > 0 && count.get("wired") > 0, JSON.stringify(pages));
  assert.ok(frames.length - count.get("no entry") > 4096, "most frames are listed (the note found 8,020 entries)");
  /*
   * The note's chains (section 4a): every live region's chain ends at its
   * area, areas 0 to 67 in use, working storage (area 40) 14 regions. The
   * AREA-NAME page is not resident in the checkpoint, so no name is read;
   * the page names them from the build-time table, which this sampler lacks.
   */
  const regions = posted[0].regions;
  assert.deepEqual(regions.filter((r) => r.area === null || r.area > 0o67).map((r) => r.number), [], "every live region resolves");
  assert.equal(regions.filter((r) => r.area === 0o40).length, 14, "working storage's regions");
  assert.ok(regions.filter((r) => r.area < 0o40).every((r) => r.area === r.number), "areas 0 to 37 each their one fixed region");
  assert.deepEqual(regions.filter((r) => r.areaName !== null), [], "no area name is resident in the checkpoint");
  assert.equal(checkInside(posted[0]), null);
  assert.equal(posted[1].registers.macro.rows.length, 8);
  assert.equal(posted[1].registers.processor.stack.length, 32);
  assert.equal(checkInside(posted[1]), null);
});
