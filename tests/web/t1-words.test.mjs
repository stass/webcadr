// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// The compiled-word set (web/t1-words.ts, docs/inside-view.md 7.2), the
// untrusted page material tools/gen-t1-words writes: a well-formed set for
// the module's digest reads, and one of the wrong length, without the
// magic or for another digest is refused whole.
//
//   node --test tests/web/

import assert from "node:assert/strict";
import { test } from "node:test";
import { CONTROL_WORDS } from "../../web/micro-labels.ts";
import { isDigestHex, T1_WORDS_BYTES, T1_WORDS_MAGIC, T1Words, T1WordsError } from "../../web/t1-words.ts";

const DIGEST = Array.from({ length: 32 }, (_, n) => n);
const DIGEST_HEX = DIGEST.map((byte) => byte.toString(16).padStart(2, "0")).join("");

/* A set for DIGEST with the given words compiled. */
function set(words, digest = DIGEST) {
  const bytes = new Uint8Array(T1_WORDS_BYTES);
  bytes.set(Array.from(T1_WORDS_MAGIC, (c) => c.charCodeAt(0)));
  bytes.set(digest, T1_WORDS_MAGIC.length);
  const bits = T1_WORDS_MAGIC.length + 32;
  for (const word of words) bytes[bits + (word >>> 3)] |= 1 << (word & 7);
  return bytes;
}

test("a set for the module's digest names its compiled words and counts them", () => {
  const words = T1Words.parse(set([0, 9, CONTROL_WORDS - 1]), DIGEST_HEX);
  assert.equal(words.count, 3);
  assert.deepEqual([0, 1, 8, 9, CONTROL_WORDS - 2, CONTROL_WORDS - 1].map((w) => words.has(w)), [true, false, false, true, false, true]);
  assert.equal(words.has(-1), false);
  assert.equal(words.has(CONTROL_WORDS), false);
});

test("a set of the wrong length is refused", () => {
  const good = set([1]);
  for (const bytes of [good.subarray(0, T1_WORDS_BYTES - 1), new Uint8Array([...good, 0]), new Uint8Array(0)])
    assert.throws(() => T1Words.parse(bytes, DIGEST_HEX), (error) => error instanceof T1WordsError && /bytes/.test(error.message));
});

test("a file without the magic is refused as malformed", () => {
  const bytes = set([1]);
  bytes[0] ^= 1;
  assert.throws(() => T1Words.parse(bytes, DIGEST_HEX), /not a compiled-word set/);
});

test("a set for another control store's digest is refused", () => {
  const other = DIGEST.map((byte, n) => (n === 31 ? byte ^ 0x80 : byte));
  assert.throws(() => T1Words.parse(set([1], other), DIGEST_HEX), /another module/);
});

test("the module's digest must be 64 lowercase hexadecimal digits", () => {
  assert.equal(isDigestHex(DIGEST_HEX), true);
  for (const bad of [DIGEST_HEX.toUpperCase(), DIGEST_HEX.slice(1), `${DIGEST_HEX}0`, "", 7, null])
    assert.equal(isDigestHex(bad), false, String(bad));
  assert.throws(() => T1Words.parse(set([1]), DIGEST_HEX.slice(2)), /64 hexadecimal digits/);
});
