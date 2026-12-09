// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// The disk's persistent overlay (design.md 10.2): the blocks that differ
// from the release disk, kept in the origin's storage across sessions.
// At startup BlockStore.open applies the saved overlay to the worker's
// in-memory copy of the base disk, which the core then reads; while the
// machine runs, write-behind passes save the extents the guest has
// written since the last pass. Plain ECMAScript over web/storage.ts, so
// Node tests it against an in-memory storage that can crash, fill up and
// fail a write.
//
// System 100's release disk's overlay is the directory OVERLAY_DIRECTORY,
// each other world's that name with the world's (web/assets.ts
// releaseOverlay), and a disk file the user picked has its own,
// USER_OVERLAY_DIRECTORY; each name carries the format version. An overlay directory holds:
//
//   header     two SLOT_BYTES slots, each one header record (encodeSlot):
//              the format, the disk's blocks and base digest, the overlay
//              identifier, the pass sequence number, the write generation
//              and the live set's count and CRC, with a CRC-32 of the
//              record. Pass s writes slot s % 2, so the other slot keeps
//              the previous header; the valid slot with the higher
//              sequence number is the header.
//   e<x>.<s>   extent x, blocks [x * EXTENT_BLOCKS, (x + 1) * EXTENT_BLOCKS)
//              of the disk (the last extent is shorter when the disk is
//              not a whole number of extents), as pass s wrote it.
//
// An extent's live file is its file with the highest pass at or below the
// header's; extents with none are the base's. The header names its live
// set by count and CRC, so a missing or extra live file is refused, never
// read as the base's. A pass never overwrites a live file: it writes each
// changed extent under the next pass number, flushes it, and only then
// writes the header naming that pass, so a crash at any point leaves the
// old header with its files intact or the new one with its files complete.
// Files a header does not make live are removed after the header lands,
// and again at the next open once the overlay has passed its checks.
// The guarantee holds when the worker or the tab ends at any point. The
// file system flushes file contents but offers no barrier for directory
// entries, so after a crash of the whole system a lost entry can leave a
// header naming a file that is gone; open then refuses the overlay, as it
// refuses any damage, rather than guessing.
//
// A new overlay's first header (pass 0) is written by its first pass,
// before that pass's extents, so a session that never writes (or whose
// disk the core refuses) leaves the directory unclaimed.
//
// A saved overlay is untrusted input: open checks the header's fields, the
// live set, and every live extent's size before it changes the base or
// removes a file, and refuses rather than guesses; nothing here clears or
// reseeds an overlay it refuses. Names that are not of the e<x>.<s> form
// are not the overlay's and are left alone. Open reads the directory's
// names one at a time and refuses a directory with more of them than a
// pass can leave (two files an extent and the header) plus
// FOREIGN_NAMES_MAX, so a vast directory cannot stall the worker.
//
// Reset (resetOverlay) is the user's action, and the one way an overlay is
// discarded: it removes the overlay's directory, so the next open starts a
// new overlay over the base. An interrupted reset leaves the overlay
// whole, or part of its files, which open refuses (a header naming files
// that are gone, or extents with no header); the next reset finishes the
// job. It works on any overlay open refuses, which is how the user
// recovers one.
//
// One tab owns the overlay, by the Web Lock the worker takes before it
// touches storage (web/storage.ts claimStorage). The store also holds the
// header file open from open() to close(). The file system lets one handle
// have a file at a time, so a second store over the same overlay fails at
// open, before it reads or removes anything.
//
// A failed pass (a full quota, a failed write) stops the store for the
// session, and the page is told: the saved overlay stays at the last
// header that landed, which the next session opens.

import { BLOCK_BYTES } from "./core.ts";
import { describeStorageError, type StorageDir, type StorageFile, type StorageRoot } from "./storage.ts";

/* The overlays' directories, for the release disk and for a user's disk: each name carries the format version, FORMAT_VERSION. */
export const OVERLAY_DIRECTORY = "disk-overlay-v1";
export const USER_OVERLAY_DIRECTORY = "user-disk-overlay-v1";
/* The Web Lock a tab holds to own every overlay (web/storage.ts claimStorage). */
export const OVERLAY_LOCK = "disk-overlays";
export const EXTENT_BLOCKS = 64;
export const HEADER_FILE = "header";
export const SLOT_BYTES = 4096;
const FORMAT_VERSION = 1;
const MAGIC = new TextEncoder().encode("WCADRDSK");
export const DIGEST_BYTES = 32;
export const ID_BYTES = 16;
/*
 * The record, little-endian: magic (8), version, blocks, extent blocks and
 * live count (u32 each), sequence and generation (u64 each), identifier,
 * digest, live CRC (u32), then the record's CRC (u32).
 */
