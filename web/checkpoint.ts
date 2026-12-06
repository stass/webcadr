// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// Host checkpoints (design.md 11.2): a state image of the machine, saved in
// the origin's storage beside the disk's persistent overlay, which a later
// session resumes instead of cold booting. Plain ECMAScript over
// web/storage.ts, so Node tests it against the in-memory storage.
//
// A host checkpoint does not copy the disk. The core is told the overlay's
// identifier (web/core.ts setOverlay), so the image records the identifier
// and the disk's write generation instead of blocks (state contract 3.7),
// and the core refuses to load it unless the saved overlay is that one at
// that generation. Pairing is by construction: Checkpointer.take saves the
// image and starts a write-behind pass in one step between slices
// (WriteBehind.saveWith), and writes the image only once that pass has
// landed, so a checkpoint on storage always names a generation the saved
// overlay held. Writes the guest makes after it move the overlay on; the
// checkpoint then no longer loads and the next session cold boots the
// saved disk, which is the durable state. So the running machine takes
// one, besides every CHECKPOINT_MS, once the disk has been written since
// the last and then kept still for QUIET_MS (Checkpointer.sliceEnded): a
// file saved in the local file system survives a reload, while a disk the
// collector keeps writing is left to the periodic checkpoint.
//
// A machine whose disk is ahead of the saved overlay before its first
// slice is checkpointed then (Checkpointer.started). In practice only a
// start from the shipped Listener checkpoint is ahead: its image holds the blocks its build
// wrote, which the write-behind would otherwise save within a second of
// the start with no checkpoint beside them, and a reload before the next
// checkpoint would find a saved disk with none and cold boot it.
//
// The checkpoint lives in the overlay's directory, so a reset removes it
// with the overlay. It is two slot files, CHECKPOINT_FILES, written
// alternately: a write truncates the older slot, writes the image after
// the slot's header, flushes, then writes the header (magic, sequence
// number, size and CRC-32 of the image, and a CRC-32 of the header) and
// flushes again. The valid slot with the higher sequence number is
// current, so a write the tab does not finish leaves the previous one.
// The bytes are untrusted: the slot is checked here for tearing, and the
// image by the core's reader before anything is loaded.
//
// Beside the slots, RECORD_FILE says what the saved session descends from
// and when the page last saved it (SessionRecord), so the page can tell
// the user that it resumed their session and whether an older version of
// the page made it. The record is advisory: it is written after the slot,
// a missing or malformed one reads as absent (a session an older page
// saved), and it never decides whether the image loads.
//
// At startup resume chooses where the machine starts: the host checkpoint
// when the disk has a saved overlay, else the shipped Listener checkpoint
// (decision O8), which records its own blocks and so loads only over a
// disk with no overlay, else power-on. A cold boot is always available:
// the user can ask for one, and every refusal falls back to it with a
// notice.

import { crc32, StoreError, type WriteBehind } from "./block-store.ts";
import { RESET_TEXT } from "./protocol.ts";
import type { StorageDir, StorageFile } from "./storage.ts";

/* The two slot files, in the overlay's directory. */
export const CHECKPOINT_FILES = ["checkpoint.0", "checkpoint.1"] as const;
/* The session record's file, in the overlay's directory. */
export const RECORD_FILE = "session.json";
/* The largest session record read; a larger file reads as absent. */
const RECORD_MAX_BYTES = 256;
/* "LMCKPT" and the slot format's version, 1. */
const MAGIC = [0x4c, 0x4d, 0x43, 0x4b, 0x50, 0x54, 0x00, 0x01];
export const SLOT_HEADER_BYTES = 32;
/*
 * The largest image a slot holds: a host checkpoint records no disk
 * blocks, so it is the machine's memory (8 MiB) and its fixed sections,
 * well inside this. A larger size in a header is refused before anything
 * is read.
 */
export const CHECKPOINT_MAX_BYTES = 16 << 20;
/* How long, in ms, after the last checkpoint the running machine takes one whatever the disk does. */
export const CHECKPOINT_MS = 120_000;
/* How long, in ms, the disk stays at a written generation before the running machine checkpoints it. */
export const QUIET_MS = 5000;

