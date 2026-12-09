// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// The messages between the page and the machine's worker (design.md 10.3).
// The worker checks every message from the page here before acting on it:
// a message is structured-clone data of any shape, so each field's type,
// range and size is checked, and a message that fails says why.

import type { StartPoint } from "./checkpoint.ts";
import type { InputEvent, RunStatus, StopReport } from "./machine.ts";
import { SHEET_HEIGHT, SHEET_WIDTH } from "./pointer.ts";
import { MICRO_WORDS, type FunctionRow } from "./inside-profile.ts";
import { AREA_LIMIT, COUNT_WORDS, FRAMES_MAX, frameRowValid } from "./inside-record.ts";

/* The bounds of what the page may hand the worker. */
/* What Reset does to a resumed session: the start notice says it, and the status line's tooltip (web/checkpoint.ts startedText, web/page.ts). */
export const RESET_TEXT = "Reset discards it and starts a fresh machine";

export const DISK_MAX_BYTES = 2 * 1024 * 1024 * 1024 - 1024; /* the largest whole-block disk an ArrayBuffer holds everywhere */
export const KEY_WORD_MAX = 0xffffff; /* a keyboard word is 24 bits (device contract 7.2) */
export const MOUSE_COUNT_MIN = -2048; /* LM_CADR_IOB_MOUSE_COUNT_MIN and _MAX (device contract 7.3) */
export const MOUSE_COUNT_MAX = 2047;
export const MOUSE_SWITCHES_MAX = 7;
/* An upload's size and name length (docs/chaosnet-peer.md 6.1, 10): the entry size and the name limit. */
export const UPLOAD_SIZE_MAX = 16 * 1024 * 1024;
export const NAME_MAX = 255;
/* A download's handle: the core's lm_host.download_begin answer, a nonzero 32-bit count. */
export const DOWNLOAD_ID_MAX = 0xffff_ffff;

/*
 * A frame is the TV memory (lm_framebuffer): pixel i in display order is
 * bit i mod 32 of word i / 32, SCREEN_WIDTH pixels a line; the page shows
 * the reference's SCREEN_HEIGHT lines (LM_CADR_TV_REFERENCE_HEIGHT).
 */
export const SCREEN_WIDTH = 768;
export const SCREEN_HEIGHT = 963;
export const LINE_WORDS = SCREEN_WIDTH / 32;
export const SCREEN_WORDS = SCREEN_HEIGHT * LINE_WORDS;
/* The TV mode bit that shows a 1 bit black on white; clear, white on black (device contract 8.3). */
export const MODE_BLACK_ON_WHITE = 0o4;

/*
 * A frame: the screen's rows that changed since the frame before, as
 * ascending row numbers below SCREEN_HEIGHT, and their words, LINE_WORDS
 * a row in the order of rows; and the polarity, TV mode bit 2. Frames are
 * numbered from 1 by serial, and the worker posts the next only once the
 * page has acknowledged this one with a shown message: one frame of
 * credit (design.md 10.3). The first frame carries every row.
 */
export type FrameMessage = {
  type: "frame";
  serial: number;
  blackOnWhite: boolean;
  rows: Uint16Array<ArrayBuffer>;
  words: Uint32Array<ArrayBuffer>;
};

/*
 * The disk the machine starts from: a world's release disk, which the
 * worker fetches (world is the manifest's name for it: "100"), or a disk
 * file the user picked.
 */
export type DiskChoice = { kind: "release"; world: string } | { kind: "user"; bytes: ArrayBuffer };

/* A world's name as a start message carries it; the worker refuses a name the manifest lacks. */
const WORLD_NAME = /^[0-9a-z-]{1,16}$/;
/*
 * Page to worker: power the machine on from the boot PROM and the disk,
 * then input. A worker takes one start in its life; the page starts
 * another machine in a new worker (web/page.ts Page.restart).
 */
export type StartMessage = {
  type: "start";
  disk: DiskChoice;
  stepLimit: number; /* 0 for none */
  coldBoot: boolean; /* from power-on, whatever checkpoint applies (web/checkpoint.ts) */
  discard: boolean; /* the disk's saved changes and session are discarded first (the user's confirmed Reset) */
  /*
   * The disk's saved changes and session are neither read nor written: the
   * machine starts as on a disk with none saved and keeps its changes in
   * memory, so the saved ones stay as they were (a shared link's session,
   * web/share.ts). Never with discard.
   */
  unsaved: boolean;
  offerT1: boolean; /* the worker offers T1's module to the machine (web/t1.ts); false for the page's tier=0 */
};
/* Page to worker: frame serial is painted, so the worker may post the next. */
export type ShownMessage = { type: "shown"; serial: number };
/*
 * Page to worker, for the saved disk (design.md 10.2): the page is hidden,
 * so save the disk's changes now; send the disk as it stands as a
 * disk-image message; save the session, holding the machine until a
 * continue message when it is stored, answered by a suspended message
 * (web/autosuspend.ts Session); end the hold.
 */