const RECORD_BYTES = 8 + 4 * 4 + 8 + 8 + ID_BYTES + DIGEST_BYTES + 4 + 4;
const GENERATION_LIMIT = 1n << 63n;
/* Pass numbers stay below this, which the names' fifteen digits hold. */
export const SEQ_LIMIT = 10 ** 15;
const EXTENT_NAME = /^e(0|[1-9][0-9]{0,6})\.([1-9][0-9]{0,14})$/;
/* The names other than the overlay's that open accepts in its directory. */
export const FOREIGN_NAMES_MAX = 16;

/*
 * The core's disk as a pass reads it, between slices only (web/core.ts
 * coreDisk): the write generation, the next block whose content may
 * differ from what the host last took (takeDirty clears its mark;
 * `blocks` when none is left), and a block's current content.
 */
export interface DiskSource {
  readonly blocks: number;
  generation(): bigint;
  takeDirty(from: number): number;
  read(block: number, into: Uint8Array): void;
}

/* A saved overlay refused at open, or a pass that failed; the message is for the page. */
export class StoreError extends Error {}

/* A saved overlay refused at open because it was made for another disk image: it is whole, for that image. */
export class OtherDiskError extends StoreError {}

/* One header slot's fields. */
export interface Header {
  blocks: number;
  digest: Uint8Array;
  id: Uint8Array;
  seq: number;
  generation: bigint;
  liveCount: number;
  liveCrc: number;
}

/* Each saved extent's live pass. */
type LiveSet = Map<number, number>;

let crcTable: Uint32Array | undefined;

/* CRC-32 (IEEE 802.3, reflected, as zlib computes it). */
export function crc32(bytes: Uint8Array): number {
  crcTable ??= Uint32Array.from({ length: 256 }, (_, n) => {
    let c = n;
    for (let k = 0; k < 8; k++) c = c & 1 ? 0xedb88320 ^ (c >>> 1) : c >>> 1;
    return c >>> 0;
  });
  let c = 0xffffffff;
  for (const byte of bytes) c = crcTable[(c ^ byte) & 0xff]! ^ (c >>> 8);
  return (c ^ 0xffffffff) >>> 0;
}

/* The live set's count and CRC: the CRC of its (u32 extent, u64 pass) pairs in extent order. */
function liveSignature(live: LiveSet): { liveCount: number; liveCrc: number } {
  const pairs = new DataView(new ArrayBuffer(live.size * 12));
  [...live].sort(([a], [b]) => a - b).forEach(([extent, seq], i) => {
    pairs.setUint32(i * 12, extent, true);
    pairs.setBigUint64(i * 12 + 4, BigInt(seq), true);
  });
  return { liveCount: live.size, liveCrc: crc32(new Uint8Array(pairs.buffer)) };
}

/* A header slot: the record, then zeros to SLOT_BYTES. */
export function encodeSlot(h: Header): Uint8Array {
  const slot = new Uint8Array(SLOT_BYTES);
  const view = new DataView(slot.buffer);
  slot.set(MAGIC, 0);
  view.setUint32(8, FORMAT_VERSION, true);
  view.setUint32(12, h.blocks, true);
  view.setUint32(16, EXTENT_BLOCKS, true);
  view.setUint32(20, h.liveCount, true);
  view.setBigUint64(24, BigInt(h.seq), true);
  view.setBigUint64(32, h.generation, true);
  slot.set(h.id, 40);
  slot.set(h.digest, 40 + ID_BYTES);
  view.setUint32(88, h.liveCrc, true);
  view.setUint32(RECORD_BYTES - 4, crc32(slot.subarray(0, RECORD_BYTES - 4)), true);
  return slot;
}

/*
 * The header slot `index` holds, or null when it holds none: too short,
 * another magic, or a CRC that does not match (a torn or never written
 * slot). Throws StoreError for a record whose CRC matches but whose fields
 * this store never writes: another format, a field out of range, a pass
 * that does not belong in this slot, or the reserved zero identifier.
 */
