// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// The machine's assets (design.md 10.3, 15): the boot PROM and the release
// disk, which the worker fetches from this origin, or a disk file the user
// picked in their place. Each asset's bytes are checked against the page's
// manifest (web/asset-manifest.ts, generated from profiles/100/sources.lock)
// before any of them is used: no more and no fewer bytes than its size,
// then its SHA-256. A checked asset is kept in the Cache API for offline
// use, under a key that carries its digest; a cached copy is checked the
// same way at every use, and one that fails is deleted and fetched again,
// so a damaged or planted entry is never used. A fetch or check that fails
// is an AssetError, which ends the start; nothing falls back silently.
//
// The release disk is the pinned release file unchanged, gzip-compressed;
// it is decompressed after its check, into a buffer sized by the gzip
// trailer and bounded by the largest disk the protocol accepts. It and a
// user disk keep their changes in separate overlays (web/block-store.ts),
// so neither is ever applied to the other; the release disk's overlay is
// named by its manifest digest, a user disk's by the SHA-256 of its bytes.
// Each world's release disk has its own overlay directory
// (releaseOverlay), which holds its saved session too, so switching
// worlds loses neither (docs/worlds.md 3.6).

import { OVERLAY_DIRECTORY, USER_OVERLAY_DIRECTORY } from "./block-store.ts";
import { BLOCK_BYTES } from "./core.ts";
import { DISK_MAX_BYTES, type DiskChoice } from "./protocol.ts";

/* One asset, as the manifest pins it. */
export type Asset = {
  name: string; /* for people: "release disk" */
  file: string; /* the file name the release gives it */
  path: string; /* where the page serves it, relative to the page */
  size: number;
  sha256: string; /* lower-case hex */
  license: string; /* an SPDX expression */
  notice: string; /* the notice the page shows beside it */
  licenseText: string; /* where the page serves the licence's text, relative to the page */
  source: string; /* where the page serves its corresponding source, relative to the page */
  licenseNote?: string; /* on what ground the licence is recorded, when the world's lock says */
};

/*
 * The release pack (docs/chaosnet-peer.md 6.2), which the page never
 * fetches whole: it fetches the index, checks it against index.sha256,
 * then each entry on demand (web/pack.ts), verified by the index's digests.
 */
export type PackAsset = Asset & { index: { size: number; sha256: string } };

/*
 * The release disk, the boot PROM, the Listener checkpoint (design.md
 * 11.2), which the release disk starts from (null: a world that
 * cold-boots), and the release pack the Chaosnet peer serves.
 */
export type AssetManifest = { disk: Asset; prom: Asset; checkpoint: Asset | null; pack: PackAsset; t1: Asset };

/* A Fossil check-in a built source archive takes (docs/worlds.md 3.5). */
export type SourceInput = {
  name: string;
  url: string; /* the repository */
  checkin: string; /* the full check-in hash */
  directory?: string; /* the directory of the check-in the archive takes; the whole tree when absent */
  license: string; /* an SPDX expression */
  licenseNote?: string;
};

/*
 * A world's source archive, served beside its assets as their
 * corresponding source; never loaded. A downloaded archive names the URL
 * it was pinned from, a built one the check-ins it was built from.
 */
export type SourceArchive = {
  name: string; /* for people: "source archive" */
  file: string;
  path: string; /* where the page serves it, relative to the page */
  size: number;
  sha256: string; /* lower-case hex */
  license: string; /* an SPDX expression */
  licenseText: string; /* where the page serves the licence's text, relative to the page */
  upstream?: string; /* the URL it was pinned from, shown as provenance */
  inputs?: readonly SourceInput[];
  licenseNote?: string;
};

/*
 * One world's group of the manifest (docs/worlds.md 3.5, 3.6): the roots
 * of its tree as the guest reaches them, the SHA-256 of its disk image
 * (which pairs a disk with its world), its assets, and the name of its
 * function-name table, page material served beside the page.
 */
export type WorldAssets = {
  name: string; /* the world record's name: "100" */
  title: string; /* "System 100.0" */
  tree: readonly string[]; /* "/tree/" */
  diskImageSha256: string;
  disk: Asset;
  checkpoint: Asset | null; /* null: the world cold-boots */
  pack: PackAsset;
  functionNames: string;
  source: SourceArchive;
};

/* A fetch or check of an asset failed; the machine does not start. */
export class AssetError extends Error {}

