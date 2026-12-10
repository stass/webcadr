// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// Doom, offered under Demos when the build has it (design.md 10.3). A
// build given LM_DOOM serves the bundle cadr-doom's tools/web-bundle (https://github.com/stass/cadr-doom)
// writes under assets/doom/, with files.json listing the files the guest
// loads by name, size and SHA-256; a build without it serves no files.json,
// and the page offers no Doom. The page reads the list once as it loads.
// Run fetches each file and checks its size and SHA-256 against the list,
// as the machine's assets are checked (web/assets.ts, which this module does
// not import: it draws in the worker's storage code), uploads them all to OZ: /upload/, as the Upload command does,
// and types the form that loads doom.lisp, which loads the rest: the program's
// QFASL files, compiled by cadr-doom's tools/compile-qfasl, then the title's
// pictures from front.qfasl, saved by the same tool (front.pic, served too, is
// their source and the fallback). The .lisp source of each of the program's
// QFASL files is served and uploaded beside it, so the machine holds the
// program's source too.
//
// The list is the server's word, so it is checked before use: a name is a
// plain file name the page builds the file's path from, a size a count no
// larger than an upload may be, a digest 64 hex digits. The licence facts
// of each file are the page's own, from cadr-doom's NOTICE.

import type { Asset } from "./assets.ts";
import type { Demo } from "./demos.ts";
import { UPLOAD_SIZE_MAX } from "./protocol.ts";
import { UPLOAD_TOTAL_MAX } from "./transfers.ts";

export const DOOM_DIR = "assets/doom/";
export const DOOM_INDEX = `${DOOM_DIR}files.json`;
const DOOM_FILES_MAX = 64;
export const DOOM_ENTRY = "doom.lisp";
const ENTRY = DOOM_ENTRY;
/* What plays again after Q, with the files loaded. */
export const DOOM_AGAIN = "(doom-main)";
const NAME = /^[a-z0-9-]{1,32}\.(lisp|qfasl|map|spr|pic)$/;
const SHA256 = /^[0-9a-f]{64}$/;

/* Why Doom is not offered or not run. */
export class DoomError extends Error {}

/* What the page fetches through: its fetch, and the URL the paths are relative to (the page's). */
export type DoomHost = { fetch: (url: string, init: RequestInit) => Promise<Response>; base: string };

/* The Demos panel's entry; its Run is runDoom's, not the typing every other demo's Run does. */
export const DOOM: Demo = {
  title: "Doom (Freedoom's first episode)",
  form: `(load "OZ: //upload//${ENTRY}")`,
  worlds: ["100"],
  then: [" Run uploads Doom's files to OZ: /upload/, then types this. Loading takes about twenty seconds; " +
    "the status line counts the files and the Listener shows what loads"],
  shows: "Doom's title screen; a key opens the menu (W and S move, Return chooses), where New Game starts " +
    "a wireframe Freedoom, with monsters and the status bar under the view. " +
    "W and S walk forward and back, A and D turn, comma and period step sideways, E or Space opens a door, " +
    "F fires the pistol, Tab opens the menu. The page has no arrow keys: the game's keys are letters.",
  stop: [{ key: "Q" }, " quits to the Listener; ", { type: DOOM_AGAIN }, " plays again."],
};

/* Who wrote the program, for the notice of each of its files. */
const AUTHORS = "cadr-doom, Doom for the MIT CADR Lisp Machine in Zetalisp, Copyright (c) 2026 Stanislav Sedov, " +
  "a translation in part of id Software's linuxdoom-1.10 (DOOM, Copyright (C) 1993-1996 id Software, Inc., GPL-2.0).";
/* The program's .lisp files: each is its own source, and the repository holds the whole. */
const PROGRAM = {
  name: "Doom for the Lisp Machine",
  license: "GPL-2.0-only",
  notice: `${AUTHORS} The file served is the program's source, as is the repository.`,
  licenseText: `${DOOM_DIR}COPYING`,
  source: "https://github.com/stass/cadr-doom",
};
/* The program's QFASL files, each compiled from the .lisp file of the same name, which is served beside it as its source. */
const COMPILED = {
  ...PROGRAM,
  notice: `${AUTHORS} The file served is compiled by the CADR's compiler from the .lisp file of the same name, ` +
    "served beside it as its source, as is the repository.",
};
/* The maps and the pictures, converted from Freedoom; each file carries Freedoom's notice and licence too. */
const FREEDOOM = {
  name: "Freedoom data for Doom",
  license: "BSD-3-Clause",
  notice: "Converted from Freedoom's freedoom1.wad by cadr-doom's tools; Copyright (C) 2001-2024 " +
    "Contributors to the Freedoom project. All rights reserved.",
  licenseText: `${DOOM_DIR}NOTICE`,
  source: "https://github.com/freedoom/freedoom",
};

/* The one QFASL file that is not the program: the front end's pictures, converted from Freedoom. */
const FRONT_QFASL = "front.qfasl";

