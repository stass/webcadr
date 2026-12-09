// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// The page's worlds (docs/worlds.md 3.6): which world's release disk the
// page starts, a setting kept in the browser, and which world a disk is,
// found by the SHA-256 of its image and never by the setting, so no
// setting can serve one system's files to another's band. A disk that is
// no world's release image byte for byte has no world: it runs with no
// pack, no function-name table, and texts that name no system.

import { ASSETS, WORLDS } from "./asset-manifest.ts";
import type { AssetManifest, WorldAssets } from "./assets.ts";
import type { DiskChoice } from "./protocol.ts";

/* A start names a world the manifest lacks, or its release disk is not that world's image; the machine does not start. */
export class WorldError extends Error {}

/* The localStorage key of the World setting. */
export const WORLD_KEY = "webcadr.world";

/* The world the page starts when nothing else is chosen: the manifest's first. */
export const DEFAULT_WORLD: WorldAssets = WORLDS[0];

/* The world of that name, or undefined when the manifest has none. */
export const findWorld = (name: string | null): WorldAssets | undefined => WORLDS.find((world) => world.name === name);

/* The world a stored setting names; a value the manifest lacks, or none, reads as the default. */
export const chosenWorld = (stored: string | null): WorldAssets => findWorld(stored) ?? DEFAULT_WORLD;

/* The world whose release disk image has this SHA-256 (lower-case hex), or undefined: the disk has no world. */
export const findWorldOfImage = (sha256: string): WorldAssets | undefined =>
  WORLDS.find((world) => world.diskImageSha256 === sha256);

/*
 * The world a start asks for: a release start's, which must be the
 * manifest's; a picked disk's is not known until its image is read
 * (diskWorld).
 */
export function askedWorld(choice: DiskChoice): WorldAssets | undefined {
  if (choice.kind !== "release") return undefined;
  const world = findWorld(choice.world);
  if (world === undefined) throw new WorldError(`the page has no world ${choice.world}`);
  return world;
}

/*
 * The world of the disk a start loaded, by its image's SHA-256 alone: a
 * release disk must be the image of the world it was fetched for, and a
 * picked disk has the world whose release image it is, or none, whatever
 * the setting says.
 */
export function diskWorld(asked: WorldAssets | undefined, imageSha256: string): WorldAssets | undefined {
  const world = findWorldOfImage(imageSha256);
  if (asked !== undefined && world !== asked)
    throw new WorldError(`the ${asked.title} release disk's image has SHA-256 ${imageSha256}, not ${asked.diskImageSha256}`);
  return world;
}

/* The assets a start on the world's release disk loads: the machine's own, with the world's disk, checkpoint and pack. */
export const worldManifest = (world: WorldAssets): AssetManifest =>
  ({ prom: ASSETS.prom, t1: ASSETS.t1, disk: world.disk, checkpoint: world.checkpoint, pack: world.pack });

/* What the file server serves of the world, for notices and the page's texts: "the System 100.0 sources under /tree/". */
export const sourcesText = (world: Pick<WorldAssets, "title" | "tree">): string =>
  `the ${world.title} sources under ${world.tree.join(" and ")}`;

/* The world that the page's tour and Demos are written for, which they need to work (docs/worlds.md 3.6). */
export const TOUR_WORLD = "100";