export type DiskMessage = { type: "hidden" } | { type: "export" } | { type: "suspend" } | { type: "continue" };
/*
 * Page to worker, for the Chaosnet peer's files (docs/chaosnet-peer.md
 * 6.3, 6.4): add a file the user handed over to the upload store, which
 * the page checked before reading it; and the user's answer to the
 * question about a finished download.
 */
export type DownloadAnswer = "save" | "discard" | "refuse";
export const DOWNLOAD_ANSWERS: readonly DownloadAnswer[] = ["save", "discard", "refuse"];
export type FileMessage =
  | { type: "upload"; name: string; bytes: ArrayBuffer }
  | { type: "download-answer"; id: number; answer: DownloadAnswer };
/*
 * Page to worker: what of the Inside view is on screen (docs/inside-view.md
 * 4.1). `tab` is the open tab, null when only the rail is shown; `selected`
 * the function whose listing the Lisp tab shows, null for the heaviest;
 * `slow` asks for one message a second. A null watch stops sampling.
 */
export type InsideTab = "lisp" | "microcode" | "registers" | "memory" | "speed";
export const INSIDE_TABS: readonly InsideTab[] = ["lisp", "microcode", "registers", "memory", "speed"];
export type Watch = { tab: InsideTab | null; selected: number | null; slow: boolean };
export type WatchMessage = { type: "watch"; watch: Watch | null };
export type PageMessage = StartMessage | InputEvent | ShownMessage | DiskMessage | FileMessage | WatchMessage;

/* The function rows an inside message carries: the rail's five, or the Lisp tab's 32. */
export const INSIDE_ROWS_RAIL = 5;
export const INSIDE_ROWS_MAX = 32;

/*
 * The collector as the view reads it (docs/inside-view.md 3.5); "unknown"
 * until its part is read. `at` is the worker's clock at the reading it
 * comes from, null before one; `generation` is that reading's
 * %GC-GENERATION-NUMBER, null when it was not read.
 */
export type InsideCollector = {
  state: "unknown" | "off" | "idle" | "scavenging";
  progress: number | null;
  flipped: boolean;
  consed: number;
  at: number | null;
  generation: number | null;
};

/* A register as a board shows it: its name, its width and its value. */
export type InsideRegister = { name: string; bits: number; value: number };
/* A board's latest valid reading, with the worker's clock when it was read; the processor's carries the micro stack, entry 0 first. */
export type InsideBoard = { at: number; rows: InsideRegister[] };
export type InsideProcessorBoard = InsideBoard & { stack: number[] };
export type InsideRegisters = { macro: InsideBoard | null; processor: InsideProcessorBoard | null };
/*
 * A region of the latest Collector reading: its number, extent, fill, the
 * scavenger's offset, space type, and its area's number and name (null
 * where the Areas part could not follow its chain, or no name is known).
 */
export type InsideRegion = {
  number: number; origin: number; length: number; free: number; scavenged: number; space: string;
  area: number | null; areaName: string | null;
};
export const INSIDE_REGIONS_MAX = 256;
const REGISTERS_MAX = 16;
const SPC_DEPTH = 32;

/*
 * Worker to page, while the watch is not null (docs/inside-view.md 4.3):
 * the decayed weights and the latest valid readings. `countsAt` is the
 * worker's clock at the counters' reading, null before one, so the page can
 * mark a reading that carried over with its age.
 */
export type InsideMessage = {
  type: "inside";
  at: number;
  samples: number;
  /* The sum of the function weights and the missed weight: a share's whole. */
  weight: number;
  missed: number;
  micro: Float32Array<ArrayBuffer>;
  prom: number;
  now: FunctionRow | null;
  functions: FunctionRow[];
  counts: { name: string; value: number }[];
  countsAt: number | null;
  collector: InsideCollector;
  /* While the Registers tab is open. */
  registers?: InsideRegisters;
  /*
   * While the Memory tab is open: the Frames part's row for each physical
   * frame, its time and whether the core cut it (rows past the cut, or an
   * entry it could not read, are missing); the regions, and the time of
   * the Areas reading that gave their areas, absent before one.
   */
  frames?: Uint32Array<ArrayBuffer>;
  framesAt?: number;
  framesCut?: boolean;
  regions?: InsideRegion[];
  areasAt?: number;
  /* While the Lisp tab is open and a function is listed. */
  listing?: InsideListing;
};