/* The part of a Cache (the Cache API) the loader uses. Keys are absolute URLs. */
export interface AssetCache {
  match(key: string): Promise<Response | undefined>;
  put(key: string, response: Response): Promise<void>;
  delete(key: string): Promise<boolean>;
  keys(): Promise<ReadonlyArray<Request>>;
}

export type AssetHost = {
  manifest: AssetManifest;
  fetch: (url: string, init: RequestInit) => Promise<Response>;
  /* Undefined where the browser offers no Cache API: every start fetches. */
  cache: AssetCache | undefined;
  /* The URL the manifest's paths are relative to: the worker's, which is served beside the page. */
  base: string;
  notice: (text: string) => void;
};

/* What the machine powers on from. */
export type BootImages = {
  prom: Uint8Array<ArrayBuffer>;
  disk: Uint8Array<ArrayBuffer>;
  /* The SHA-256 that names the disk's base in its overlay's header. */
  digest: Uint8Array<ArrayBuffer>;
  /* The SHA-256 of the disk's bytes as loaded, before any overlay: the base a state image names. */
  base: Uint8Array<ArrayBuffer>;
  /* The disk is the release disk, which the Listener checkpoint was taken on. */
  release: boolean;
  /* The directory of the disk's overlay. */
  overlay: string;
};

/* The Cache API cache that holds the assets. */
export const ASSET_CACHE = "webcadr-assets";

/*
 * The directory of a world's release disk's overlay, from the world's name
 * alone: System 100's is OVERLAY_DIRECTORY, the name its stored sessions
 * carry, every other world's that name with its own.
 */
export const releaseOverlay = (world: string): string =>
  world === "100" ? OVERLAY_DIRECTORY : `${OVERLAY_DIRECTORY}-${world}`;

/*
 * The PROM and the chosen disk, each checked, and the overlay the disk's
 * changes go to: a release disk's is overlay, a user disk's its own.
 */
export async function loadImages(choice: DiskChoice, host: AssetHost, overlay: string): Promise<BootImages> {
  const prom = await loadAsset(host.manifest.prom, host);
  if (choice.kind === "user") {
    const disk = new Uint8Array(choice.bytes);
    if (disk.length % BLOCK_BYTES !== 0) throw new AssetError(`the disk file is not whole ${BLOCK_BYTES}-byte blocks`);
    const digest = await sha256(disk);
    return { prom, disk, digest, base: digest, release: false, overlay: USER_OVERLAY_DIRECTORY };
  }
  const packed = await loadAsset(host.manifest.disk, host);
  const disk = await gunzipDisk(packed, DISK_MAX_BYTES);
  return { prom, disk, digest: hexBytes(host.manifest.disk.sha256), base: await sha256(disk), release: true, overlay };
}

/*
 * The asset's checked bytes: the cached copy when it passes the checks,
 * else the network's, which is then cached. A cache that fails to answer
 * or to store is told to the page and otherwise ignored.
 */
export async function loadAsset(asset: Asset, host: AssetHost): Promise<Uint8Array<ArrayBuffer>> {
  const key = cacheKey(asset, host.base);
  const cached = await tryCache(host, `the cached ${asset.file} could not be read`, (c) => c.match(key));
  if (cached !== undefined) {
    try {
      return await checkedBody(asset, cached);
    } catch (error) {
      /* A wrong size or digest, or a body the cache cannot read back: either way the copy is not used. */
      host.notice(`the cached copy failed its check and is fetched again: ${error instanceof Error ? error.message : String(error)}`);
      await tryCache(host, `the cached ${asset.file} could not be deleted`, (c) => c.delete(key));
    }
  }
  let response: Response;
  try {
    /* Past the HTTP cache, which could hold another release's copy; the Cache API is the store of record. */
    response = await host.fetch(new URL(asset.path, host.base).href, { mode: "same-origin", cache: "no-store" });
  } catch (error) {
    throw new AssetError(`${asset.file}: the fetch failed (${String(error)}); ` +
      "the page needs the network until each asset has loaded once");
  }
  if (!response.ok) throw new AssetError(`${asset.file}: ${response.status} ${response.statusText}`);
  const bytes = await checkedBody(asset, response);
  await tryCache(host, `${asset.file} is not kept for offline use`, (c) => c.put(key, new Response(bytes)));
  return bytes;
}

/*
 * Deletes the cached copies of the manifest's assets under another
 * digest, such as a previous release's disk. Keys at other paths, such as
 * another asset's or another deployment's on this origin, are left alone.
 */
