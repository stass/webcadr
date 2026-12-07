// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// The decoder of lm_observe's record (docs/inside-view.md 3.3;
// include/lm/observe.h): a head of four 32-bit little-endian words (the
// record's length in bytes, the parts present, the parts cut, the probes
// spent), then a section for each present part in the order of the parts'
// bits: the part's bit number, the body's length in bytes, the body. The
// record comes from guest memory read by the core, so it is untrusted: every
// length and field is checked, and a record that breaks the layout is
// refused with an InsideRecordError. A part that is absent is null, never
// guessed; a part the core cut is kept with its `cut` set.

/* The parts' bits (include/lm/observe.h LM_OBSERVE_*). */
export const Part = {
  FUNCTION: 1 << 0,
  COUNTS: 1 << 1,
  COLLECTOR: 1 << 2,
  MACRO_REGISTERS: 1 << 3,
  PROCESSOR_REGISTERS: 1 << 4,
  FRAMES: 1 << 5,
  AREAS: 1 << 6,
  LISTING: 1 << 7,
} as const;

const PART_COUNT = 8;
const HEAD_BYTES = 16;
const SECTION_BYTES = 8;
const NAME_BYTES = 64;
/* The Function part's body: kind, address, flags, pc, name status, name length, then the name. */
const FUNCTION_BYTES = 6 * 4 + NAME_BYTES;
const FUNCTION_PC = 1 << 0;
const FUNCTION_NAME_CUT = 1 << 1;
/* The Counts part's body: the words A 146 to A 214. */
export const COUNT_WORDS = 39;
/* The Collector part's body: flags, the generation number, the number of rows, then five words a region. */
const COLLECTOR_HEAD_WORDS = 3;
const REGION_WORDS = 5;
const COLLECTOR_INHIBITED = 1 << 0;
const COLLECTOR_FLIP_READY = 1 << 1;
const COLLECTOR_GENERATION = 1 << 2;
/* The image's region tables, which the reader takes as a host constant (docs/inside-view.md 3.6). */
export const REGIONS_MAX = 256;
const POINTER_LIMIT = 2 ** 25;
/*
 * A Frames row (include/lm/observe.h LM_OBSERVE_FRAME_*): word 1 of the
 * page hash table entry that names the frame, bits 23-8 the virtual page
 * (177777 a free frame), 6 valid, 5 the dirty mark, 4-3 the age, 2-0 the
 * swap status; 0 for a frame no entry names. At most the frames below
 * Xbus I/O (LM_CADR_FRAMES_MAX).
 */
export const FRAMES_MAX = 0o170000;
const FRAME_ROW_BITS = 0x00ff_ff7f;
export const FRAME_LISTED = 1 << 6;
export const FRAME_DIRTY = 1 << 5;
export const frameRowValid = (row: number): boolean =>
  Number.isInteger(row) && row >= 0 && (row & ~FRAME_ROW_BITS) === 0 && (row === 0 || (row & FRAME_LISTED) !== 0);
/* The Areas part: a region row for a chain that could not be followed, and an area row (number, flags, name). */
const AREA_UNKNOWN = 0xffff_ffff;
/* The area tables have 256 entries (profiles/100/evidence/machine-observe.md 4a); the core gives no larger number. */
export const AREA_LIMIT = 256;
const AREA_ROW_BYTES = 4 * 4 + NAME_BYTES;
const AREA_NAME_CUT = 1 << 0;
/*
 * The Listing part: address, flags, end, start PC, limit PC, name status,
 * name length, the name, the number of rows; then each row's PC, the PC
 * after its instruction, length and text, padded to a whole word. At most LISTING_LINES rows of at most
 * LINE_BYTES characters (include/lm/fef.h LM_FEF_LINE_MAX).
 */