/* One slot's header: [0, 8) magic, [8, 16) sequence, [16, 20) size, [20, 24) image CRC, [24, 28) 0, [28, 32) header CRC. */
function encodeHeader(seq: number, image: Uint8Array): Uint8Array {
  const header = new Uint8Array(SLOT_HEADER_BYTES);
  const view = new DataView(header.buffer);
  header.set(MAGIC, 0);
  view.setBigUint64(8, BigInt(seq), true);
  view.setUint32(16, image.length, true);
  view.setUint32(20, crc32(image), true);
  view.setUint32(28, crc32(header.subarray(0, 28)), true);
  return header;
}

/* Slot `index`'s sequence number and image, or null when it is torn, not a slot, or numbered for the other file. */
function readSlot(file: StorageFile, index: number): { seq: number; image: Uint8Array<ArrayBuffer> } | null {
  const header = new Uint8Array(SLOT_HEADER_BYTES);
  if (file.read(header, { at: 0 }) !== SLOT_HEADER_BYTES) return null;
  const view = new DataView(header.buffer);
  if (MAGIC.some((byte, i) => header[i] !== byte) || view.getUint32(24, true) !== 0 ||
      view.getUint32(28, true) !== crc32(header.subarray(0, 28)))
    return null;
  const seq = view.getBigUint64(8, true);
  const size = view.getUint32(16, true);
  if (seq > BigInt(Number.MAX_SAFE_INTEGER) || Number(seq % 2n) !== index || size === 0 || size > CHECKPOINT_MAX_BYTES ||
      file.getSize() !== SLOT_HEADER_BYTES + size)
    return null;
  const image = new Uint8Array(size);
  if (file.read(image, { at: SLOT_HEADER_BYTES }) !== size || crc32(image) !== view.getUint32(20, true)) return null;
  return { seq: Number(seq), image };
}

/* The checkpoint's two slots in an overlay's directory. */
export class CheckpointSlots {
  private readonly dir: StorageDir;
  /* The current slot's sequence number, 0 when neither holds one; undefined until read() has looked. */
  private seq: number | undefined;

  constructor(dir: StorageDir) {
    this.dir = dir;
  }

  /* The current checkpoint's image; null when neither slot holds a whole one. Passes a storage error through. */
  async read(): Promise<Uint8Array<ArrayBuffer> | null> {
    let best: { seq: number; image: Uint8Array<ArrayBuffer> } | null = null;
    for (const [index, name] of CHECKPOINT_FILES.entries()) {
      const file = await this.openExisting(name);
      if (file === null) continue;
      try {
        const slot = readSlot(file, index);
        if (slot !== null && (best === null || slot.seq > best.seq)) best = slot;
      } finally {
        file.close();
      }
    }
    this.seq = best?.seq ?? 0;
    return best?.image ?? null;
  }

  /* Writes image as the next checkpoint, into the slot the current one is not in (reading the slots first, once). */
  async write(image: Uint8Array): Promise<void> {
    if (this.seq === undefined) await this.read();
    if (image.length === 0 || image.length > CHECKPOINT_MAX_BYTES)
      throw new StoreError(`a checkpoint of ${image.length} bytes is not from 1 to ${CHECKPOINT_MAX_BYTES}`);
    const seq = (this.seq ?? 0) + 1;
    if (seq > Number.MAX_SAFE_INTEGER) throw new StoreError("the checkpoint has run out of sequence numbers");
    const file = await this.dir.open(CHECKPOINT_FILES[seq % 2], true);
    try {
      file.truncate(0);
      writeAll(file, image, SLOT_HEADER_BYTES);
      file.flush();
      writeAll(file, encodeHeader(seq, image), 0);
      file.flush();
    } finally {
      file.close();
    }
    this.seq = seq;
  }

  /* The session record; null when it is missing, unreadable or malformed. */
  async record(): Promise<SessionRecord | null> {
    let file: StorageFile | null;
    try {
      file = await this.openExisting(RECORD_FILE);
    } catch {
      /* Advisory (see the top of this file): an unreadable record is an absent one. */
      return null;
    }
    if (file === null) return null;
    try {
      const size = file.getSize();
      if (size > RECORD_MAX_BYTES) return null;
      const bytes = new Uint8Array(size);
      if (file.read(bytes, { at: 0 }) !== size) return null;
      return sessionRecord(JSON.parse(new TextDecoder("utf-8", { fatal: true }).decode(bytes)));
    } catch {
      return null;
    } finally {
      file.close();
    }
  }

