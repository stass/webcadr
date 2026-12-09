// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// The function-name table (web/function-names.ts) and its use by the
// Inside view's profile and sampler (web/inside-profile.ts, web/inside.ts),
// with no core: a table is checked whole and refused for another disk or
// any malformed entry or area; a function whose name the reading finds not
// resident is named from it, and nothing else is; it names the band's areas
// by number.

import assert from "node:assert/strict";
import { execFileSync } from "node:child_process";
import { existsSync, readFileSync } from "node:fs";
import { join } from "node:path";
import { test } from "node:test";
import { WORLDS } from "../../web/asset-manifest.ts";
import { AREAS, BYTES_MAX, ENTRIES_MAX, FORMAT, FunctionNames, FunctionNamesError } from "../../web/function-names.ts";
import { InsideSampler } from "../../web/inside.ts";
import { InsideProfile } from "../../web/inside-profile.ts";

const WORLD = "ab".repeat(32);
const bytes = (table) => new TextEncoder().encode(JSON.stringify(table));
const table = (fields = {}) =>
  ({ format: FORMAT, notice: "AGPL", world: WORLD, band: "LOD2", addresses: [0o100, 0o2000, 0o12330075],
     names: ["TIME", "(METHOD WINDOW :DRAW)", "LISTENER-LOOP"],
     areas: [[0, "RESIDENT-SYMBOL-AREA"], [0o40, "WORKING-STORAGE-AREA"], [0o377, "LAST-AREA"]], ...fields });

const FEF = 16;
const reading = (address, name) => ({ kind: FEF, address, pc: 0, name });
const NOT_RESIDENT = { status: "not resident" };

test("a well-formed table finds each address's name and null for any other", () => {
  const names = FunctionNames.parse(bytes(table()), WORLD);
  assert.equal(names.size, 3);
  assert.equal(names.find(0o100), "TIME");
  assert.equal(names.find(0o2000), "(METHOD WINDOW :DRAW)");
  assert.equal(names.find(0o12330075), "LISTENER-LOOP");
  for (const address of [0, 0o77, 0o101, 0o12330076, 2 ** 25]) assert.equal(names.find(address), null);
});

test("a well-formed table names each listed area and null for any other number", () => {
  const names = FunctionNames.parse(bytes(table()), WORLD);
  assert.equal(names.area(0), "RESIDENT-SYMBOL-AREA");
  assert.equal(names.area(0o40), "WORKING-STORAGE-AREA");
  assert.equal(names.area(0o377), "LAST-AREA");
  for (const area of [1, 0o37, 0o41, 0o400, -1, 1.5]) assert.equal(names.area(area), null);
  assert.equal(FunctionNames.parse(bytes(table({ areas: [] })), WORLD).area(0), null);
});

test("a table made for another disk is refused", () => {
  assert.throws(() => FunctionNames.parse(bytes(table()), "cd".repeat(32)), /another disk/);
});

test("a malformed table is refused whole", () => {
  const refused = [
    new TextEncoder().encode("{ not json"),
    new Uint8Array([0x22, 0xff, 0x22]),
    bytes([]),
    bytes(table({ format: "other" })),
    bytes(table({ names: ["TIME", "X"] })),
    bytes(table({ addresses: [0o2000, 0o100, 0o12330075] })),
    bytes(table({ addresses: [0o100, 0o100, 0o12330075] })),
    bytes(table({ addresses: [-1, 0o100, 0o2000] })),
    bytes(table({ addresses: [0o100, 0o2000, 2 ** 25] })),
    bytes(table({ addresses: [0o100, 1024.5, 0o3000] })),
    bytes(table({ addresses: "0" })),
    bytes(table({ names: ["TIME", "", "X"] })),
    bytes(table({ names: ["TIME", "A\u001bB", "X"] })),
    bytes(table({ names: ["TIME", "\u00e9", "X"] })),
    bytes(table({ names: ["TIME", "X".repeat(65), "X"] })),
    bytes(table({ names: ["TIME", 7, "X"] })),
    bytes(table({ areas: undefined })),
    bytes(table({ areas: {} })),
    bytes(table({ areas: [[0, "A"], "B"] })),
    bytes(table({ areas: [[0, "A"], [1]] })),
    bytes(table({ areas: [[0, "A"], [1, "B", 2]] })),
    bytes(table({ areas: [[-1, "A"]] })),
    bytes(table({ areas: [[AREAS, "A"]] })),
    bytes(table({ areas: [[1.5, "A"]] })),
    bytes(table({ areas: [["1", "A"]] })),
    bytes(table({ areas: [[2, "A"], [1, "B"]] })),
    bytes(table({ areas: [[1, "A"], [1, "B"]] })),
    bytes(table({ areas: [[1, ""]] })),
    bytes(table({ areas: [[1, "A\u001bB"]] })),
    bytes(table({ areas: [[1, "X".repeat(65)]] })),
    bytes(table({ areas: [[1, 7]] })),
    bytes(table({ areas: Array.from({ length: AREAS + 1 }, (_, n) => [n, "A"]) })),
    bytes(table({ addresses: Array.from({ length: ENTRIES_MAX + 1 }, (_, n) => n),
      names: Array.from({ length: ENTRIES_MAX + 1 }, () => "F") })),
    (() => { const body = new Uint8Array(BYTES_MAX + 1).fill(0x20); body.set(bytes(table())); return body; })(),
  ];
  for (const body of refused) assert.throws(() => FunctionNames.parse(body, WORLD), FunctionNamesError);
});

