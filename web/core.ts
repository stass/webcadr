// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// The Wasm core's interface as its hosts see it (src/host/wasm.c;
// docs/build.md, The Wasm machine interface): the exports' types and the
// small pieces every host needs to drive them, shared by the browser
// worker (web/worker.ts), the Node host (tools/wasm-boot.mjs) and the
// Wasm self-test. Plain ECMAScript with no DOM, worker or Node API, so
// Node runs it unchanged by stripping its types.

import type { DiskSource } from "./block-store.ts";
import { MOUSE_WORDS } from "./pointer.ts";
import { NAME_MAX } from "./protocol.ts";

/* The disk's block size in bytes (LM_DISK_BLOCK_BYTES). */
export const BLOCK_BYTES = 1024;

/* lm_run's statuses (lm_cadr_status_t). */
export const Status = {
  OK: 0,
  UNIMPLEMENTED: 1,
  HALT: 2,
  FAULT: 3,
  BUDGET: 4,
  BOUNDARY: 5,
} as const;

/* lm_offer_key's answers (lm_cadr_iob_key_t), -1 for no interactive machine. */
export const KeyOffer = { TAKEN: 0, BUSY: 1, REFUSED: 2, NO_MACHINE: -1 } as const;

/* The exports a host uses; addresses and sizes are i32, counts u64 (bigint). */
export interface CoreExports {
  memory: WebAssembly.Memory;
  lm_alloc(size: number): number;
  lm_error(): number;
  lm_create(prom: number, promSize: number, diskBlocks: number, log: number, logSize: number,
    overlayBlocks: number, writeGeneration: bigint): number;
  lm_run(steps: bigint, boundary: bigint): number;
  lm_steps(): bigint;
  lm_icount(): bigint;
  lm_vtime(): bigint;
  lm_stop_cause(): number;
  lm_stop_upc(): number;
  lm_stop_word(): bigint;
  lm_set_interactive(): number;
  lm_advance_time(vtime: bigint): number;
  lm_offer_key(word: number): number;
  lm_mouse(dx: number, dy: number, switches: number): number;
  /*
   * Address of seven u32 words, refreshed at each call and read between
   * slices (0 with no machine): A memory 115, 116, 117, 552, 553 (cursor
   * state, X, Y, the 764104 and 764106 words at the guest's last reading;
   * LM_A_MEM_MOUSE_* in include/lm/address_layout.h), then the 764104 and 764106 words the board
   * holds now. Changes nothing in the machine.
   */
  lm_mouse_observe(): number;
  /**
   * The micro-PC of the next step, with bit 14 set while the PROM is the
   * fetch source; -1 with no machine (docs/inside-view.md 3.2). Changes
   * nothing.
   */
  lm_micro_pc(): number;
  /**
   * Fills `capacity` bytes at `out` with the snapshot of the parts
   * `parts` selects (include/lm/observe.h; docs/inside-view.md 3.3) and
   * returns the record's length; 0, with lm_error set, with no machine, for
   * a buffer outside the memory or one too small for the record's head. Changes nothing in the
   * machine.
   */
  lm_observe(parts: number, selected: number, out: number, capacity: number): number;
  lm_framebuffer(): number;
  lm_framebuffer_words(): number;
  lm_tv_mode(): number;
  lm_disk_write_generation(): bigint;
  lm_disk_take_dirty(from: number): number;
  lm_disk_overlay_block(block: number): number;
  lm_save_state(): number;
  lm_saved_size(): number;
  lm_declare_base(sha256: number): number;
  lm_set_overlay(id: number): number;
  lm_load_state(image: number, size: number): number;
  lm_peer_attach(index: number, indexSize: number, fileSize: number): number;
  lm_pack_next_fetch(): number;
  lm_pack_fetched(first: number): number;
  lm_pack_fetch_failed(first: number): number;
  lm_upload_reserve(name: number, nameSize: number, size: number): number;
  lm_upload_add(): number;
  /* T1 (docs/design-ucode-compiler.md 7; web/t1.ts): the table a module's blocks fill, and its offer. */
  __indirect_function_table: WebAssembly.Table;
  lm_t1_abi(): number;
  lm_t1_claim(digest: number): number;
  lm_t1_offer(): number;
  /* Steps retired in compiled code since power-on or the last state load. */
  lm_t1_compiled_steps(): bigint;
}

/*
 * The lm_host.time_of_day import: the host's clock in whole seconds since
 * 1970-01-01 GMT, which the interactive peer answers TIME with.
 */
export const timeOfDay = (): bigint => BigInt(Math.floor(Date.now() / 1000));

/*
 * The lm_host.download_* imports, the browser's download sink
 * (src/host/wasm.c; web/downloads.ts): begin answers a nonzero handle or
 * 0 to refuse the file, append nonzero to take the bytes or 0 to refuse
 * them. None throws.
 */