  /* Replaces the session record with record. */
  async writeRecord(record: SessionRecord): Promise<void> {
    const bytes = new TextEncoder().encode(JSON.stringify(record));
    const file = await this.dir.open(RECORD_FILE, true);
    try {
      file.truncate(0);
      writeAll(file, bytes, 0);
      file.flush();
    } finally {
      file.close();
    }
  }

  /* File name, or null when it is missing. */
  private async openExisting(name: string): Promise<StorageFile | null> {
    try {
      return await this.dir.open(name, false);
    } catch (error) {
      if (error instanceof Error && error.name === "NotFoundError") return null;
      throw error;
    }
  }
}

/*
 * What a saved session descends from, and when (ms since 1970) the page
 * last saved it. origin is the SHA-256 of the shipped Listener checkpoint
 * the session started from, "power-on" for a session that cold booted,
 * or "unknown" for one resumed from a checkpoint saved without a record.
 */
export type SessionRecord = { origin: string; savedAt: number };

const ORIGIN = /^(?:[0-9a-f]{64}|power-on|unknown)$/;
/* The latest time a Date holds; a later savedAt would read as Invalid Date. */
const MAX_DATE_MS = 8.64e15;

/* record when it is a well-formed SessionRecord, else null. */
function sessionRecord(record: unknown): SessionRecord | null {
  if (typeof record !== "object" || record === null) return null;
  const { origin, savedAt } = record as Record<string, unknown>;
  return typeof origin === "string" && ORIGIN.test(origin) && typeof savedAt === "number" &&
    Number.isSafeInteger(savedAt) && savedAt > 0 && savedAt <= MAX_DATE_MS ? { origin, savedAt } : null;
}

/*
 * The origin a session's later checkpoints record: the shipped checkpoint
 * it started from, power-on, or for a resumed session the origin of the
 * checkpoint it resumed ("unknown" when that one had no record).
 */
export function sessionOrigin(start: StartPoint, resumed: SessionRecord | null, shipped: string): string {
  switch (start) {
    case "listener": return shipped;
    case "power-on": return "power-on";
    case "checkpoint": return resumed?.origin ?? "unknown";
  }
}

/*
 * Whether an older version of the page made a resumed session. The
 * shipped checkpoint stands for the page's version: a session that
 * started from another one, or whose record is absent or unknown, was
 * made by an older page. A session that cold booted never is.
 */
function olderPage(resumed: SessionRecord | null, shipped: string): boolean {
  return resumed === null || (resumed.origin !== "power-on" && resumed.origin !== shipped);
}

/* The status line's short words for a resumed session: when it was saved, if recorded, and whether an older page made it. */
export function resumedNote(resumed: SessionRecord | null, shipped: string, date: (ms: number) => string): string {
  const when = resumed === null ? "" : ` of ${date(resumed.savedAt)}`;
  return `your saved session${when}${olderPage(resumed, shipped) ? ", made by an older page" : ""}`;
}

/* The notice for where the machine started; a resumed session's says what Reset does. */
export function startedText(start: StartPoint, resumed: SessionRecord | null, shipped: string,
  date: (ms: number) => string): string {
  switch (start) {
    case "listener": return "the machine starts from the shipped Listener checkpoint; Cold boot boots the disk from power-on";
    case "power-on": return "the machine cold boots from power-on";
    case "checkpoint": return `the machine resumes ${resumedNote(resumed, shipped, date)}; ${RESET_TEXT}`;
  }
}

/* Writes all of bytes at `at`, refusing a short write. */
function writeAll(file: StorageFile, bytes: Uint8Array, at: number): void {
  if (file.write(bytes, { at }) !== bytes.length) throw new StoreError("a checkpoint write was cut short");
}

/*
 * What a checkpoint came to: stored, or not, and then whether the core
 * refused the image (refused; the machine's state may allow one later) or
 * the storage failed, and why.
 */