export async function pruneCache(host: AssetHost): Promise<void> {
  const { disk, prom, checkpoint, t1 } = host.manifest;
  const current = new Map([disk, prom, checkpoint, t1].filter((asset) => asset !== null).map((asset) =>
    [new URL(asset.path, host.base).href, cacheKey(asset, host.base)]));
  const keys = await tryCache(host, "the asset cache could not be listed", (c) => c.keys());
  for (const { url } of keys ?? []) {
    const path = new URL(url);
    path.search = "";
    const wanted = current.get(path.href);
    if (wanted !== undefined && wanted !== url)
      await tryCache(host, "a stale cached asset could not be deleted", (c) => c.delete(url));
  }
}

/* The asset's cache key: its URL, with its digest so another manifest's copy never matches. */
const cacheKey = (asset: Asset, base: string): string =>
  new URL(`${asset.path}?sha256=${asset.sha256}`, base).href;

/* Runs an operation on the cache, if any; a failure is told to the page and answers undefined. */
async function tryCache<T>(host: AssetHost, what: string, op: (cache: AssetCache) => Promise<T>): Promise<T | undefined> {
  if (host.cache === undefined) return undefined;
  try {
    return await op(host.cache);
  } catch (error) {
    host.notice(`${what}: ${String(error)}`);
    return undefined;
  }
}

/* The response's body, read into a buffer of the asset's size and refused once it passes it, then its digest checked. */
async function checkedBody(asset: Asset, response: Response): Promise<Uint8Array<ArrayBuffer>> {
  const bytes = await readExactly(response.body, asset.size, asset.file);
  const digest = await sha256(bytes);
  if (hex(digest) !== asset.sha256)
    throw new AssetError(`${asset.file}: its SHA-256 is ${hex(digest)}, not the manifest's ${asset.sha256}`);
  return bytes;
}

/* Exactly size bytes from the stream; a longer stream is cancelled at the first byte past them. */
async function readExactly(stream: ReadableStream<Uint8Array> | null, size: number, what: string):
    Promise<Uint8Array<ArrayBuffer>> {
  const bytes = new Uint8Array(size);
  let at = 0;
  if (stream !== null) {
    const reader = stream.getReader();
    for (let part = await reader.read(); !part.done; part = await reader.read()) {
      if (part.value.length > size - at) {
        await reader.cancel();
        throw new AssetError(`${what}: longer than ${size} bytes`);
      }
      bytes.set(part.value, at);
      at += part.value.length;
    }
  }
  if (at !== size) throw new AssetError(`${what}: ${at} bytes, not ${size}`);
  return bytes;
}

/*
 * The disk in a gzip file: its size is the trailer's (the size modulo
 * 2^32), which must be whole blocks and at most max, and decompression
 * must give exactly that many bytes.
 */
export async function gunzipDisk(packed: Uint8Array<ArrayBuffer>, max: number): Promise<Uint8Array<ArrayBuffer>> {
  const GZIP_MIN_BYTES = 18; /* a 10-byte header and an 8-byte trailer */
  if (packed.length < GZIP_MIN_BYTES || packed[0] !== 0x1f || packed[1] !== 0x8b)
    throw new AssetError("the release disk is not a gzip file");
  const size = new DataView(packed.buffer, packed.byteOffset, packed.length).getUint32(packed.length - 4, true);
  if (size === 0 || size > max || size % BLOCK_BYTES !== 0)
    throw new AssetError(`the release disk's size, ${size} bytes, is not whole ${BLOCK_BYTES}-byte blocks of at most ${max}`);
  try {
    return await readExactly(new Blob([packed]).stream().pipeThrough(new DecompressionStream("gzip")), size, "the release disk");
  } catch (error) {
    if (error instanceof AssetError) throw error;
    throw new AssetError(`the release disk does not decompress: ${String(error)}`);
  }
}

async function sha256(bytes: Uint8Array<ArrayBuffer>): Promise<Uint8Array<ArrayBuffer>> {
  if (crypto.subtle === undefined) throw new AssetError("this page is not in a secure context, so it cannot check digests");
  return new Uint8Array(await crypto.subtle.digest("SHA-256", bytes));
}

export const hex = (bytes: Uint8Array): string => Array.from(bytes, (b) => b.toString(16).padStart(2, "0")).join("");

function hexBytes(text: string): Uint8Array<ArrayBuffer> {
  if (!/^[0-9a-f]{64}$/.test(text)) throw new AssetError(`the manifest's digest ${text} is not a SHA-256`);
  return Uint8Array.from(text.match(/../g) ?? [], (pair) => parseInt(pair, 16));
}