/* The facts for the file NAME of a bundle that lists NAMES: a .lisp file is the program, front.qfasl Freedoom's
   data, any other .qfasl file the program compiled from the .lisp file listed beside it (DoomError if none is),
   and anything else Freedoom's data. */
function factsFor(name: string, names: ReadonlySet<string>) {
  if (name.endsWith(".lisp")) return PROGRAM;
  if (name.endsWith(".qfasl") && name !== FRONT_QFASL) {
    const source = name.replace(/\.qfasl$/, ".lisp");
    if (!names.has(source)) throw new DoomError(`${DOOM_INDEX}: ${name} is listed without its source ${source}`);
    return COMPILED;
  }
  return FREEDOOM;
}

/* One entry of files.json with its name, size and digest checked, or DoomError saying what is wrong with it. */
function fileEntry(entry: unknown): { file: string; path: string; size: number; sha256: string } {
  const { name, size, sha256 } = (typeof entry === "object" && entry !== null ? entry : {}) as Record<string, unknown>;
  if (typeof name !== "string" || !NAME.test(name)) throw new DoomError(`${DOOM_INDEX}: a file has no plain name`);
  if (typeof size !== "number" || !Number.isSafeInteger(size) || size < 0 || size > UPLOAD_SIZE_MAX)
    throw new DoomError(`${DOOM_INDEX}: ${name} has no size an upload may have`);
  if (typeof sha256 !== "string" || !SHA256.test(sha256)) throw new DoomError(`${DOOM_INDEX}: ${name} has no SHA-256`);
  return { file: name, path: DOOM_DIR + name, size, sha256 };
}

/* files.json's files as assets: distinct names, doom.lisp among them, each of the program's QFASL files with
   its source; DoomError otherwise. */
export function doomAssets(index: unknown): Asset[] {
  const files = typeof index === "object" && index !== null ? (index as Record<string, unknown>).files : undefined;
  if (!Array.isArray(files) || files.length === 0 || files.length > DOOM_FILES_MAX)
    throw new DoomError(`${DOOM_INDEX}: no list of 1 to ${DOOM_FILES_MAX} files`);
  const entries = files.map(fileEntry);
  const names = new Set(entries.map((entry) => entry.file));
  if (names.size !== entries.length) throw new DoomError(`${DOOM_INDEX}: a file is listed twice`);
  if (!names.has(ENTRY)) throw new DoomError(`${DOOM_INDEX}: no ${ENTRY}`);
  const assets: Asset[] = entries.map((entry) => ({ ...factsFor(entry.file, names), ...entry }));
  if (assets.reduce((sum, asset) => sum + asset.size, 0) > UPLOAD_TOTAL_MAX)
    throw new DoomError(`${DOOM_INDEX}: more than the uploads may hold in all`);
  return assets;
}

/* The response for a path under the page, past the HTTP cache; DoomError if the fetch fails. */
async function get(host: DoomHost, path: string): Promise<Response> {
  try {
    return await host.fetch(new URL(path, host.base).href, { mode: "same-origin", cache: "no-store" });
  } catch (error) {
    throw new DoomError(`${path}: the fetch failed (${String(error)})`);
  }
}

/* The build's Doom files, or null when it serves none (files.json answers 404); DoomError for any other failure. */
export async function findDoom(host: DoomHost): Promise<Asset[] | null> {
  const response = await get(host, DOOM_INDEX);
  if (response.status === 404) return null;
  if (!response.ok) throw new DoomError(`${DOOM_INDEX}: ${response.status} ${response.statusText}`);
  let index: unknown;
  try {
    index = await response.json();
  } catch (error) {
    throw new DoomError(`${DOOM_INDEX}: not JSON (${String(error)})`);
  }
  return doomAssets(index);
}

/* The asset's bytes, refused unless their size and SHA-256 are the list's. */
async function checked(host: DoomHost, asset: Asset): Promise<Uint8Array<ArrayBuffer>> {
  const response = await get(host, asset.path);
  if (!response.ok) throw new DoomError(`${asset.file}: ${response.status} ${response.statusText}`);
  const bytes = new Uint8Array(await response.arrayBuffer());
  if (bytes.byteLength !== asset.size) throw new DoomError(`${asset.file}: ${bytes.byteLength} bytes, not the list's ${asset.size}`);
  const digest = Array.from(new Uint8Array(await crypto.subtle.digest("SHA-256", bytes)),
    (b) => b.toString(16).padStart(2, "0")).join("");
  if (digest !== asset.sha256) throw new DoomError(`${asset.file}: its SHA-256 is ${digest}, not the list's ${asset.sha256}`);
  return bytes;
}

/* The files, fetched in order and each checked; progress is told the file about to be fetched and how many came before it. */
export async function fetchDoom(assets: readonly Asset[], host: DoomHost,
  progress: (file: string, done: number) => void): Promise<{ name: string; bytes: Uint8Array<ArrayBuffer> }[]> {
  const files: { name: string; bytes: Uint8Array<ArrayBuffer> }[] = [];
  for (const asset of assets) {
    progress(asset.file, files.length);
    files.push({ name: asset.file, bytes: await checked(host, asset) });
  }
  return files;
}