export type CheckpointResult = { saved: true } | { saved: false; refused: boolean; reason: string };

/*
 * Takes host checkpoints of the running machine: by itself, at slice ends
 * (sliceEnded), and when the page saves the session (holdAndTake). save
 * is the core's state image (web/core.ts saveState), which throws on a
 * refusal. One checkpoint runs at a time, and each restarts the
 * CHECKPOINT_MS interval (clock) and records the disk's generation, so a
 * disk that does not change takes no second one for being quiet, whether
 * or not the first was stored. take() answers whether the checkpoint is
 * stored and leaves telling the user to its caller: one the machine takes
 * by itself that is not stored is reported through report, and a session
 * save's answer goes to the page. Either way the machine runs on; a
 * failed write-behind pass has already stopped the saved disk, as the
 * writer reports, and the machine takes none by itself after it. Each
 * checkpoint's session record names origin (sessionOrigin) and the time.
 */
export class Checkpointer {
  private readonly writer: WriteBehind;
  private readonly slots: CheckpointSlots;
  private readonly save: () => Uint8Array;
  private readonly report: (text: string) => void;
  private readonly origin: string;
  private readonly clock: () => number;
  private lastTaken: number;
  /* The disk's write generation when the last checkpoint was asked for. */
  private asked: bigint;
  /* The generation the last slice saw, and when a slice first saw it. */
  private seen: bigint;
  private seenAt: number;
  private running: Promise<CheckpointResult> | undefined;
  /* The one checkpoint asked for while another runs, taken once that one ends. */
  private next: Promise<CheckpointResult> | undefined;
  private closed = false;

  constructor(options: { writer: WriteBehind; slots: CheckpointSlots; save: () => Uint8Array;
    report: (text: string) => void; origin: string; clock: () => number }) {
    ({ writer: this.writer, slots: this.slots, save: this.save, report: this.report, origin: this.origin,
      clock: this.clock } = options);
    this.lastTaken = this.seenAt = this.clock();
    this.asked = this.seen = this.writer.generation();
  }

  /*
   * The machine is about to run its first slice: a disk ahead of the saved
   * overlay (the shipped Listener's blocks) is checkpointed at once, before
   * any slice ticks the write-behind, so the pass that saves those blocks
   * is this checkpoint's. If it is not stored, the user is told, as for
   * the checkpoints sliceEnded takes.
   */
  started(): void {
    if (this.closed || this.writer.stopped) return;
    if (this.writer.generation() !== this.writer.savedGeneration()) this.takeReporting();
  }

  /*
   * A slice ended: a checkpoint is due CHECKPOINT_MS after the last one was
   * asked for, or once the disk is at a generation other than that one's
   * and has stayed there for QUIET_MS, counted from the first slice that
   * saw it. A disk that changes in every slice restarts the quiet time
   * each slice, so it waits for the periodic one. None is due once the
   * saved disk has stopped: it would not be stored.
   */
  sliceEnded(): void {
    if (this.closed || this.writer.stopped) return;
    const now = this.clock();
    const generation = this.writer.generation();
    if (generation !== this.seen) {
      this.seen = generation;
      this.seenAt = now;
    }
    const periodic = now - this.lastTaken >= CHECKPOINT_MS;
    const quiet = generation !== this.asked && now - this.seenAt >= QUIET_MS;
    if (!periodic && !quiet) return;
    this.takeReporting();
  }

  /* Takes a checkpoint the machine takes by itself, reporting one that is not stored. */
  private takeReporting(): void {
    void this.take().then((result) => {
      if (!result.saved) this.report(`the machine is not checkpointed, so a reload cold boots: ${result.reason}`);
    });
  }