const LISTING_HEAD_BYTES = 8 * 4 + NAME_BYTES;
const LISTING_NAME_CUT = 1 << 0;
export const LISTING_LINES = 512;
const LINE_BYTES = 256;
/* An instruction is one halfword or two (lm_insn_length, include/lm/decode.h; LM_FEF_ETRUNCATED in include/lm/fef.h is the two-halfword form cut at the limit PC). */
const INSN_HALFWORDS_MAX = 2;
/* A PC counts halfwords from the FEF's first word; FEF-LENGTH is a 25-bit field. */
const PC_LIMIT = 2 ** 26;
/* How the walk ended (include/lm/observe.h lm_observe_listing_end_t). */
export const LISTING_ENDS = ["complete", "not read", "not a FEF", "truncated"] as const;
export type ListingEnd = (typeof LISTING_ENDS)[number];

/*
 * The registers' names and widths, in the order of their parts' bodies
 * (docs/inside-view.md 3.3). A width the state contract bounds (its 3.2:
 * LC 25-0, the PDL pointer and index 9-0, upc 13-0, the SPC pointer 4-0)
 * is checked; the other registers may hold every bit of a 32-bit word.
 */
export const MACRO_REGISTERS: readonly RegisterName[] = Object.freeze([
  { name: "LC", bits: 26 }, { name: "interrupt control", bits: 32 }, { name: "PDL pointer", bits: 10 },
  { name: "M-AP", bits: 32 }, { name: "M-INST-BUFFER", bits: 32 }, { name: "M-FLAGS", bits: 32 },
  { name: "A-QCSTKG", bits: 32 }, { name: "frame", bits: 32 },
]);
export const PROCESSOR_REGISTERS: readonly RegisterName[] = Object.freeze([
  { name: "upc", bits: 14 }, { name: "LC", bits: 26 }, { name: "interrupt control", bits: 32 },
  { name: "PDL pointer", bits: 10 }, { name: "PDL index", bits: 10 }, { name: "SPC pointer", bits: 5 },
  { name: "VMA", bits: 32 }, { name: "MD", bits: 32 }, { name: "Q", bits: 32 },
]);
/* The micro stack: 32 entries of 19 bits, entry 0 first (state contract 3.2). */
export const SPC_DEPTH = 32;
const SPC_BITS = 19;

/*
 * The data types by number (include/lm/word_table.h, generated from
 * profiles/100/strata/word.dl), as the view names a function's kind.
 */
export const TYPE_NAMES: readonly string[] = Object.freeze([
  "trap", "null", "free", "symbol", "symbol-header", "fix", "extended-number", "header",
  "gc-forward", "external-value-cell-pointer", "one-q-forward", "header-forward", "body-forward",
  "locative", "list", "u-entry", "fef-pointer", "array-pointer", "array-header", "stack-group",
  "closure", "small-flonum", "select-method", "instance", "instance-header", "entity",
  "stack-closure", "self-ref-pointer", "character",
]);

/* A type's name, or its number for one the table does not name. */
export const typeName = (type: number): string => TYPE_NAMES[type] ?? `type ${type}`;

/* A function's or an area's name: text (cut at the core's bound when `cut`), "not resident", or absent. */
export type FunctionName =
  | { status: "text"; text: string; cut: boolean }
  | { status: "not resident" }
  | { status: "absent" };

/* The Function part: the data type of the function word, its address (or a U-entry's index), the macro PC. */
export interface FunctionReading {
  kind: number;
  address: number;
  pc: number | null;
  name: FunctionName;
}

/* One region's row of the region tables, each field the word's 25-bit pointer field (the note, section 4a). */
export interface RegionReading {
  number: number;
  origin: number;
  length: number;
  bits: number;
  free: number;
  gcPointer: number;
}

/* The Collector part: the A-memory flags, the flip count when it is a fixnum, and the regions from region 0. */
export interface CollectorReading {
  inhibited: boolean;
  flipReady: boolean;
  generation: number | null;
  regions: RegionReading[];
  /* The core stopped the rows at a region it could not read or fit. */
  cut: boolean;
}

/* The Frames part: a row per physical frame from frame 0. */
export interface FramesReading {
  rows: Uint32Array<ArrayBuffer>;
  /* The core stopped the rows at what fit, or an entry could not be read. */
  cut: boolean;
}