export interface DownloadImports {
  download_begin(name: number, nameSize: number, mode: number): number;
  download_append(file: number, bytes: number, count: number): number;
  download_finish(file: number): void;
  download_discard(file: number): void;
}

/* A sink that refuses every file, so each write under /download/ gets NMR: for a core with no page. */
export const NO_DOWNLOADS: DownloadImports = {
  download_begin: () => 0,
  download_append: () => 0,
  download_finish: () => undefined,
  download_discard: () => undefined,
};

/* Each core's buffer for an upload's name, allocated once: room for the longest name the core takes (NAME_MAX) and one byte more. */
const nameBuffers = new WeakMap<CoreExports, number>();
const NAME_BUFFER_BYTES = NAME_MAX + 1;

/*
 * Adds the user's file, named name and holding bytes, to the peer's
 * upload store at /upload/ (docs/chaosnet-peer.md 6.3), between slices:
 * the core checks it and only then allocates its bytes
 * (lm_upload_reserve), which are copied in and added (lm_upload_add).
 * Throws CoreError with the core's reason on a refusal. The name goes to
 * the core as UTF-8, whose bytes past 0x7f the core's name rule refuses,
 * through one buffer per core, so a refused upload takes no memory.
 */
export function upload(core: CoreExports, name: string, bytes: Uint8Array): void {
  const encoded = new TextEncoder().encode(name);
  if (encoded.length > NAME_BUFFER_BYTES) throw new CoreError(`the name is longer than ${NAME_BUFFER_BYTES} bytes`);
  const buffer = nameBuffers.get(core) ?? place(core, new Uint8Array(NAME_BUFFER_BYTES));
  nameBuffers.set(core, buffer);
  new Uint8Array(core.memory.buffer, buffer, encoded.length).set(encoded);
  const address = core.lm_upload_reserve(buffer, encoded.length, bytes.length) >>> 0;
  if (address === 0) throw refusal(core);
  new Uint8Array(core.memory.buffer, address, bytes.length).set(bytes);
  if (!core.lm_upload_add()) throw refusal(core);
}

/*
 * Attaches the Chaosnet peer, serving the pack whose checked index is
 * index and whose whole size is fileSize (lm_peer_attach). Throws
 * CoreError with the core's reason on a refusal.
 */
export function attachPeer(core: CoreExports, index: Uint8Array, fileSize: number): void {
  if (!core.lm_peer_attach(place(core, index), index.length, fileSize)) throw refusal(core);
}

/* A refusal by the core or a host-side check, with the reason as text. */
export class CoreError extends Error {}

/* The NUL-terminated ASCII string at address in memory; empty when none is there. */
export function readCString(memory: WebAssembly.Memory, address: number): string {
  const bytes = new Uint8Array(memory.buffer);
  const end = bytes.indexOf(0, address);
  return new TextDecoder("ascii").decode(bytes.subarray(address, end < 0 ? address : end));
}

/* The core's reason for its last refusal (lm_error) as a CoreError. */
export function refusal(core: Pick<CoreExports, "memory" | "lm_error">): CoreError {
  return new CoreError(readCString(core.memory, core.lm_error() >>> 0));
}

/* Copies bytes into a buffer the core allocates and returns its address; throws when memory is out. */
export function place(core: Pick<CoreExports, "memory" | "lm_alloc">, bytes: Uint8Array): number {
  const address = core.lm_alloc(bytes.length) >>> 0;
  if (address === 0 && bytes.length > 0) throw new CoreError("out of Wasm memory");
  new Uint8Array(core.memory.buffer, address, bytes.length).set(bytes);
  return address;
}

/*
 * The lm_host.disk_read import over a disk of `blocks` blocks: checks the
 * core's request against the disk and the memory, then has fill copy the
 * blocks from byte `offset` of the disk into view, returning false on a
 * failure. The import's contract (src/host/wasm.c): 0 when every block is
 * read, else 1; it never throws.
 */
export function diskReader(blocks: number, memory: () => WebAssembly.Memory,
  fill: (view: Uint8Array, offset: number) => boolean): (block: number, n: number, dst: number) => number {
  return (block, n, dst) => {
    [block, n, dst] = [block >>> 0, n >>> 0, dst >>> 0];
    const length = n * BLOCK_BYTES;
    if (n === 0 || block + n > blocks || dst + length > memory().buffer.byteLength) return 1;
    try {
      return fill(new Uint8Array(memory().buffer, dst, length), block * BLOCK_BYTES) ? 0 : 1;
    } catch {
      return 1;
    }
  };
}

