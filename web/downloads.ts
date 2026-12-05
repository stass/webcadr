// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// The browser's download sink (docs/chaosnet-peer.md 6.4, 10): the
// worker's side of the core's lm_host.download_* imports. The peer
// begins a file when the guest opens one under /download/, appends its
// bytes as they arrive, and finishes it at the guest's CLOSE or discards
// it. The sink holds each file in memory the file owns, from its begin
// until the user answers the page's question about it or the peer
// discards it, and counts what it holds, open and awaiting files alike:
// it refuses a begin while it holds HELD_FILES_MAX files or once the user
// has refused further downloads, and an append that would take the held
// bytes past HELD_BYTES_MAX. A refused begin is the guest's NMR, a
// refused append its LOS (the peer then discards the file).
//
// A finished file awaits the user's answer (the page asks, one question
// at a time, web/transfers.ts): Save hands its bytes to the page, which
// saves them; Discard drops them; Refuse drops them and refuses every
// later begin. Either way the file's place is free once answered.

import type { DownloadImports } from "./core.ts";
import type { DownloadAnswer } from "./protocol.ts";

export const HELD_FILES_MAX = 16;
export const HELD_BYTES_MAX = 32 * 1024 * 1024;
/* A file's bytes fill blocks of this size, so it holds at most one partly filled block past them. */
export const FILL_BLOCK_BYTES = 64 * 1024;
/* The longest name the peer passes (docs/chaosnet-peer.md 6.1). */
const NAME_MAX = 255;
const HANDLE_MAX = 0xffff_ffff;


/* A finished file that awaits the user's answer: its handle, the guest's name for it and its length in bytes. */
export interface FinishedDownload {
  id: number;
  name: string;
  size: number;
}

interface HeldFile {
  name: string;
  blocks: Uint8Array<ArrayBuffer>[];
  size: number;
  finished: boolean;
}

export class DownloadSink {
  private readonly held = new Map<number, HeldFile>();
  private bytes = 0;
  private nextHandle = 1;
  private refusing = false;

  /* finished is told of each file the guest completed, for the page to ask about. */
  private readonly finished: (download: FinishedDownload) => void;

  constructor(finished: (download: FinishedDownload) => void) {
    this.finished = finished;
  }

  /* The files held, open or awaiting an answer, and their bytes. */
  get heldFiles(): number {
    return this.held.size;
  }

  get heldBytes(): number {
    return this.bytes;
  }

  /*
   * The core's imports over its memory. Each reads only a range that lies
   * inside the memory and never throws: a range outside it, like any
   * failure, refuses.
   */
  imports(memory: () => WebAssembly.Memory): DownloadImports {
    const view = (address: number, count: number): Uint8Array | null => {
      const buffer = memory().buffer;
      [address, count] = [address >>> 0, count >>> 0];
      return address + count <= buffer.byteLength ? new Uint8Array(buffer, address, count) : null;
    };
    /* An exception would unwind through the core mid-step, so a failure (an allocation, the finished post) refuses or is dropped. */
    const guarded = <T>(refused: T, call: () => T): T => {
      try {
        return call();
      } catch {
        return refused;
      }
    };
    return {
      download_begin: (name, nameSize, _mode) => guarded(0, () => {
        const bytes = view(name, nameSize);
        return bytes === null ? 0 : this.begin(bytes);
      }),
      download_append: (file, bytes, count) => guarded(0, () => {
        const data = view(bytes, count);
        return data !== null && this.append(file >>> 0, data) ? 1 : 0;
      }),
      download_finish: (file) => guarded(undefined, () => this.finish(file >>> 0)),
      download_discard: (file) => guarded(undefined, () => this.discard(file >>> 0)),
    };
  }

  /*
   * A new file named by name's bytes: its handle, or 0 to refuse it. The
   * peer passes only one component of characters 041-176 not starting
   * with '.'; the sink refuses any other name rather than trust that.
   */
  begin(name: Uint8Array): number {
    if (this.refusing || this.held.size >= HELD_FILES_MAX || this.nextHandle > HANDLE_MAX) return 0;
    if (name.length === 0 || name.length > NAME_MAX || name[0] === 0x2e || name.some((b) => b < 0o41 || b > 0o176 || b === 0x2f))
      return 0;
    const handle = this.nextHandle++;
    this.held.set(handle, { name: String.fromCharCode(...name), blocks: [], size: 0, finished: false });
    return handle;
  }

  /* Copies bytes into the open file handle; false refuses them (no such open file, or the held bytes would pass the limit). */
  append(handle: number, bytes: Uint8Array): boolean {
    const file = this.held.get(handle);
    if (file === undefined || file.finished || bytes.length > HELD_BYTES_MAX - this.bytes) return false;
    let at = 0;
    while (at < bytes.length) {
      /*
       * Blocks are made as bytes arrive, so every block but the last is
       * full; at a block's edge (fill 0: the last block is full, or none
       * exists) the next byte starts a new one.
       */
      const fill = file.size % FILL_BLOCK_BYTES;
      if (fill === 0) file.blocks.push(new Uint8Array(FILL_BLOCK_BYTES));
      const count = Math.min(FILL_BLOCK_BYTES - fill, bytes.length - at);
      file.blocks[file.blocks.length - 1].set(bytes.subarray(at, at + count), fill);
      file.size += count;
      this.bytes += count;
      at += count;
    }
    return true;
  }

  /* The open file handle is complete: it awaits the user's answer. */
  finish(handle: number): void {
    const file = this.held.get(handle);
    if (file === undefined || file.finished) return;
    file.finished = true;
    try {
      this.finished({ id: handle, name: file.name, size: file.size });
    } catch (error) {
      /* A file the page was not told of would never be answered, so it would hold its place for good: drop it. */
      this.drop(handle, file);
      throw error;
    }
  }

  /* The peer drops the open file handle. */
  discard(handle: number): void {
    const file = this.held.get(handle);
    if (file !== undefined && !file.finished) this.drop(handle, file);
  }

  /*
   * The user's answer about the finished file handle: for save, its bytes
   * as views over blocks the file owned, which the caller may transfer;
   * otherwise an empty list. null when no finished file has that handle.
   */
  answer(handle: number, answer: DownloadAnswer): Uint8Array<ArrayBuffer>[] | null {
    const file = this.held.get(handle);
    if (file === undefined || !file.finished) return null;
    this.drop(handle, file);
    if (answer === "refuse") this.refusing = true;
    if (answer !== "save") return [];
    const last = file.size % FILL_BLOCK_BYTES || FILL_BLOCK_BYTES;
    return file.blocks.map((block, i) => (i === file.blocks.length - 1 ? block.subarray(0, last) : block));
  }

  private drop(handle: number, file: HeldFile): void {
    this.held.delete(handle);
    this.bytes -= file.size;
  }
}