/*
 * The listed function (docs/inside-view.md 7.1): its address and name, the
 * function's whole weight (what a line's share is of, its samples outside
 * the lines included), a line per instruction as the core's disassembler
 * prints it with the weight of the samples at its PCs, the PC of the latest
 * watched sample (`currentPc`) when it falls on a line, the time the lines
 * were read (`readAt`, which the page shows as an age once it is old), and
 * why the lines stop short: null when they reach the limit PC, else "cut",
 * "not read", "not a FEF" or "truncated".
 */
export type InsideListing = {
  address: number;
  name: string | null;
  weight: number;
  lines: { pc: number; text: string; weight: number }[];
  currentPc: number | null;
  readAt: number;
  end: string | null;
};
export const INSIDE_LISTING_LINES = 512;
const LISTING_ENDS = new Set(["cut", "not read", "not a FEF", "truncated"]);
const LINE_TEXT = /^[\x20-\x7e]{1,256}$/;

const isListing = (v: unknown): v is InsideListing =>
  isRecord(v) && intIn(v.address, 0, 0xffff_ffff) && (v.name === null || (typeof v.name === "string" && v.name.length <= 64)) &&
  isWeight(v.weight) && (v.currentPc === null || intIn(v.currentPc, 0, 2 ** 26)) && isTime(v.readAt) && (v.end === null || LISTING_ENDS.has(v.end as string)) &&
  Array.isArray(v.lines) && v.lines.length <= INSIDE_LISTING_LINES &&
  v.lines.every((line: unknown) => isRecord(line) && intIn(line.pc, 0, 2 ** 26) && typeof line.text === "string" &&
    LINE_TEXT.test(line.text) && isWeight(line.weight));

/* Worker to page. */
export type WorkerMessage =
  /*
   * The machine runs: from where it started (web/checkpoint.ts StartPoint),
   * whether the Chaosnet peer is attached, for a resumed session the words
   * the status line keeps (web/checkpoint.ts resumedNote), else "",
   * whether its session can be saved (a saved disk; a suspend message
   * answers so), and the disk's world, by its image's digest
   * (web/worlds.ts), or null when it has none.
   */
  | { type: "started"; from: StartPoint; peer: boolean; note: string; checkpoints: boolean; world: string | null }
  | { type: "status"; status: RunStatus }
  | FrameMessage
  | { type: "notice"; text: string }
  | { type: "stop"; report: StopReport }
  /* Whether the disk's changes are saved in the browser now, and what the user should know about it. */
  | { type: "storage"; saved: boolean; text: string }
  /* The answer to an export message: the disk as it stood, every block in order, or why there is none. */
  | { type: "disk-image"; image: ArrayBuffer } | { type: "disk-image"; image: null; reason: string }
  /* The answer to an upload message: null when the file is in the upload store, else why it is not. */
  | { type: "uploaded"; name: string; refused: string | null }
  /* The guest completed a file under /download/, which awaits the user's answer. */
  | { type: "download"; id: number; name: string; size: number }
  /* The bytes of the download the user chose to save, in order. */
  | { type: "download-file"; id: number; parts: Uint8Array<ArrayBuffer>[] }
  /*
   * The answer to a suspend message: the session is stored and the machine
   * held; or it is not, the machine runs on, and whether the core refused
   * the image (else the storage failed), and why.
   */
  | { type: "suspended"; saved: true } | { type: "suspended"; saved: false; refused: boolean; reason: string }
  | InsideMessage;

/* The checked message, or the reason it is refused. */
export type Checked = { ok: true; message: PageMessage } | { ok: false; reason: string };

const refuse = (reason: string): Checked => ({ ok: false, reason });

function isRecord(data: unknown): data is Record<string, unknown> {
  return typeof data === "object" && data !== null && !Array.isArray(data);
}

function intIn(value: unknown, min: number, max: number): value is number {
  return typeof value === "number" && Number.isInteger(value) && value >= min && value <= max;
}

