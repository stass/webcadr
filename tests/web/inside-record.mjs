// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// Builds lm_observe records (include/lm/observe.h; docs/inside-view.md 3.3)
// for the Inside view's tests: a 16-byte head, then for each part given,
// in order, its bit number, its body's length and its body.

const words = (values) => {
  const bytes = new Uint8Array(values.length * 4);
  const view = new DataView(bytes.buffer);
  values.forEach((v, n) => view.setUint32(4 * n, v >>> 0, true));
  return bytes;
};

/* The Function part's body: name is text (a string), "not resident" or null for absent. */
export function functionBody({ kind = 16, address = 0o12330075, pc = 0o314, name = "LISTENER-LOOP", nameCut = false } = {}) {
  const text = typeof name === "string" && name !== "not resident" ? name : "";
  const status = text !== "" ? 1 : name === "not resident" ? 2 : 0;
  const head = words([kind, address, (pc === null ? 0 : 1) | (nameCut ? 2 : 0), pc ?? 0, status, text.length]);
  const body = new Uint8Array(24 + 64);
  body.set(head);
  body.set([...text].map((c) => c.charCodeAt(0)), 24);
  return body;
}

export const countsBody = (values = Array.from({ length: 39 }, (_, n) => n + 1)) => words(values);

/* A record of the parts given ({ part: body } by part number), with head overrides for malformed cases. */
export function record(parts, { cut = 0, probes = 3, length = null, present = null } = {}) {
  const sections = Object.entries(parts).map(([part, body]) => {
    const out = new Uint8Array(8 + body.length);
    out.set(words([Number(part), body.length]));
    out.set(body, 8);
    return out;
  });
  const size = 16 + sections.reduce((sum, s) => sum + s.length, 0);
  const bits = Object.keys(parts).reduce((b, p) => b | (1 << Number(p)), 0);
  const bytes = new Uint8Array(size);
  bytes.set(words([length ?? size, present ?? bits, cut, probes]));
  let at = 16;
  for (const s of sections) { bytes.set(s, at); at += s.length; }
  return bytes;
}

/* A region's bits word: the space type in bits 12-9, scavenge enable in bit 8. */
export const regionBits = (type, scavenge = false) => (type << 9) | (scavenge ? 0o400 : 0);

/* The Collector part's body: flags (1 inhibited, 2 flip ready, 4 generation present), the generation, the rows. */
export function collectorBody({ inhibited = true, flipReady = true, generation = 0, regions = [] } = {}) {
  const flags = (inhibited ? 1 : 0) | (flipReady ? 2 : 0) | (generation === null ? 0 : 4);
  return words([flags, generation ?? 0, regions.length,
    ...regions.flatMap(({ origin = 0, length = 0o400, bits = regionBits(2), free = 0, gc = 0 }) => [origin, length, bits, free, gc])]);
}

export const macroBody = (values = [0o1002, 0o4000000000, 0o17, 0o123, 0o4567, 0o10, 0o3000400, 0o7000]) => words(values);
export const processorBody = (values = [0o166, 0o1002, 0, 0o17, 0o20, 3, 0o1000, 0o2000, 0o3000],
  stack = Array.from({ length: 32 }, (_, n) => n)) => words([...values, ...stack]);

/* The Frames part's body: the number of rows, then the rows. */
export const framesBody = (rows) => words([rows.length, ...rows]);

/*
 * The Areas part's body: a row per region (an area number, or null for
 * a chain not followed), then a row per area: its number, its name (text,
 * "not resident" or null) and whether the core cut it.
 */
export function areasBody({ regions = [0, 1, null, 0], areas = [{ area: 0, name: "WORKING-STORAGE-AREA" }, { area: 1, name: null }] } = {}) {
  const head = words([regions.length, ...regions.map((a) => a ?? 0xffff_ffff), areas.length]);
  const rows = areas.map(({ area, name, cut = false }) => {
    const text = typeof name === "string" && name !== "not resident" ? name : "";
    const status = text !== "" ? 1 : name === "not resident" ? 2 : 0;
    const row = new Uint8Array(16 + 64);
    row.set(words([area, cut ? 1 : 0, status, text.length]));
    row.set([...text].map((c) => c.charCodeAt(0)), 16);
    return row;
  });
  const body = new Uint8Array(head.length + 80 * rows.length);
  body.set(head);
  rows.forEach((row, k) => body.set(row, head.length + 80 * k));
  return body;
}