test("a not-resident reading is named from the table, a read name wins, and an absent one is not named", () => {
  const profile = new InsideProfile();
  profile.functionSample(reading(0o100, NOT_RESIDENT));
  profile.functionSample(reading(0o2000, { status: "text", text: "READ-NAME", cut: false }));
  profile.functionSample(reading(0o12330075, { status: "absent" }));
  profile.functionSample(reading(0o4000, NOT_RESIDENT));
  profile.functionSample(reading(0o2000, { status: "text", text: "READ-NAME", cut: false }));
  const named = () => new Map(profile.top(10).map((row) => [row.address, row.name]));
  assert.deepEqual(named(), new Map([[0o100, null], [0o2000, "READ-NAME"], [0o12330075, null], [0o4000, null]]));
  profile.names = FunctionNames.parse(bytes(table()), WORLD);
  assert.deepEqual(named(), new Map([[0o100, "TIME"], [0o2000, "READ-NAME"], [0o12330075, null], [0o4000, null]]));
});

/* A sampler over a core whose reading is never asked for; the messages posted and the notices said. */
function sampler(names) {
  const core = { memory: new WebAssembly.Memory({ initial: 1 }), lm_alloc: () => 0, lm_micro_pc: () => -1, lm_observe: () => 0 };
  const notices = [];
  const made = new InsideSampler(core, () => 0, () => {}, (text) => notices.push(text), names);
  return { made, notices };
}

const settled = () => new Promise((resolve) => setTimeout(resolve, 0));
const WATCH = { tab: "lisp", selected: null, slow: false };

test("the first watch fetches the table once, and a fetch or check that fails is said once and not used", async () => {
  let calls = 0;
  const good = sampler(async () => { calls++; return FunctionNames.parse(bytes(table()), WORLD); });
  good.made.setWatch(WATCH);
  good.made.setWatch(null);
  good.made.setWatch(WATCH);
  await settled();
  assert.equal(calls, 1);
  assert.equal(good.made.profile.names?.find(0o100), "TIME");

  const bad = sampler(async () => FunctionNames.parse(bytes(table()), "cd".repeat(32)));
  bad.made.setWatch(WATCH);
  bad.made.setWatch(WATCH);
  await settled();
  assert.equal(bad.made.profile.names, null);
  assert.equal(bad.notices.filter((text) => /function-name table is not used: .*another disk/.test(text)).length, 1);

  const none = sampler(undefined);
  none.made.setWatch(WATCH);
  await settled();
  assert.equal(none.made.profile.names, null);
});

test("a list name read with an element it could not give is replaced by the table's", () => {
  const profile = new InsideProfile();
  profile.functionSample(reading(0o2000, { status: "text", text: "(... ... :DRAW)", cut: false }));
  assert.equal(profile.top(1)[0].name, "(... ... :DRAW)");
  profile.names = FunctionNames.parse(bytes(table()), WORLD);
  assert.equal(profile.top(1)[0].name, "(METHOD WINDOW :DRAW)");
});

const sources = process.env.LM_SOURCES ?? "var/sources";
/* The world whose release files web-release-files copied (its WORLD, by default System 100). */
const world = WORLDS.find((w) => w.name === (process.env.WORLD ?? "100"));
const disk = world && join(sources, world.disk.file);
const releaseFiles = world !== undefined && [world.disk.file, world.source.file].every((file) => existsSync(join(sources, file)));

/*
 * web-release-files writes the table beside the page and runs this test by
 * its name's start: the served table is the release disk's, and a second
 * walk of the disk gives the same bytes, so the build is reproducible.
 * check-web builds web-release-files first when LM_SOURCES holds both
 * release files, as the release-build test of assets.test.mjs says.
 */
test("the release build serves the function-name table made from the release disk, reproducibly",
  { skip: releaseFiles ? false : "LM_SOURCES lacks the world's release disk or source archive" }, () => {
    const served = readFileSync(join(process.env.WEB_BUILD ?? "build/web", world.functionNames));
    const names = FunctionNames.parse(served, world.disk.sha256);
    assert.ok(names.size > 0);
    if (world.name === "100") {
      // System 100's band's areas (profiles/100); another world's are its band's own.
      assert.equal(JSON.parse(served.toString()).areas.length, 0o70);
      assert.equal(names.area(0), "RESIDENT-SYMBOL-AREA");
      assert.equal(names.area(0o40), "WORKING-STORAGE-AREA");
      assert.equal(names.area(0o67), "COMPILATION-AREA-1");
      assert.equal(names.area(0o70), null);
    }
    const again = execFileSync(process.env.RUBY ?? "ruby", ["tools/gen-function-names", "--world", world.name, disk], { maxBuffer: 1 << 26 });
    assert.ok(again.equals(served), "a second walk of the release disk gives other bytes");
  });