function bufferWithin(value: unknown, max: number): value is ArrayBuffer {
  return value instanceof ArrayBuffer && value.byteLength > 0 && value.byteLength <= max;
}

/* The checked disk choice, or the reason it is refused. */
function checkDiskChoice(data: unknown): DiskChoice | string {
  if (!isRecord(data)) return "the disk choice is not an object";
  if (data.kind === "release") {
    if (typeof data.world !== "string" || !WORLD_NAME.test(data.world)) return "the release disk's world is not a world name";
    return { kind: "release", world: data.world };
  }
  if (data.kind !== "user") return "the disk choice is neither the release disk nor a user's disk";
  if (!bufferWithin(data.bytes, DISK_MAX_BYTES)) return `the disk image is empty or larger than ${DISK_MAX_BYTES} bytes`;
  return { kind: "user", bytes: data.bytes };
}

export function checkPageMessage(data: unknown): Checked {
  if (!isRecord(data)) return refuse("a message is not an object");
  switch (data.type) {
    case "start": {
      const disk = checkDiskChoice(data.disk);
      if (typeof disk === "string") return refuse(disk);
      if (!intIn(data.stepLimit, 0, Number.MAX_SAFE_INTEGER)) return refuse("the step limit is not a count");
      if (typeof data.coldBoot !== "boolean") return refuse("the cold boot choice is not a boolean");
      if (typeof data.discard !== "boolean") return refuse("the discard choice is not a boolean");
      if (typeof data.unsaved !== "boolean") return refuse("the unsaved choice is not a boolean");
      if (data.discard && data.unsaved) return refuse("a start that leaves the saved disk alone cannot discard it");
      if (typeof data.offerT1 !== "boolean") return refuse("the T1 choice is not a boolean");
      return { ok: true, message: { type: "start", disk, stepLimit: data.stepLimit, coldBoot: data.coldBoot,
        discard: data.discard, unsaved: data.unsaved, offerT1: data.offerT1 } };
    }
    case "key":
      if (!intIn(data.word, 0, KEY_WORD_MAX)) return refuse("a key event's word is not a 24-bit count");
      return { ok: true, message: { type: "key", word: data.word } };
    case "mouse":
      if (!intIn(data.dx, MOUSE_COUNT_MIN, MOUSE_COUNT_MAX) || !intIn(data.dy, MOUSE_COUNT_MIN, MOUSE_COUNT_MAX))
        return refuse(`a mouse event's counts are not integers from ${MOUSE_COUNT_MIN} to ${MOUSE_COUNT_MAX}`);
      if (!intIn(data.switches, 0, MOUSE_SWITCHES_MAX)) return refuse("a mouse event's switches are not 0 to 7");
      return { ok: true, message: { type: "mouse", dx: data.dx, dy: data.dy, switches: data.switches } };
    case "pointer":
      if (!intIn(data.x, 0, SHEET_WIDTH - 1) || !intIn(data.y, 0, SHEET_HEIGHT - 1))
        return refuse(`a pointer's place is not a pixel of the ${SHEET_WIDTH} by ${SHEET_HEIGHT} mouse sheet`);
      return { ok: true, message: { type: "pointer", x: data.x, y: data.y } };
    case "shown":
      if (!intIn(data.serial, 1, Number.MAX_SAFE_INTEGER)) return refuse("a shown message's serial is not a frame number");
      return { ok: true, message: { type: "shown", serial: data.serial } };
    case "hidden":
    case "export":
    case "suspend":
    case "continue":
      return { ok: true, message: { type: data.type } };
    case "upload":
      if (typeof data.name !== "string" || data.name.length === 0 || data.name.length > NAME_MAX)
        return refuse(`an upload's name is not 1 to ${NAME_MAX} characters`);
      if (!(data.bytes instanceof ArrayBuffer) || data.bytes.byteLength > UPLOAD_SIZE_MAX)
        return refuse(`an upload's bytes are not a buffer of at most ${UPLOAD_SIZE_MAX} bytes`);
      return { ok: true, message: { type: "upload", name: data.name, bytes: data.bytes } };
    case "download-answer":
      if (!intIn(data.id, 1, DOWNLOAD_ID_MAX)) return refuse("a download answer's file is not a download's handle");
      if (!DOWNLOAD_ANSWERS.includes(data.answer as DownloadAnswer)) return refuse("a download answer is not save, discard or refuse");
      return { ok: true, message: { type: "download-answer", id: data.id, answer: data.answer as DownloadAnswer } };
    case "watch": {
      if (data.watch === null) return { ok: true, message: { type: "watch", watch: null } };
      const w = data.watch;
      if (!isRecord(w)) return refuse("a watch is neither null nor an object");
      if (w.tab !== null && !INSIDE_TABS.includes(w.tab as InsideTab)) return refuse("a watch's tab is not one of the view's tabs");
      if (w.selected !== null && !intIn(w.selected, 0, 0xffff_ffff)) return refuse("a watch's selection is not a 32-bit number");
      if (typeof w.slow !== "boolean") return refuse("a watch's pace is not a boolean");
      return { ok: true, message: { type: "watch", watch: { tab: w.tab as InsideTab | null, selected: w.selected, slow: w.slow } } };
    }
    default:
      return refuse("a message of unknown type");
  }
}