export function decodeSlot(slot: Uint8Array, index: number): Header | null {
  if (slot.length < RECORD_BYTES || MAGIC.some((byte, i) => slot[i] !== byte)) return null;
  const view = new DataView(slot.buffer, slot.byteOffset, RECORD_BYTES);
  if (view.getUint32(RECORD_BYTES - 4, true) !== crc32(slot.subarray(0, RECORD_BYTES - 4))) return null;
  const seq = view.getBigUint64(24, true);
  const generation = view.getBigUint64(32, true);
  if (view.getUint32(8, true) !== FORMAT_VERSION || view.getUint32(16, true) !== EXTENT_BLOCKS ||
      seq >= BigInt(SEQ_LIMIT) || Number(seq % 2n) !== index || generation >= GENERATION_LIMIT)
    throw new StoreError(`the saved disk's header slot ${index} is not one this page writes`);
  const id = slot.slice(40, 40 + ID_BYTES);
  if (id.every((byte) => byte === 0))
    throw new StoreError(`the saved disk's header slot ${index} names an overlay whose identifier is zero, which is reserved`);
  return {
    blocks: view.getUint32(12, true),
    digest: slot.slice(40 + ID_BYTES, 40 + ID_BYTES + DIGEST_BYTES),
    id,
    seq: Number(seq),
    generation,
    liveCount: view.getUint32(20, true),
    liveCrc: view.getUint32(88, true),
  };
}

/*
 * The header of the header file's bytes: the valid slot with the higher
 * pass; null when neither slot is valid. Throws StoreError as decodeSlot
 * does.
 */
export function decodeHeader(bytes: Uint8Array): Header | null {
  const [a, b] = [0, 1].map((i) => decodeSlot(bytes.subarray(i * SLOT_BYTES, (i + 1) * SLOT_BYTES), i));
  if (a == null || b == null) return a ?? b ?? null;
  return a.seq > b.seq ? a : b;
}

const extentName = (extent: number, seq: number) => `e${extent}.${seq}`;
const sameBytes = (a: Uint8Array, b: Uint8Array) => a.length === b.length && a.every((byte, i) => byte === b[i]);

/* Reads file into buf from byte 0; the bytes read, fewer when the file is shorter. */
function readAll(file: StorageFile, buf: Uint8Array): number {
  let done = 0;
  while (done < buf.length) {
    const n = file.read(buf.subarray(done), { at: done });
    if (!(n > 0)) break;
    done += n;
  }
  return done;
}

/* Writes bytes at byte `at` of file, all of them or throwing. */
function writeAll(file: StorageFile, bytes: Uint8Array, at: number): void {
  for (let done = 0; done < bytes.length;) {
    const n = file.write(bytes.subarray(done), { at: at + done });
    if (!(n > 0)) throw new Error("the storage wrote nothing");
    done += n;
  }
}

/* Writes a header into its pass's slot and flushes it: the commit point of a pass. */
function writeHeader(file: StorageFile, header: Header): void {
  writeAll(file, encodeSlot(header), (header.seq % 2) * SLOT_BYTES);
  file.flush();
}

/*
 * The overlay's extent files in dir. Throws StoreError for one past the
 * disk's extents, and once the directory has shown more names than a pass
 * can leave there (two files an extent and the header) and
 * FOREIGN_NAMES_MAX others, without reading the rest.
 */
async function listExtentFiles(dir: StorageDir, extents: number): Promise<Array<{ name: string; extent: number; seq: number }>> {
  const limit = 2 * extents + 1 + FOREIGN_NAMES_MAX;
  const files: Array<{ name: string; extent: number; seq: number }> = [];
  let count = 0;
  for await (const name of dir.names()) {
    if (++count > limit) throw new StoreError(`the saved disk's directory holds more than ${limit} names`);
    const match = EXTENT_NAME.exec(name);
    if (match === null) continue;
    const extent = Number(match[1]);
    if (extent >= extents) throw new StoreError(`the saved disk holds ${name}, past the disk's ${extents} extents`);
    files.push({ name, extent, seq: Number(match[2]) });
  }
  return files;
}

/* The header file's header (decodeHeader), reading at most both slots. */
function readHeader(file: StorageFile): Header | null {
  const bytes = new Uint8Array(2 * SLOT_BYTES);
  return decodeHeader(bytes.subarray(0, readAll(file, bytes)));
}

