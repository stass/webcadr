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