/*
 * Instantiates the core over a disk held in memory, powers the machine on
 * with the PROM image and no event log, and sets interactive time. The
 * overlay holds every block of the disk, so it never fills. The disk's
 * write generation starts at writeGeneration: the saved overlay's when
 * disk is the base with that overlay applied (design.md 10.2). The core
 * reads disk until it is discarded, so the caller does not change it.
 * downloads makes the download sink's imports over the core's memory.
 * Throws CoreError with the core's reason on a refusal.
 */
export async function createInteractive(module: Uint8Array<ArrayBuffer>, prom: Uint8Array, disk: Uint8Array,
  writeGeneration = 0n, downloads: (memory: () => WebAssembly.Memory) => DownloadImports = () => NO_DOWNLOADS,
): Promise<CoreExports> {
  if (writeGeneration < 0n || writeGeneration >= 1n << 63n)
    throw new CoreError("the write generation is not below 2^63");
  if (disk.length === 0 || disk.length % BLOCK_BYTES !== 0)
    throw new CoreError(`the disk is not a whole number of ${BLOCK_BYTES}-byte blocks`);
  const blocks = disk.length / BLOCK_BYTES;
  let core: CoreExports | undefined;
  const read = diskReader(blocks, () => core!.memory, (view, offset) => {
    view.set(disk.subarray(offset, offset + view.length));
    return true;
  });
  const { instance } = await WebAssembly.instantiate(module, {
    lm_host: { disk_read: read, time_of_day: timeOfDay, ...downloads(() => core!.memory) },
  });
  core = instance.exports as unknown as CoreExports;
  const refused = () => refusal(core!);
  if (!core.lm_create(place(core, prom), prom.length, blocks, 0, 0, blocks, writeGeneration)) throw refused();
  if (!core.lm_set_interactive()) throw refused();
  return core;
}

/*
 * The core's disk as the write-behind sees it (web/block-store.ts
 * DiskSource), read between slices only: a block's content is its overlay
 * copy in the core's memory when it has one, else the base's, `base`
 * being the disk createInteractive was given.
 */
export function coreDisk(core: CoreExports, base: Uint8Array): DiskSource {
  const blocks = base.length / BLOCK_BYTES;
  return {
    blocks,
    generation: () => core.lm_disk_write_generation(),
    takeDirty: (from) => core.lm_disk_take_dirty(from) >>> 0,
    read: (block, into) => {
      const copy = core.lm_disk_overlay_block(block) >>> 0;
      into.set(copy === 0
        ? base.subarray(block * BLOCK_BYTES, (block + 1) * BLOCK_BYTES)
        : new Uint8Array(core.memory.buffer, copy, BLOCK_BYTES));
    },
  };
}

/*
 * The state images of the machine (docs/state-contract.md; src/host/wasm.c),
 * each called between slices. declareBase names the base disk by the
 * SHA-256 of its bytes before any saved overlay is applied; setOverlay
 * names the persistent overlay the disk's writes go to (a nonzero
 * 16-byte identifier), after which an image records the overlay's
 * identifier and write generation instead of its blocks; loadState loads
 * an image, changing nothing when it is refused; saveState copies out an
 * image of the machine now. Each throws CoreError with the core's reason
 * on a refusal.
 */
export function declareBase(core: CoreExports, sha256: Uint8Array): void {
  if (sha256.length !== 32) throw new CoreError("a base digest is 32 bytes");
  if (!core.lm_declare_base(place(core, sha256))) throw refusal(core);
}

export function setOverlay(core: CoreExports, id: Uint8Array): void {
  if (id.length !== 16) throw new CoreError("an overlay identifier is 16 bytes");
  if (!core.lm_set_overlay(place(core, id))) throw refusal(core);
}

export function loadState(core: CoreExports, image: Uint8Array): void {
  if (!core.lm_load_state(place(core, image), image.length)) throw refusal(core);
}

/*
 * The seven words lm_mouse_observe reads (web/pointer.ts MouseWords), a
 * view into the core's memory valid until the next call into the core;
 * null with no machine, or for an address that is not an aligned run of
 * seven words inside the memory.
 */
export function mouseWords(core: Pick<CoreExports, "memory" | "lm_mouse_observe">): Uint32Array | null {
  const address = core.lm_mouse_observe() >>> 0;
  const bytes = MOUSE_WORDS * 4;
  if (address === 0 || address % 4 !== 0 || address > core.memory.buffer.byteLength - bytes) return null;
  return new Uint32Array(core.memory.buffer, address, MOUSE_WORDS);
}

export function saveState(core: CoreExports): Uint8Array<ArrayBuffer> {
  const address = core.lm_save_state() >>> 0;
  if (address === 0) throw refusal(core);
  return new Uint8Array(core.memory.buffer, address, core.lm_saved_size() >>> 0).slice();
}