const isWeight = (value: unknown): value is number => typeof value === "number" && Number.isFinite(value) && value >= 0;

function isFunctionRow(value: unknown): value is FunctionRow {
  return isRecord(value) && intIn(value.address, 0, 0xff_ffff) && typeof value.kind === "string" && value.kind.length <= 32 &&
    (value.name === null || (typeof value.name === "string" && value.name.length <= 64)) && isWeight(value.weight);
}

const COLLECTOR_STATES: readonly InsideCollector["state"][] = ["unknown", "off", "idle", "scavenging"];

const isTime = (value: unknown): value is number => typeof value === "number" && Number.isFinite(value);

function isCollector(value: unknown): value is InsideCollector {
  return isRecord(value) && COLLECTOR_STATES.includes(value.state as InsideCollector["state"]) &&
    (value.progress === null || (isWeight(value.progress) && value.progress <= 1)) &&
    typeof value.flipped === "boolean" && isWeight(value.consed) && (value.at === null || isTime(value.at)) &&
    (value.generation === null || intIn(value.generation, 0, POINTER_MAX));
}

const isRegister = (value: unknown): value is InsideRegister =>
  isRecord(value) && typeof value.name === "string" && value.name.length <= 32 && intIn(value.bits, 1, 32) &&
  intIn(value.value, 0, 2 ** (value.bits as number) - 1);

const isBoard = (value: unknown): value is InsideBoard =>
  isRecord(value) && isTime(value.at) && Array.isArray(value.rows) && value.rows.length <= REGISTERS_MAX && value.rows.every(isRegister);

const isProcessorBoard = (value: unknown): value is InsideProcessorBoard => {
  const stack = isRecord(value) ? value.stack : undefined;
  return isBoard(value) && Array.isArray(stack) && stack.length === SPC_DEPTH && stack.every((v: unknown) => intIn(v, 0, 2 ** 19 - 1));
};

const isRegisters = (value: unknown): value is InsideRegisters =>
  isRecord(value) && (value.macro === null || isBoard(value.macro)) && (value.processor === null || isProcessorBoard(value.processor));

const POINTER_MAX = 2 ** 25 - 1;
const isRegion = (value: unknown): value is InsideRegion =>
  isRecord(value) && intIn(value.number, 0, INSIDE_REGIONS_MAX - 1) && intIn(value.origin, 0, POINTER_MAX) &&
  intIn(value.length, 0, POINTER_MAX) && intIn(value.free, 0, POINTER_MAX) && intIn(value.scavenged, 0, POINTER_MAX) &&
  typeof value.space === "string" && value.space.length <= 16 &&
  (value.area === null || intIn(value.area, 0, AREA_LIMIT - 1)) &&
  (value.areaName === null || (typeof value.areaName === "string" && value.areaName.length <= 64));

/*
 * The page's check of an inside message before any of it is kept: its
 * numbers finite, its weights 16,384 non-negative 32-bit floats, its rows
 * and counters within their bounds and shapes. The reason it is refused, or
 * null.
 */