/* Each live extent's bytes, each checked for its exact size, all read before any is applied. */
async function readExtents(dir: StorageDir, live: LiveSet, blocks: number): Promise<Array<[number, Uint8Array]>> {
  const contents: Array<[number, Uint8Array]> = [];
  for (const [extent, seq] of live) {
    const length = (Math.min(blocks, (extent + 1) * EXTENT_BLOCKS) - extent * EXTENT_BLOCKS) * BLOCK_BYTES;
    const bytes = new Uint8Array(length);
    const name = extentName(extent, seq);
    const file = await dir.open(name, false);
    try {
      if (file.getSize() !== length || readAll(file, bytes) !== length)
        throw new StoreError(`the saved disk's ${name} is not ${length} bytes`);
    } finally {
      file.close();
    }
    contents.push([extent, bytes]);
  }
  return contents;
}

/* A new nonzero overlay identifier (state contract 3.7). */
function newId(): Uint8Array {
  for (;;) {
    const id = crypto.getRandomValues(new Uint8Array(ID_BYTES));
    if (id.some((byte) => byte !== 0)) return id;
  }
}

/*
 * The disk's saved overlay and its write-behind passes. open() applies it
 * to the base; save() writes one pass; close() lets the overlay go. One
 * pass runs at a time, and once a pass fails or close() is called the
 * store saves nothing more.
 */
export class BlockStore {
  private readonly dir: StorageDir;
  /* The header file, held open until close() has let the running pass end. */
  private readonly headerFile: StorageFile;
  /* The last header that landed. */
  private header: Header;
  private live: LiveSet;
  private failure: StoreError | undefined;
  /* close()'s promise, once it is called: the store saves nothing more. */
  private closing: Promise<void> | undefined;
  /* The running pass, settled once it has ended either way; undefined when none runs. */
  private pass: Promise<void> | undefined;
  /* The header file holds the header: false for a new overlay until its first pass. */
  private created: boolean;

  private constructor(dir: StorageDir, headerFile: StorageFile, header: Header, live: LiveSet, created: boolean) {
    this.dir = dir;
    this.headerFile = headerFile;
    this.header = header;
    this.live = live;
    this.created = created;
  }

  /* The write generation of the saved overlay: the one the core starts at over the applied base. */
  get generation(): bigint {
    return this.header.generation;
  }

  /* The overlay identifier (state contract 3.7). */
  get id(): Uint8Array {
    return this.header.id.slice();
  }

  /* A pass is running. */
  get busy(): boolean {
    return this.pass !== undefined;
  }

  /* Resolves once the running pass, if any, has ended either way. */
  idle(): Promise<void> {
    return this.pass ?? Promise.resolve();
  }

  /* A pass has failed or close() was called: the store saves nothing more this session. */
  get stopped(): boolean {
    return this.failure !== undefined || this.closing !== undefined;
  }

  /*
   * Opens the overlay in root's directory for a base disk named by
   * digest (a SHA-256: the release disk's manifest digest, or a user
   * disk's own), creating it when the directory holds none, and applies
   * its extents to base. Throws StoreError, base unchanged and no file removed, when the
   * overlay is for another disk or fails a check; passes a storage error
   * through, such as the one for a header file another store holds.
   */
  static async open(root: StorageRoot, base: Uint8Array, digest: Uint8Array,
      directory = OVERLAY_DIRECTORY): Promise<BlockStore> {
    if (base.length === 0 || base.length % BLOCK_BYTES !== 0 || digest.length !== DIGEST_BYTES)
      throw new RangeError("a base disk of whole blocks and a SHA-256 digest are needed");
    const blocks = base.length / BLOCK_BYTES;
    const dir = await root.directory(directory);
    const headerFile = await dir.open(HEADER_FILE, true);
    try {
      const files = await listExtentFiles(dir, Math.ceil(blocks / EXTENT_BLOCKS));
      let header = readHeader(headerFile);
      const created = header !== null;
      if (header === null) {
        if (files.length > 0) throw new StoreError("the saved disk's header is unreadable, and it holds extents");
        header = { blocks, digest: digest.slice(), id: newId(), seq: 0, generation: 0n, ...liveSignature(new Map()) };
      } else if (header.blocks !== blocks || !sameBytes(header.digest, digest)) {
        throw new OtherDiskError("the saved disk was made for another disk image");
      }
      const live: LiveSet = new Map();
      for (const { extent, seq } of files)
        if (seq <= header.seq && seq > (live.get(extent) ?? 0)) live.set(extent, seq);
      const signature = liveSignature(live);
      if (signature.liveCount !== header.liveCount || signature.liveCrc !== header.liveCrc)
        throw new StoreError("the saved disk's extent files are not the ones its header names");
      const contents = await readExtents(dir, live, blocks);
      for (const { name, extent, seq } of files)
        if (live.get(extent) !== seq) await dir.remove(name);
      for (const [extent, bytes] of contents) base.set(bytes, extent * EXTENT_BLOCKS * BLOCK_BYTES);
      return new BlockStore(dir, headerFile, header, live, created);
    } catch (error) {
      headerFile.close();
      throw error;
    }
  }