/* The Areas part: each region's area from region 0, and the names of those areas. */
export interface AreasReading {
  /* The area number each region's chain ends in, null where the chain could not be followed. */
  regions: (number | null)[];
  names: Map<number, FunctionName>;
  cut: boolean;
}

/* The Listing part: the selected FEF's lines, as the core's disassembler prints them, from the start PC. */
export interface ListingReading {
  address: number;
  name: FunctionName;
  end: ListingEnd;
  startPc: number;
  limitPc: number;
  /* Each instruction's line, from its PC up to the PC after it (next). */
  lines: { pc: number; next: number; text: string }[];
  /* The core stopped the rows at what fit, or at LISTING_LINES. */
  cut: boolean;
}

export interface RegisterName {
  name: string;
  bits: number;
}

export interface Register extends RegisterName {
  value: number;
}

/* The Processor registers part: the single-valued registers and the micro stack, entry 0 first. */
export interface ProcessorReading {
  registers: Register[];
  stack: number[];
}

export interface Snapshot {
  present: number;
  cut: number;
  probes: number;
  function: FunctionReading | null;
  /* The counter words, raw. */
  counts: Uint32Array | null;
  collector: CollectorReading | null;
  macro: Register[] | null;
  processor: ProcessorReading | null;
  frames: FramesReading | null;
  areas: AreasReading | null;
  listing: ListingReading | null;
}

export class InsideRecordError extends Error {
  override name = "InsideRecordError";
}

const NAME_STATUSES: readonly FunctionName["status"][] = ["absent", "text", "not resident"];

/* A name's fields at `at`: its status, its length, then NAME_BYTES bytes; `cut` says the core cut the text. */
function decodeName(body: DataView, at: number, cut: boolean): FunctionName {
  const [status, length] = [body.getUint32(at, true), body.getUint32(at + 4, true)];
  const nameStatus = NAME_STATUSES[status];
  if (nameStatus === undefined) throw new InsideRecordError(`the name status ${status} is not known`);
  if (length > NAME_BYTES || (nameStatus !== "text" && length !== 0))
    throw new InsideRecordError(`the name's length ${length} does not fit its status`);
  const bytes = new Uint8Array(body.buffer, body.byteOffset + at + 8, length);
  return nameStatus === "text" ? { status: "text", text: String.fromCharCode(...bytes), cut } : { status: nameStatus };
}

function decodeFunction(body: DataView): FunctionReading {
  if (body.byteLength !== FUNCTION_BYTES) throw new InsideRecordError(`the Function part holds ${body.byteLength} bytes, not ${FUNCTION_BYTES}`);
  const word = (n: number) => body.getUint32(4 * n, true);
  const [kind, address, flags, pc] = [0, 1, 2, 3].map(word);
  if (kind >= 32) throw new InsideRecordError(`the function's data type ${kind} is not a 5-bit type`);
  if (address >= 2 ** 24) throw new InsideRecordError(`the function's address ${address} is not a 24-bit address`);
  if (flags & ~(FUNCTION_PC | FUNCTION_NAME_CUT)) throw new InsideRecordError(`the function's flags ${flags} are not known`);
  const name = decodeName(body, 16, (flags & FUNCTION_NAME_CUT) !== 0);
  return { kind, address, pc: flags & FUNCTION_PC ? pc : null, name };
}

function decodeCounts(body: DataView): Uint32Array {
  if (body.byteLength !== COUNT_WORDS * 4) throw new InsideRecordError(`the Counts part holds ${body.byteLength} bytes, not ${COUNT_WORDS * 4}`);
  return Uint32Array.from({ length: COUNT_WORDS }, (_, n) => body.getUint32(4 * n, true));
}