  /*
   * Takes a checkpoint of the machine as it is now, unless the checkpointer
   * is closed, and resolves once it has ended, with whether it is stored.
   * While one runs, the next is taken after it: the running one may hold an
   * older disk generation than the caller has seen written (a session save
   * after a guest's disk write), and every caller asking meanwhile shares
   * that one next checkpoint.
   */
  take(): Promise<CheckpointResult> {
    if (this.closed) return Promise.resolve({ saved: false, refused: false, reason: "checkpoints are closed" });
    this.lastTaken = this.clock();
    this.asked = this.writer.generation();
    if (this.running !== undefined) {
      this.next ??= this.running.then(() => {
        this.next = undefined;
        return this.take();
      });
      return this.next;
    }
    this.running = (async (): Promise<CheckpointResult> => {
      /* Set when the core refused the image, as opposed to the storage failing. */
      let refused = false;
      try {
        const image = await this.writer.saveWith(() => {
          refused = true;
          const taken = this.save();
          refused = false;
          return taken;
        });
        await this.slots.write(image);
        /* Advisory (see the top of this file): the slot is written, so a failed record is not reported. */
        await this.slots.writeRecord({ origin: this.origin, savedAt: Date.now() }).catch(() => undefined);
        return { saved: true };
      } catch (error) {
        return { saved: false, refused, reason: error instanceof Error ? error.message : String(error) };
      } finally {
        this.running = undefined;
      }
    })();
    return this.running;
  }

  /* Takes no more checkpoints; resolves once the running one has ended. */
  close(): Promise<void> {
    this.closed = true;
    return (this.next ?? this.running ?? Promise.resolve()).then(() => undefined);
  }
}

/*
 * Saves the session for the page (web/autosuspend.ts Session): the loop
 * runs no slice from here, so the image taken is the machine as held.
 * Stored, the loop stays held until the page's continue message (the page
 * sends one at once when it wanted only the checkpoint); not stored, it
 * runs on.
 */
export async function holdAndTake(loop: { hold(): void; release(): void },
  checkpointer: Pick<Checkpointer, "take">): Promise<CheckpointResult> {
  loop.hold();
  const result = await checkpointer.take();
  if (!result.saved) loop.release();
  return result;
}

/* What the machine started from. */
export type StartPoint = "checkpoint" | "listener" | "power-on";

/* The core's state operations resume uses (web/core.ts); each throws on a refusal. */
export interface ResumeCore {
  setOverlay(id: Uint8Array): void;
  loadState(image: Uint8Array): void;
}

export type ResumeOptions = {
  core: ResumeCore;
  /* The disk's saved overlay: its identifier, write generation and checkpoint slots; undefined when its changes are not saved. */
  saved: { id: Uint8Array; generation: bigint; slots: CheckpointSlots } | undefined;
  /* Fetches the shipped Listener checkpoint; undefined when the disk is not the release disk. */
  listener: (() => Promise<Uint8Array>) | undefined;
  /* The user asked for a cold boot. */
  coldBoot: boolean;
  notice: (text: string) => void;
};

/*
 * Starts the machine, created at power-on, from the best state that
 * applies (see the top of this file), and names the saved overlay to the
 * core in every case so later checkpoints pair with it. A refused or
 * unreadable checkpoint is told through notice and leaves the machine at
 * power-on.
 */
export async function resume(options: ResumeOptions): Promise<StartPoint> {
  const { core, saved, listener, coldBoot, notice } = options;
  const coldBoots = "so the machine cold boots";
  let start: StartPoint = "power-on";
  /*
   * The core loads an image of the overlay only once the overlay is named,
   * and an image that records its own blocks (the Listener) only before.
   */
  if (coldBoot) {
    /* As asked: nothing is loaded. */
  } else if (saved !== undefined && saved.generation > 0n) {
    core.setOverlay(saved.id);
    try {
      const image = await saved.slots.read();
      if (image === null) {
        notice(`the saved disk has no checkpoint, ${coldBoots}`);
      } else {
        core.loadState(image);
        start = "checkpoint";
      }
    } catch (error) {
      notice(`the saved checkpoint is not resumed (${describe(error)}), ${coldBoots}`);
    }
  } else if (listener !== undefined) {
    try {
      core.loadState(await listener());
      start = "listener";
    } catch (error) {
      notice(`the Listener checkpoint is not used (${describe(error)}), ${coldBoots}`);
    }
  }
  if (saved !== undefined) core.setOverlay(saved.id);
  return start;
}

function describe(error: unknown): string {
  return error instanceof Error ? error.message : String(error);
}
