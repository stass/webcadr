// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// The licences page (web/licenses.html): it lists the machine's own
// assets, which every world runs, then one group per world (docs/worlds.md
// 3.6): the world's assets the machine runs, each with its licence notice,
// the note on what its licence rests on where the world's lock gives one,
// and links to its licence and corresponding source; the source archive
// those links reach; and the world's function-name table, page material.
// All of it comes from the manifest (web/asset-manifest.ts), so the page
// cannot disagree with the files the machine checks. A build that serves
// Doom (web/doom.ts) adds a group for its files, from its files.json.

import { ASSETS, WORLDS } from "./asset-manifest.ts";
import type { Asset, SourceArchive, WorldAssets } from "./assets.ts";
import { DOOM, DOOM_DIR, findDoom } from "./doom.ts";

const link = (href: string, text: string) => Object.assign(document.createElement("a"), { href, textContent: text });
const item = (...parts: (string | Node)[]) => {
  const made = document.createElement("li");
  made.append(...parts);
  return made;
};
const described = (file: { name: string; file: string; size: number; sha256: string }) =>
  `${file.name}: ${file.file}, ${file.size} bytes, SHA-256 ${file.sha256}. `;
const noted = (note: string | undefined) => note === undefined ? "" : ` ${note}`;

/* An asset's name, file, size and digest, its licence notice and note, and links to its licence and corresponding source. */
const assetItem = (asset: Asset) => item(described(asset), `${asset.notice}${noted(asset.licenseNote)} `,
  link(asset.licenseText, asset.license), " ", link(asset.source, "corresponding source"));

/* A source archive, with its digest and where it came from: the URL it was pinned from, or the check-ins it was built from. */
function archiveItem(archive: SourceArchive): HTMLLIElement {
  const from = archive.upstream !== undefined ? `; a copy of ${archive.upstream}.`
    : `; built from ${(archive.inputs ?? []).map((input) =>
      `${input.directory ?? "the whole tree"} of ${input.url} at check-in ${input.checkin} (${input.license}` +
      `${noted(input.licenseNote)})`).join("; ")}.`;
  return item(described(archive), link(archive.path, "download"), ", ", link(archive.licenseText, archive.license),
    from, noted(archive.licenseNote));
}

/* The world's function-name table (docs/inside-view.md 3.4): page material walked from its release disk's band. */
const namesItem = (world: WorldAssets) => item("function-name table: ", link(world.functionNames, world.functionNames),
  ", the Monitor's names of the FEFs in the release disk's band, by address, and the band's area names, read from " +
  "the release disk by this emulator's object walker. It is the release's data, distributed beside this " +
  "MIT-licensed emulator as a separate work under the disk's licence, ", link(world.source.licenseText, world.disk.license),
  `.${noted(world.disk.licenseNote)} Its corresponding source is the `, link(world.source.path, "source archive"),
  ", with this emulator's tools/gen-function-names at the commit that built it.");

/* The machine's assets, then each world's group: its title, then its assets, its source archive and its table. */
function showAssets(list: HTMLElement): void {
  list.append(assetItem(ASSETS.prom), assetItem(ASSETS.t1));
  for (const world of WORLDS) {
    const files = document.createElement("ul");
    for (const asset of [world.disk, world.checkpoint, world.pack]) if (asset !== null) files.append(assetItem(asset));
    files.append(archiveItem(world.source), namesItem(world));
    list.append(item(`${world.title}, whose sources the file server serves under ${world.tree.join(" and ")}:`, files));
  }
}

/* Doom's group, when the build serves it: the program's files are its source, the rest Freedoom's converted data. */
async function showDoom(list: HTMLElement): Promise<void> {
  let found: Asset[] | null;
  try {
    found = await findDoom({ fetch: (url, init) => fetch(url, init), base: location.href });
  } catch (error) {
    found = null;
    list.append(item(`Doom's files could not be listed: ${error instanceof Error ? error.message : String(error)}`));
  }
  if (found === null) return;
  const files = document.createElement("ul");
  files.append(...found.map(assetItem));
  list.append(item(`${DOOM.title}, a demo for System 100.0 the machine loads as uploads, with the program's `,
    link(`${DOOM_DIR}NOTICE`, "NOTICE"), ":", files));
}

const list = document.getElementById("assets");
if (list === null) throw new Error("the licences page has no #assets list");
showAssets(list);
void showDoom(list);