function decodeCollector(body: DataView): CollectorReading {
  const word = (n: number) => body.getUint32(4 * n, true);
  if (body.byteLength < 4 * COLLECTOR_HEAD_WORDS) throw new InsideRecordError(`the Collector part holds ${body.byteLength} bytes, fewer than its head`);
  const [flags, generation, rows] = [0, 1, 2].map(word);
  if (flags & ~(COLLECTOR_INHIBITED | COLLECTOR_FLIP_READY | COLLECTOR_GENERATION))
    throw new InsideRecordError(`the collector's flags ${flags} are not known`);
  if (rows > REGIONS_MAX) throw new InsideRecordError(`the collector names ${rows} regions, more than ${REGIONS_MAX}`);
  if (body.byteLength !== 4 * (COLLECTOR_HEAD_WORDS + rows * REGION_WORDS))
    throw new InsideRecordError(`the Collector part holds ${body.byteLength} bytes, not its ${rows} rows`);
  if (generation >= POINTER_LIMIT) throw new InsideRecordError(`the generation number ${generation} is not a 25-bit field`);
  const regions = Array.from({ length: rows }, (_, number) => {
    const [origin, length, bits, free, gcPointer] = [0, 1, 2, 3, 4].map((n) => word(COLLECTOR_HEAD_WORDS + number * REGION_WORDS + n));
    if ([origin, length, bits, free, gcPointer].some((v) => v! >= POINTER_LIMIT))
      throw new InsideRecordError(`region ${number}'s row is not 25-bit fields`);
    return { number, origin: origin!, length: length!, bits: bits!, free: free!, gcPointer: gcPointer! };
  });
  return {
    inhibited: (flags & COLLECTOR_INHIBITED) !== 0, flipReady: (flags & COLLECTOR_FLIP_READY) !== 0,
    generation: flags & COLLECTOR_GENERATION ? generation! : null, regions, cut: false,
  };
}

/* `names`' registers, one word each from the body's start, each checked against its width. */
function decodeRegisters(body: DataView, names: readonly RegisterName[], part: string): Register[] {
  return names.map(({ name, bits }, n) => {
    const value = body.getUint32(4 * n, true);
    if (bits < 32 && value >= 2 ** bits) throw new InsideRecordError(`the ${part}'s ${name} ${value} is wider than ${bits} bits`);
    return { name, bits, value };
  });
}

function decodeMacro(body: DataView): Register[] {
  if (body.byteLength !== 4 * MACRO_REGISTERS.length)
    throw new InsideRecordError(`the Macro registers part holds ${body.byteLength} bytes, not ${4 * MACRO_REGISTERS.length}`);
  return decodeRegisters(body, MACRO_REGISTERS, "macro machine");
}

function decodeProcessor(body: DataView): ProcessorReading {
  const words = PROCESSOR_REGISTERS.length + SPC_DEPTH;
  if (body.byteLength !== 4 * words) throw new InsideRecordError(`the Processor registers part holds ${body.byteLength} bytes, not ${4 * words}`);
  const registers = decodeRegisters(body, PROCESSOR_REGISTERS, "processor");
  const stack = Array.from({ length: SPC_DEPTH }, (_, n) => body.getUint32(4 * (PROCESSOR_REGISTERS.length + n), true));
  if (stack.some((v) => v >= 2 ** SPC_BITS)) throw new InsideRecordError(`a micro stack entry is wider than ${SPC_BITS} bits`);
  return { registers, stack };
}

function decodeFrames(body: DataView): FramesReading {
  if (body.byteLength < 4) throw new InsideRecordError(`the Frames part holds ${body.byteLength} bytes, fewer than its head`);
  const count = body.getUint32(0, true);
  if (count > FRAMES_MAX) throw new InsideRecordError(`the Frames part names ${count} frames, more than ${FRAMES_MAX}`);
  if (body.byteLength !== 4 * (1 + count)) throw new InsideRecordError(`the Frames part holds ${body.byteLength} bytes, not its ${count} rows`);
  const rows = Uint32Array.from({ length: count }, (_, n) => body.getUint32(4 * (1 + n), true));
  const bad = rows.findIndex((row) => !frameRowValid(row));
  if (bad >= 0) throw new InsideRecordError(`frame ${bad}'s row ${rows[bad]} holds bits a page hash table entry does not`);
  return { rows, cut: false };
}

/*
 * The Areas part: the region rows, then the area rows, each naming an area
 * a region row names, once.
 */
