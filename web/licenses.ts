// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// The licences page (web/licenses.html): it lists each System 100.0
// asset the machine runs, with its licence notice and links to its
// licence and corresponding source, and the source archive those links
// reach, all from the manifest (web/asset-manifest.ts), so the page
// cannot disagree with the files the machine checks.

import { ASSETS, SOURCE_ARCHIVE } from "./asset-manifest.ts";

/*
 * Each asset's name, file, size and digest, its licence notice, and links to
 * its licence and corresponding source; then the source archive those links
 * reach, with its digest and the upstream URL it was pinned from.
 */
function showAssets(list: HTMLElement): void {
  const link = (href: string, text: string) => Object.assign(document.createElement("a"), { href, textContent: text });
  const described = (file: { name: string; file: string; size: number; sha256: string }) =>
    `${file.name}: ${file.file}, ${file.size} bytes, SHA-256 ${file.sha256}. `;
  for (const asset of [ASSETS.disk, ASSETS.prom, ASSETS.checkpoint, ASSETS.pack, ASSETS.t1]) {
    const item = document.createElement("li");
    item.append(described(asset), `${asset.notice} `,
      link(asset.licenseText, asset.license), " ", link(asset.source, "corresponding source"));
    list.append(item);
  }
  const archive = document.createElement("li");
  archive.append(described(SOURCE_ARCHIVE), link(SOURCE_ARCHIVE.path, "download"), ", ",
    link(SOURCE_ARCHIVE.licenseText, SOURCE_ARCHIVE.license), `; a copy of ${SOURCE_ARCHIVE.upstream}.`);
  list.append(archive);
}

const list = document.getElementById("assets");
if (list === null) throw new Error("the licences page has no #assets list");
showAssets(list);
