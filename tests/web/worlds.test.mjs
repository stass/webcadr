// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// The page's world selection (web/worlds.ts; docs/worlds.md 3.6): the
// stored setting read against the manifest, a disk's world by its image's
// digest, a world's start manifest, and each world's overlay directory.

import assert from "node:assert/strict";
import { test } from "node:test";
import { ASSETS, WORLDS } from "../../web/asset-manifest.ts";
import { releaseOverlay } from "../../web/assets.ts";
import { OVERLAY_DIRECTORY, USER_OVERLAY_DIRECTORY } from "../../web/block-store.ts";
import { askedWorld, chosenWorld, DEFAULT_WORLD, diskWorld, findWorld, findWorldOfImage, sourcesText, TOUR_WORLD,
  worldManifest, WorldError } from "../../web/worlds.ts";

const [sys100, sys304] = WORLDS;

test("the stored World setting names a manifest world; anything else reads as the default, System 100", () => {
  assert.equal(DEFAULT_WORLD, sys100);
  assert.equal(DEFAULT_WORLD.name, TOUR_WORLD);
  assert.equal(chosenWorld("304"), sys304);
  assert.equal(chosenWorld("100"), sys100);
  for (const stored of [null, "", "303", "304 ", "constructor", "__proto__"]) assert.equal(chosenWorld(stored), sys100, String(stored));
  assert.equal(findWorld("303"), undefined);
});

test("a disk's world is the one whose release image has its SHA-256, and no other disk has one", () => {
  assert.equal(findWorldOfImage(sys100.diskImageSha256), sys100);
  assert.equal(findWorldOfImage(sys304.diskImageSha256), sys304);
  /* The compressed release file's digest is not the image's: a gzip file picked as a disk has no world. */
  assert.equal(findWorldOfImage(sys304.disk.sha256), undefined);
  assert.equal(findWorldOfImage("0".repeat(64)), undefined);
});

test("a start's disk has its world by its image alone: a picked copy of System 304's image is System 304 whatever the setting", () => {
  const picked = { kind: "user", bytes: new ArrayBuffer(512) };
  assert.equal(askedWorld(picked), undefined, "a picked disk asks for no world");
  assert.equal(diskWorld(askedWorld(picked), sys304.diskImageSha256), sys304);
  assert.equal(diskWorld(askedWorld(picked), sys100.diskImageSha256), sys100);
  assert.equal(diskWorld(askedWorld(picked), "0".repeat(64)), undefined, "no world: no pack, no table");
  for (const world of WORLDS) {
    const asked = askedWorld({ kind: "release", world: world.name });
    assert.equal(asked, world);
    assert.equal(diskWorld(asked, world.diskImageSha256), world);
  }
  /* A release disk that is not its world's image never pairs with that world's pack or sessions. */
  assert.throws(() => diskWorld(sys100, sys304.diskImageSha256), WorldError);
  assert.throws(() => diskWorld(sys304, "0".repeat(64)), WorldError);
  assert.throws(() => askedWorld({ kind: "release", world: "303" }), WorldError);
});

test("a world's start loads the machine's PROM and microload with that world's disk, checkpoint and pack", () => {
  for (const world of WORLDS) {
    const manifest = worldManifest(world);
    assert.deepEqual(manifest, { prom: ASSETS.prom, t1: ASSETS.t1, disk: world.disk, checkpoint: world.checkpoint,
      pack: world.pack });
  }
  assert.deepEqual(worldManifest(sys100), ASSETS, "the default world's is the generated manifest's");
});

test("each world's release disk has its own overlay directory, named by the world alone", () => {
  assert.equal(releaseOverlay("100"), OVERLAY_DIRECTORY);
  assert.equal(releaseOverlay("304"), `${OVERLAY_DIRECTORY}-304`);
  const directories = [...WORLDS.map((world) => releaseOverlay(world.name)), USER_OVERLAY_DIRECTORY];
  assert.equal(new Set(directories).size, directories.length, "no two disks share an overlay or a saved session");
});

test("the file server's sources are named by the world's title and tree roots, with no host", () => {
  assert.equal(sourcesText(sys100), "the System 100.0 sources under /tree/");
  assert.equal(sourcesText(sys304), "the System 304.0 sources under /sys/ and /ams/site/");
});