export function checkInside(data: unknown): string | null {
  if (!isRecord(data) || data.type !== "inside") return "it is not a Monitor message";
  if (!(typeof data.at === "number" && Number.isFinite(data.at))) return "its time is not a number";
  if (!intIn(data.samples, 0, Number.MAX_SAFE_INTEGER)) return "its sample count is not a count";
  if (!isWeight(data.weight) || !isWeight(data.missed) || !isWeight(data.prom))
    return "its total, missed or PROM weight is not a weight";
  if (!(data.micro instanceof Float32Array) || data.micro.length !== MICRO_WORDS) return `its micro-PC weights are not ${MICRO_WORDS} floats`;
  if (!data.micro.every(isWeight)) return "a micro-PC weight is not a weight";
  if (data.now !== null && !isFunctionRow(data.now)) return "its running function is malformed";
  if (!Array.isArray(data.functions) || data.functions.length > INSIDE_ROWS_MAX || !data.functions.every(isFunctionRow))
    return `its functions are not at most ${INSIDE_ROWS_MAX} well-formed rows`;
  if (!Array.isArray(data.counts) || data.counts.length > COUNT_WORDS ||
      !data.counts.every((c) => isRecord(c) && typeof c.name === "string" && c.name.length <= 64 && intIn(c.value, 0, 0xffff_ffff)))
    return `its counters are not at most ${COUNT_WORDS} 32-bit readings`;
  if (data.countsAt !== null && !(typeof data.countsAt === "number" && Number.isFinite(data.countsAt)))
    return "its counters' time is not a number";
  if (!isCollector(data.collector)) return "its collector is malformed";
  if (data.registers !== undefined && !isRegisters(data.registers)) return "its registers are malformed";
  if (data.frames !== undefined && !(data.frames instanceof Uint32Array && data.frames.length <= FRAMES_MAX && data.frames.every(frameRowValid)))
    return `its frames are not at most ${FRAMES_MAX} page hash table rows`;
  if ((data.frames === undefined) !== (data.framesAt === undefined) || (data.framesAt !== undefined && !isTime(data.framesAt)))
    return "its frames' time is not a number";
  if ((data.frames === undefined) !== (data.framesCut === undefined) || (data.framesCut !== undefined && typeof data.framesCut !== "boolean"))
    return "its frames' cut is not a boolean";
  if (data.regions !== undefined && !(Array.isArray(data.regions) && data.regions.length <= INSIDE_REGIONS_MAX && data.regions.every(isRegion)))
    return `its regions are not at most ${INSIDE_REGIONS_MAX} well-formed rows`;
  if (data.areasAt !== undefined && !(data.regions !== undefined && isTime(data.areasAt))) return "its areas' time is not a number";
  if (data.listing !== undefined && !isListing(data.listing)) return "its listing is malformed";
  return null;
}

/*
 * The worker's answer to a page message its check refused, or null: a
 * refused upload is still answered as refused, so the page's upload
 * queue, which waits for each upload's answer, moves on.
 */
export function refusalAnswer(data: unknown, reason: string): WorkerMessage | null {
  if (!isRecord(data) || data.type !== "upload") return null;
  return { type: "uploaded", name: typeof data.name === "string" ? data.name : "", refused: reason };
}

/* The checked frame, or the reason it is refused. */
export type CheckedFrame = { ok: true; frame: FrameMessage } | { ok: false; reason: string };

/*
 * The page's check of a frame from the worker, before the frame touches
 * the page's screen: its serial is the one the page expects next, and its
 * row numbers and its words' count lie within the screen.
 */
export function checkFrame(data: unknown, serial: number): CheckedFrame {
  const reject = (reason: string): CheckedFrame => ({ ok: false, reason });
  if (!isRecord(data) || data.type !== "frame") return reject("a frame is not a frame message");
  if (data.serial !== serial) return reject(`a frame's serial is not ${serial}`);
  if (typeof data.blackOnWhite !== "boolean") return reject("a frame's polarity is not a boolean");
  const { rows, words } = data;
  /* Unshared buffers only: a shared one could change between this check and its use. */
  if (!(rows instanceof Uint16Array) || !(rows.buffer instanceof ArrayBuffer) || rows.length > SCREEN_HEIGHT)
    return reject("a frame's rows are not row numbers");
  if (!(words instanceof Uint32Array) || !(words.buffer instanceof ArrayBuffer) || words.length !== rows.length * LINE_WORDS)
    return reject(`a frame's words are not ${LINE_WORDS} a row`);
  for (let i = 0; i < rows.length; i++)
    if (rows[i] >= SCREEN_HEIGHT || (i > 0 && rows[i] <= rows[i - 1]))
      return reject(`a frame's rows are not ascending row numbers below ${SCREEN_HEIGHT}`);
  return {
    ok: true,
    frame: { type: "frame", serial, blackOnWhite: data.blackOnWhite, rows: rows as Uint16Array<ArrayBuffer>,
      words: words as Uint32Array<ArrayBuffer> },
  };
}
