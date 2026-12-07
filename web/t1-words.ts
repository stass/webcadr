// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// The control-store words T1's module compiles (docs/inside-view.md 7.2),
// served beside the page under T1_WORDS_FILE as page material, which
// tools/gen-t1-words writes when the module is built: T1_WORDS_MAGIC, the
// module's SHA-256, then one bit a word, word a at byte a / 8, bit a % 8.
// The file is untrusted input: it is used only when it is exactly that
// long, starts with the magic and names the SHA-256 the asset manifest
// pins for the module, so it describes the very module the worker
// checked and loaded. The view asks for it only once steps have run in
// compiled microcode, which shows the core holds that module for the
// loaded control store.

import { CONTROL_WORDS } from "./micro-labels.ts";

/* The name the build serves the set under (make web-t1). */
export const T1_WORDS_FILE = "ucode-compiled-323.bin";
export const T1_WORDS_MAGIC = "LMT1SET1";
const DIGEST_BYTES = 32;
export const T1_WORDS_BYTES = T1_WORDS_MAGIC.length + DIGEST_BYTES + CONTROL_WORDS / 8;

export class T1WordsError extends Error {}

/* A SHA-256 as the asset manifest writes it: 64 lowercase hexadecimal digits. */
export const isDigestHex = (text: unknown): text is string => typeof text === "string" && /^[0-9a-f]{64}$/.test(text);

export class T1Words {
  private readonly bits: Uint8Array;
  /* How many words T1 compiles. */
  readonly count: number;

  private constructor(bits: Uint8Array) {
    this.bits = bits;
    this.count = bits.reduce((sum, byte) => {
      let ones = 0;
      for (let b = byte; b !== 0; b &= b - 1) ones++;
      return sum + ones;
    }, 0);
  }

  /* The set in bytes, checked whole against the module's pinned SHA-256, as 64 hex digits. */
  static parse(bytes: Uint8Array, digest: string): T1Words {
    if (!isDigestHex(digest)) throw new T1WordsError("the module's digest is not 64 hexadecimal digits");
    if (bytes.length !== T1_WORDS_BYTES) throw new T1WordsError(`the set is not ${T1_WORDS_BYTES} bytes`);
    const magic = T1_WORDS_MAGIC.length;
    if (!Array.from(T1_WORDS_MAGIC, (c) => c.charCodeAt(0)).every((code, n) => bytes[n] === code))
      throw new T1WordsError("the file is not a compiled-word set");
    const named = Array.from(bytes.subarray(magic, magic + DIGEST_BYTES), (byte) => byte.toString(16).padStart(2, "0")).join("");
    if (named !== digest) throw new T1WordsError("the set is for another module");
    return new T1Words(bytes.slice(magic + DIGEST_BYTES));
  }

  /* Whether T1 compiles the word at a control-store address. */
  has(word: number): boolean {
    return word >= 0 && word < CONTROL_WORDS && ((this.bits[word >>> 3]! >>> (word & 7)) & 1) === 1;
  }
}