function decodeAreas(body: DataView): AreasReading {
  const word = (n: number) => body.getUint32(4 * n, true);
  if (body.byteLength < 8) throw new InsideRecordError(`the Areas part holds ${body.byteLength} bytes, fewer than its head`);
  const count = word(0);
  if (count > REGIONS_MAX) throw new InsideRecordError(`the Areas part names ${count} regions, more than ${REGIONS_MAX}`);
  const rowsEnd = 4 * (count + 2);
  if (body.byteLength < rowsEnd) throw new InsideRecordError(`the Areas part holds ${body.byteLength} bytes, fewer than its ${count} rows`);
  const regions = Array.from({ length: count }, (_, n) => {
    const area = word(1 + n);
    if (area === AREA_UNKNOWN) return null;
    if (area >= AREA_LIMIT) throw new InsideRecordError(`region ${n}'s area ${area} is past the 256 areas`);
    return area;
  });
  const named = word(1 + count);
  if (body.byteLength !== rowsEnd + named * AREA_ROW_BYTES)
    throw new InsideRecordError(`the Areas part holds ${body.byteLength} bytes, not its ${named} area rows`);
  const names = new Map<number, FunctionName>();
  for (let k = 0; k < named; k++) {
    const at = rowsEnd + k * AREA_ROW_BYTES;
    const [area, flags] = [body.getUint32(at, true), body.getUint32(at + 4, true)];
    if (!regions.includes(area) || names.has(area))
      throw new InsideRecordError(`area row ${k} names area ${area}, which no region row names or another row did`);
    if (flags & ~AREA_NAME_CUT) throw new InsideRecordError(`area ${area}'s flags ${flags} are not known`);
    names.set(area, decodeName(body, at + 8, (flags & AREA_NAME_CUT) !== 0));
  }
  return { regions, names, cut: false };
}

/*
 * The Listing part: a row per instruction from the start PC, each where the
 * last ended, within [start PC, limit PC), of one or two halfwords, each
 * printable text. A walk that ended complete and was not cut reaches the limit PC.
 */
function decodeListing(body: DataView, cut: boolean): ListingReading {
  const word = (at: number) => body.getUint32(at, true);
  if (body.byteLength < LISTING_HEAD_BYTES) throw new InsideRecordError(`the Listing part holds ${body.byteLength} bytes, fewer than its head`);
  const [address, flags, endCode, startPc, limitPc] = [0, 4, 8, 12, 16].map(word) as [number, number, number, number, number];
  const end = LISTING_ENDS[endCode];
  if (end === undefined) throw new InsideRecordError(`the listing's end ${endCode} is not known`);
  if (flags & ~LISTING_NAME_CUT) throw new InsideRecordError(`the listing's flags ${flags} are not known`);
  if (startPc > limitPc || limitPc >= PC_LIMIT) throw new InsideRecordError(`the listing's PCs ${startPc} to ${limitPc} are not a FEF's code`);
  const name = decodeName(body, 20, (flags & LISTING_NAME_CUT) !== 0);
  const rows = word(LISTING_HEAD_BYTES - 4);
  if (rows > LISTING_LINES) throw new InsideRecordError(`the listing has ${rows} rows, more than ${LISTING_LINES}`);
  if (end === "not a FEF" && (rows !== 0 || startPc !== 0 || limitPc !== 0)) throw new InsideRecordError("a listing that is not a FEF has rows");
  const lines: { pc: number; next: number; text: string }[] = [];
  let at = LISTING_HEAD_BYTES;
  for (let k = 0; k < rows; k++) {
    if (at + 12 > body.byteLength) throw new InsideRecordError(`the Listing part ends before row ${k}`);
    const [pc, next, length] = [word(at), word(at + 4), word(at + 8)];
    const after = at + 12 + Math.ceil(length / 4) * 4;
    if (length === 0 || length > LINE_BYTES || after > body.byteLength) throw new InsideRecordError(`row ${k}'s length ${length} does not fit`);
    if (pc !== (lines[k - 1]?.next ?? startPc) || pc >= limitPc) throw new InsideRecordError(`row ${k}'s PC ${pc} is out of order or outside the code`);
    if (next <= pc || next > limitPc) throw new InsideRecordError(`row ${k}'s next PC ${next} is not past its PC within the code`);
    if (next - pc > INSN_HALFWORDS_MAX) throw new InsideRecordError(`row ${k}'s extent ${next - pc} halfwords is more than ${INSN_HALFWORDS_MAX}`);
    const bytes = new Uint8Array(body.buffer, body.byteOffset + at + 12, length);
    if (bytes.some((c) => c < 0x20 || c > 0x7e)) throw new InsideRecordError(`row ${k}'s text is not printable`);
    lines.push({ pc, next, text: String.fromCharCode(...bytes) });
    at = after;
  }
  if (at !== body.byteLength) throw new InsideRecordError(`the Listing part holds ${body.byteLength - at} bytes past its rows`);
  const reached = lines.at(-1)?.next ?? startPc;
  if (end === "complete" && !cut && reached !== limitPc)
    throw new InsideRecordError(`a complete listing ends at PC ${reached}, not at its limit PC ${limitPc}`);
  return { address, name, end, startPc, limitPc, lines, cut };
}

