// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// The decoder of lm_observe's record (docs/inside-view.md 3.3;
// include/lm/observe.h): a head of four 32-bit little-endian words (the
// record's length in bytes, the parts present, the parts cut, the probes
// spent), then a section for each present part in the order of the parts'
// bits: the part's bit number, the body's length in bytes, the body. The
// record comes from guest memory read by the core, so it is untrusted: every
// length and field is checked, and a record that breaks the layout is
// refused with an InsideRecordError. A part that is absent or cut is null,
// never guessed.

/* The parts' bits (include/lm/observe.h LM_OBSERVE_*). */
export const Part = {
  FUNCTION: 1 << 0,
  COUNTS: 1 << 1,
  COLLECTOR: 1 << 2,
  MACRO_REGISTERS: 1 << 3,
  PROCESSOR_REGISTERS: 1 << 4,
} as const;

const PART_COUNT = 5;
const HEAD_BYTES = 16;
const SECTION_BYTES = 8;
const NAME_BYTES = 64;
/* The Function part's body: kind, address, flags, pc, name status, name length, then the name. */
const FUNCTION_BYTES = 6 * 4 + NAME_BYTES;
const FUNCTION_PC = 1 << 0;
const FUNCTION_NAME_CUT = 1 << 1;
/* The Counts part's body: the words A 146 to A 214. */
export const COUNT_WORDS = 39;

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

/* The function's name: text (cut at the core's bound when `cut`), "not resident", or absent. */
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

export interface Snapshot {
  present: number;
  cut: number;
  probes: number;
  function: FunctionReading | null;
  /* The counter words, raw. */
  counts: Uint32Array | null;
}

export class InsideRecordError extends Error {
  override name = "InsideRecordError";
}

const NAME_STATUSES: readonly FunctionName["status"][] = ["absent", "text", "not resident"];

function decodeFunction(body: DataView): FunctionReading {
  if (body.byteLength !== FUNCTION_BYTES) throw new InsideRecordError(`the Function part holds ${body.byteLength} bytes, not ${FUNCTION_BYTES}`);
  const word = (n: number) => body.getUint32(4 * n, true);
  const [kind, address, flags, pc, status, length] = [0, 1, 2, 3, 4, 5].map(word);
  if (kind >= 32) throw new InsideRecordError(`the function's data type ${kind} is not a 5-bit type`);
  if (address >= 2 ** 24) throw new InsideRecordError(`the function's address ${address} is not a 24-bit address`);
  if (flags & ~(FUNCTION_PC | FUNCTION_NAME_CUT)) throw new InsideRecordError(`the function's flags ${flags} are not known`);
  const nameStatus = NAME_STATUSES[status];
  if (nameStatus === undefined) throw new InsideRecordError(`the name status ${status} is not known`);
  if (length > NAME_BYTES || (nameStatus !== "text" && length !== 0))
    throw new InsideRecordError(`the name's length ${length} does not fit its status`);
  const bytes = new Uint8Array(body.buffer, body.byteOffset + 24, length);
  const name: FunctionName = nameStatus === "text"
    ? { status: "text", text: String.fromCharCode(...bytes), cut: (flags & FUNCTION_NAME_CUT) !== 0 }
    : { status: nameStatus };
  return { kind, address, pc: flags & FUNCTION_PC ? pc : null, name };
}

function decodeCounts(body: DataView): Uint32Array {
  if (body.byteLength !== COUNT_WORDS * 4) throw new InsideRecordError(`the Counts part holds ${body.byteLength} bytes, not ${COUNT_WORDS * 4}`);
  return Uint32Array.from({ length: COUNT_WORDS }, (_, n) => body.getUint32(4 * n, true));
}

/*
 * The record in bytes, decoded. The record's own length must lie within
 * the bytes; the sections must tile it exactly, one for each present part
 * in rising order and none for an absent one. Parts this decoder does not
 * read are checked for their place and skipped.
 */
export function decodeSnapshot(bytes: Uint8Array): Snapshot {
  if (bytes.byteLength < HEAD_BYTES) throw new InsideRecordError(`the record holds ${bytes.byteLength} bytes, fewer than its head`);
  const view = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
  const [length, present, cut, probes] = [0, 1, 2, 3].map((n) => view.getUint32(4 * n, true));
  if (length < HEAD_BYTES || length > bytes.byteLength || length % 4 !== 0)
    throw new InsideRecordError(`the record's length ${length} is not whole words within its ${bytes.byteLength} bytes`);
  const known = (1 << PART_COUNT) - 1;
  if (present & ~known || cut & ~known) throw new InsideRecordError(`the record names parts that do not exist (${present}, ${cut})`);
  const snapshot: Snapshot = { present, cut, probes, function: null, counts: null };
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
    at += SECTION_BYTES + size;
  }
  if (at !== length) throw new InsideRecordError(`the record's ${length} bytes hold ${length - at} bytes past its last section`);
  return snapshot;
}