  /*
   * Lets the overlay go, for another store or a reset: no pass starts after
   * the call, and it resolves once the running pass, if any, has ended and
   * the header file is closed. Every call returns the first call's promise.
   */
  close(): Promise<void> {
    this.closing ??= (async () => {
      await this.pass;
      this.headerFile.close();
    })();
    return this.closing;
  }

  /*
   * One write-behind pass. It takes the disk's marks and copies the
   * extents they fall in and the write generation at once; writes each
   * extent as the next pass and flushes it; writes the header naming the
   * pass (the commit); then removes the files it supersedes. Does nothing
   * when the generation is the saved one. Throws StoreError with the
   * reason after a failure, and on every call after it or after close().
   */
  async save(source: DiskSource): Promise<void> {
    if (this.failure !== undefined) throw this.failure;
    if (this.closing !== undefined) throw new StoreError("the saved disk is closed");
    if (this.pass !== undefined) throw new StoreError("a pass is already running");
    if (source.blocks !== this.header.blocks) throw new RangeError("the source is not the store's disk");
    if (source.generation() === this.header.generation) return;
    const pass = this.writePass(source);
    this.pass = pass.then(() => undefined, () => undefined);
    try {
      await pass;
    } finally {
      this.pass = undefined;
    }
  }

  /* save()'s pass, once save() has checked it may run. */
  private async writePass(source: DiskSource): Promise<void> {
    try {
      const generation = source.generation();
      if (generation < 0n || generation >= GENERATION_LIMIT)
        throw new StoreError("the disk's write generation is not below 2^63");
      if (!this.created) {
        this.headerFile.truncate(0);
        writeHeader(this.headerFile, this.header);
        this.created = true;
      }
      const changed = new Set<number>();
      for (let block = source.takeDirty(0); block < source.blocks; block = source.takeDirty(block + 1))
        changed.add(Math.floor(block / EXTENT_BLOCKS));
      const copies = [...changed].sort((a, b) => a - b).map((extent) => [extent, this.copyExtent(source, extent)] as const);
      const seq = this.header.seq + 1;
      if (seq >= SEQ_LIMIT) throw new StoreError("the saved disk has run out of pass numbers");
      for (const [extent, bytes] of copies) {
        const file = await this.dir.open(extentName(extent, seq), true);
        try {
          file.truncate(0);
          writeAll(file, bytes, 0);
          file.flush();
        } finally {
          file.close();
        }
      }
      const live = new Map(this.live);
      for (const [extent] of copies) live.set(extent, seq);
      const header = { ...this.header, seq, generation, ...liveSignature(live) };
      writeHeader(this.headerFile, header);
      const superseded = copies.flatMap(([extent]) => {
        const old = this.live.get(extent);
        return old === undefined ? [] : [extentName(extent, old)];
      });
      [this.header, this.live] = [header, live];
      for (const name of superseded) await this.dir.remove(name);
    } catch (error) {
      this.failure = error instanceof StoreError ? error : new StoreError(describeStorageError(error));
      throw this.failure;
    }
  }

  /* Extent `extent`'s current content in the source: whole blocks, the last extent cut at the disk's end. */
  private copyExtent(source: DiskSource, extent: number): Uint8Array {
    const first = extent * EXTENT_BLOCKS;
    const end = Math.min(source.blocks, first + EXTENT_BLOCKS);
    const bytes = new Uint8Array((end - first) * BLOCK_BYTES);
    for (let block = first; block < end; block++)
      source.read(block, bytes.subarray((block - first) * BLOCK_BYTES, (block - first + 1) * BLOCK_BYTES));
    return bytes;
  }
}