/*
 * The record in bytes, decoded. The record's own length must lie within
 * the bytes; the sections must tile it exactly, one for each present part
 * in rising order and none for an absent one.
 */
export function decodeSnapshot(bytes: Uint8Array): Snapshot {
  if (bytes.byteLength < HEAD_BYTES) throw new InsideRecordError(`the record holds ${bytes.byteLength} bytes, fewer than its head`);
  const view = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
  const [length, present, cut, probes] = [0, 1, 2, 3].map((n) => view.getUint32(4 * n, true));
  if (length < HEAD_BYTES || length > bytes.byteLength || length % 4 !== 0)
    throw new InsideRecordError(`the record's length ${length} is not whole words within its ${bytes.byteLength} bytes`);
  const known = (1 << PART_COUNT) - 1;
  if (present & ~known || cut & ~known) throw new InsideRecordError(`the record names parts that do not exist (${present}, ${cut})`);
  const snapshot: Snapshot = {
    present, cut, probes, function: null, counts: null, collector: null, macro: null, processor: null, frames: null, areas: null, listing: null,
  };
  let at = HEAD_BYTES;
  for (let part = 0; part < PART_COUNT; part++) {
    if (!(present & (1 << part))) continue;
    if (at + SECTION_BYTES > length) throw new InsideRecordError(`the record ends before part ${part}'s section`);
    const [number, size] = [view.getUint32(at, true), view.getUint32(at + 4, true)];
    if (number !== part) throw new InsideRecordError(`part ${number}'s section stands where part ${part}'s belongs`);
    if (size % 4 !== 0 || size > length - at - SECTION_BYTES) throw new InsideRecordError(`part ${part}'s body of ${size} bytes overruns the record`);
    const body = new DataView(bytes.buffer, bytes.byteOffset + at + SECTION_BYTES, size);
    if (part === 0) snapshot.function = decodeFunction(body);
    else if (part === 1) snapshot.counts = decodeCounts(body);
    else if (part === 2) snapshot.collector = decodeCollector(body);
    else if (part === 3) snapshot.macro = decodeMacro(body);
    else if (part === 4) snapshot.processor = decodeProcessor(body);
    else if (part === 5) snapshot.frames = decodeFrames(body);
    else if (part === 6) snapshot.areas = decodeAreas(body);
    else snapshot.listing = decodeListing(body, (cut & Part.LISTING) !== 0);
    at += SECTION_BYTES + size;
  }
  if (snapshot.collector !== null) snapshot.collector.cut = (cut & Part.COLLECTOR) !== 0;
  if (snapshot.frames !== null) snapshot.frames.cut = (cut & Part.FRAMES) !== 0;
  if (snapshot.areas !== null) snapshot.areas.cut = (cut & Part.AREAS) !== 0;
  if (at !== length) throw new InsideRecordError(`the record's ${length} bytes hold ${length - at} bytes past its last section`);
  return snapshot;
}
