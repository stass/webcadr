// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// The page session of docs/chaosnet-peer.md package P7 (section 11), shared
// by the Wasm core's test under Node (peer-core.test.mjs) and the browser
// test (tests/browser/peer.test.mjs). From the Listener checkpoint the
// guest asks the peer for the time with CHAOS:HOST-TIME (section 1), then
// loads the smallest QFASL file of the S4.4 session's LOCAL-FILE load,
// file/fsacc.qfasl, from the lazy pack, answering the login prompt as the
// session does. The keys come from the reference's recording
// (tests/fixtures/100/cadet-keys.events, as tests/integration/peer_session.rb
// reads it) and, for '"', '/' and '.', from the keyboard table, as
// tests/integration/test_s4_peer_files.rb gives them.

import { readFileSync } from "node:fs";
import { join, resolve } from "node:path";

const ROOT = resolve(import.meta.dirname, "../..");
const TYPED = "abcdefghijklmnopqrstuvwxyz():-'Y 0123456789";
const LEFT_SHIFT = [0o76200024, 0o76200424];
const EXTRA = new Map([
  ['"', [LEFT_SHIFT[0], 0o76200133, 0o76200533, LEFT_SHIFT[1]]],
  ["/", [0o76200174, 0o76200574]],
  [".", [0o76200074, 0o76200474]],
]);

/* Each character the session types to its key words, presses and releases in order. */
export const KEY_WORDS = (() => {
  const codes = readFileSync(join(ROOT, "tests/fixtures/100/cadet-keys.events"), "latin1").split("\n")
    .filter((line) => line !== "" && !line.startsWith("#")).map((line) => parseInt(line.split(/\s+/)[2], 8));
  const chars = [...`${TYPED}\n`];
  const widths = chars.map((c) => (/[A-Z]/.test(c) ? 4 : 2));
  if (widths.reduce((a, b) => a + b) !== codes.length) throw new Error("cadet-keys.events does not hold TYPED and Return");
  return new Map([...chars.map((c, i) => [c, codes.splice(0, widths[i])]), ...EXTRA]);
})();

/* The file the session loads: the smallest of LOCAL-FILE's four (fsacc, 10244 bytes) and its pack entry. */
export const LOADED = { name: "file/fsacc.qfasl", entry: 261 };

/* A long line typed at one boundary loses keys (test_s4_peer_files.rb): pieces of at most CHUNK, SPACING apart. */
export const CHUNK = 24;
export const SPACING = 1_000_000;

/*
 * The session's lines, each with the boundaries after the previous
 * line's last piece by which the guest has shown its prompt. The Listener
 * reads / as an escape, so each / of the pathname is typed twice; a form
 * takes no Return.
 */
export const SCRIPT = [
  { after: 1_000_000, text: "(chaos:host-time)" },
  { after: 10_000_000, text: '(load "mit-oz://tree//file//fsacc.qfasl")' },
  { after: 10_000_000, text: "lispm\n" },
];

const fail = (c) => {
  throw new Error(`no key types ${JSON.stringify(c)}`);
};

/* A script (SCRIPT by default) as pieces, each with its boundary after the start and its key words. */
export function pieces(start, script = SCRIPT) {
  let at = start;
  return script.flatMap(({ after, text }) => {
    at += after - SPACING;
    return Array.from({ length: Math.ceil(text.length / CHUNK) }, (_, i) => {
      at += SPACING;
      const piece = text.slice(i * CHUNK, (i + 1) * CHUNK);
      return { at, text: piece, words: [...piece].flatMap((c) => KEY_WORDS.get(c) ?? fail(c)) };
    });
  });
}