/*
 * The least time, in ms, between two passes that slices start: while the
 * machine runs, a write is saved within about this long. A pass that ends
 * with the disk changed again, and a checkpoint (web/checkpoint.ts), start one
 * sooner.
 */
export const WRITE_BEHIND_MS = 1000;

/*
 * The write-behind (design.md 10.2). tick() starts a pass when the disk's
 * generation is not the saved one, the store runs no pass and still saves;
 * the worker calls it when the machine stops, and after each slice
 * through sliceEnded, which ticks at most once every WRITE_BEHIND_MS. A
 * pass that ends with the disk changed again ticks once more, so writes
 * made during a pass are saved even when no slice follows. saveWith runs
 * a pass at once for a state image that must pair with the saved disk
 * (web/checkpoint.ts). A failure is reported once through report, so the
 * page always knows the disk is no longer saved. close() stops it as
 * BlockStore.close does.
 */
export class WriteBehind {
  private readonly store: BlockStore;
  private readonly source: DiskSource;
  private readonly report: (text: string) => void;
  private lastSliceTick = -Infinity;
  private reported = false;

  constructor(store: BlockStore, source: DiskSource, report: (text: string) => void) {
    this.store = store;
    this.source = source;
    this.report = report;
  }

  sliceEnded(now: number): void {
    if (now - this.lastSliceTick < WRITE_BEHIND_MS) return;
    this.lastSliceTick = now;
    this.tick();
  }

  tick(): void {
    if (this.store.busy || this.store.stopped || this.source.generation() === this.store.generation) return;
    this.store.save(this.source).then(() => this.tick(), (error: unknown) => this.failed(error));
  }

  /*
   * Calls snapshot and saves the disk as it stands at that moment: waits
   * for the running pass to end, then, between slices and with nothing in
   * between, calls snapshot and starts a pass that copies the disk and its
   * write generation. Resolves to snapshot's value once the saved overlay
   * holds the generation snapshot saw, so the two name one machine state;
   * then ticks, as a pass tick starts does.
   * Rejects when snapshot throws, or with StoreError when the pass fails
   * (reported as tick reports it) or the store saves nothing more.
   */
  async saveWith<T>(snapshot: () => T): Promise<T> {
    while (this.store.busy) await this.store.idle();
    /* Stopped by a failure already reported, or closed for a reset: nothing new to tell the page. */
    if (this.store.stopped) throw new StoreError("the saved disk saves nothing more this session");
    const value = snapshot();
    const generation = this.source.generation();
    try {
      await this.store.save(this.source);
    } catch (error) {
      this.failed(error);
      throw error;
    }
    /* As after tick's passes: writes made during the pass are saved even when no slice follows. */
    this.tick();
    if (this.store.generation !== generation)
      throw new StoreError("the saved disk is not at the generation the snapshot saw");
    return value;
  }

  /* Whether the saved disk saves nothing more this session (a failed pass, or closed). */
  get stopped(): boolean {
    return this.store.stopped;
  }

  /* The disk's write generation now. */
  generation(): bigint {
    return this.source.generation();
  }

  /* The write generation the saved overlay holds. */
  savedGeneration(): bigint {
    return this.store.generation;
  }

  close(): Promise<void> {
    return this.store.close();
  }

  private failed(error: unknown): void {
    if (this.reported) return;
    this.reported = true;
    const reason = error instanceof Error ? error.message : String(error);
    this.report(`changes are no longer saved, and those since the last save are lost when this tab closes: ${reason}`);
  }
}

/*
 * Discards the saved overlay in root's directory `directory` (see the top
 * of this file): removes the whole directory. The caller holds
 * OVERLAY_LOCK and has closed any store over it.
 */
export function resetOverlay(root: StorageRoot, directory: string): Promise<void> {
  return root.remove(directory);
}

/* The disk as the source holds it now, every block in order: the image the user exports. */
export function diskImage(source: DiskSource): Uint8Array<ArrayBuffer> {
  const image = new Uint8Array(source.blocks * BLOCK_BYTES);
  for (let block = 0; block < source.blocks; block++)
    source.read(block, image.subarray(block * BLOCK_BYTES, (block + 1) * BLOCK_BYTES));
  return image;
}
