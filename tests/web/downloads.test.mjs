// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// The browser's download sink (web/downloads.ts; docs/chaosnet-peer.md
// 6.4, 10, 11), driven through the core's lm_host.download_* imports over
// a memory as the peer calls them: the seventeenth begin while 16 files
// are held, open or awaiting the user's answer; an append past the 32 MiB
// held; a file's place freed by the user's answer or the peer's discard;
// Refuse refusing every later begin; and what Save hands the page.

import assert from "node:assert/strict";
import { test } from "node:test";
import v8 from "node:v8";
import vm from "node:vm";
import { DownloadSink, FILL_BLOCK_BYTES, HELD_BYTES_MAX, HELD_FILES_MAX } from "../../web/downloads.ts";

/* A sink over a memory of one page, with the names and bytes the peer passes written into it. */
function sinkOver() {
  const memory = new WebAssembly.Memory({ initial: 1 });
  const finished = [];
  const sink = new DownloadSink((download) => finished.push(download));
  const imports = sink.imports(() => memory);
  const bytes = new Uint8Array(memory.buffer);
  const begin = (name) => {
    const encoded = new TextEncoder().encode(name);
    bytes.set(encoded, 0);
    return imports.download_begin(0, encoded.length, 0);
  };
  /* Appends count bytes of value, from offset 1024 of the memory, in pieces of at most 488 as a packet carries them. */
  const append = (file, count, value = 0x41) => {
    bytes.fill(value, 1024, 1024 + Math.min(count, 488));
    for (let left = count; left > 0; left -= 488)
      if (imports.download_append(file, 1024, Math.min(left, 488)) !== 1) return false;
    return true;
  };
  return { memory, sink, imports, finished, begin, append };
}

const joined = (parts) => Buffer.concat(parts.map((part) => Buffer.from(part)));

/*
 * Section 12's download-file-limit row: two files of the 16 MiB limit fill
 * the sink to its 32 MiB, appended as the peer appends them, and the
 * memory the sink holds is reported as a diagnostic. The process's array
 * buffer total moves with other allocations, so only the sink's own count
 * is asserted.
 */
test("two files at the 16 MiB limit fill the sink to exactly 32 MiB", (t) => {
  const s = sinkOver();
  v8.setFlagsFromString("--expose-gc");
  const gc = vm.runInNewContext("gc");
  gc();
  const before = process.memoryUsage().arrayBuffers;
  const files = ["one.bin", "two.bin"].map((name) => s.begin(name));
  files.forEach((file) => assert.ok(s.append(file, HELD_BYTES_MAX / 2)));
  const third = s.begin("three.bin");
  assert.ok(third > 0);
  assert.equal(s.imports.download_append(third, 1024, 1), 0, "the sink is full");
  gc();
  const held = process.memoryUsage().arrayBuffers - before;
  t.diagnostic(`the sink holds ${s.sink.heldBytes} bytes in ${held} bytes of array buffers`);
  assert.equal(s.sink.heldBytes, HELD_BYTES_MAX);
});

test("the sink refuses the seventeenth begin while 16 files are held, open or awaiting the answer", () => {
  const s = sinkOver();
  const files = Array.from({ length: HELD_FILES_MAX }, (_, i) => s.begin(`f${i}.text`));
  assert.ok(files.every((file) => file > 0));
  assert.equal(new Set(files).size, HELD_FILES_MAX);
  assert.equal(s.begin("seventeen.text"), 0, "16 open files");
  /* Half finish and await the answer: still 16 held. */
  files.slice(0, 8).forEach((file) => s.imports.download_finish(file));
  assert.equal(s.finished.length, 8);
  assert.equal(s.begin("seventeen.text"), 0, "8 open and 8 awaiting");
  /* The peer's discard of an open file frees its place. */
  s.imports.download_discard(files[8]);
  const next = s.begin("seventeen.text");
  assert.ok(next > 0);
  assert.equal(s.begin("eighteen.text"), 0);
  /* So does the user's answer, which a discarded or open file cannot take. */
  assert.equal(s.sink.answer(files[8], "save"), null, "a discarded file has no answer");
  assert.equal(s.sink.answer(next, "save"), null, "an open file has no answer");
  assert.deepEqual(s.sink.answer(files[0], "discard"), []);
  assert.equal(s.sink.answer(files[0], "save"), null, "an answered file is gone");
  assert.ok(s.begin("eighteen.text") > 0);
  assert.equal(s.sink.heldFiles, HELD_FILES_MAX);
});

test("an append that would take the held bytes past 32 MiB is refused, whatever the file", () => {
  const s = sinkOver();
  const a = s.begin("a.bin");
  const b = s.begin("b.bin");
  assert.ok(s.append(a, HELD_BYTES_MAX / 2));
  assert.ok(s.append(b, HELD_BYTES_MAX / 2 - 100));
  assert.equal(s.sink.heldBytes, HELD_BYTES_MAX - 100);
  assert.equal(s.imports.download_append(b, 1024, 101), 0, "one byte past the limit");
  assert.equal(s.sink.heldBytes, HELD_BYTES_MAX - 100, "a refused append takes nothing");
  assert.equal(s.imports.download_append(a, 1024, 100), 1, "up to the limit exactly");
  /* The peer discards the file whose write failed; its bytes are free again. */
  s.imports.download_discard(b);
  assert.equal(s.sink.heldBytes, HELD_BYTES_MAX / 2 + 100);
  const c = s.begin("c.bin");
  assert.ok(s.append(c, 1000));
});

test("Save hands over exactly the file's bytes, Refuse refuses every later begin, and nothing finished twice", () => {
  const s = sinkOver();
  const file = s.begin("notes.text");
  const expected = Buffer.alloc(FILL_BLOCK_BYTES + 1000);
  for (let at = 0; at < expected.length; at += 488) {
    const piece = Buffer.alloc(Math.min(488, expected.length - at), at % 251);
    piece.copy(expected, at);
    new Uint8Array(s.memory.buffer).set(piece, 2048);
    assert.equal(s.imports.download_append(file, 2048, piece.length), 1);
  }
  s.imports.download_finish(file);
  s.imports.download_finish(file);
  assert.deepEqual(s.finished, [{ id: file, name: "notes.text", size: expected.length }]);
  assert.equal(s.imports.download_append(file, 1024, 1), 0, "a finished file takes no more bytes");
  s.imports.download_discard(file);
  const parts = s.sink.answer(file, "save");
  assert.deepEqual(joined(parts), expected);
  assert.equal(s.sink.heldBytes, 0);
  const empty = s.begin("empty.text");
  s.imports.download_finish(empty);
  assert.deepEqual(s.sink.answer(empty, "save"), [], "an empty file saves no bytes");
  const other = s.begin("other.text");
  s.imports.download_finish(other);
  assert.deepEqual(s.sink.answer(other, "refuse"), []);
  assert.equal(s.begin("later.text"), 0, "refused for the rest of the session");
});

test("the sink refuses a name the peer never passes and a range outside the memory", () => {
  const s = sinkOver();
  for (const name of ["", ".hidden", "a b", "a/b", "caf\u00e9", "x".repeat(256)]) assert.equal(s.begin(name), 0, JSON.stringify(name));
  assert.ok(s.begin("x".repeat(255)) > 0);
  const size = s.memory.buffer.byteLength;
  assert.equal(s.imports.download_begin(size - 2, 3, 0), 0);
  const file = s.begin("ok.text");
  assert.equal(s.imports.download_append(file, size - 10, 11), 0);
  assert.equal(s.imports.download_append(file, -1, 1), 0, "an address past 2^31 is unsigned, outside the memory");
  assert.equal(s.imports.download_append(9999, 1024, 1), 0, "no such file");
  assert.equal(s.sink.heldBytes, 0);
});

test("an import that fails refuses or drops instead of throwing into the core", () => {
  const memory = new WebAssembly.Memory({ initial: 1 });
  const sink = new DownloadSink(() => { throw new Error("the post failed"); });
  const broken = sink.imports(() => { throw new Error("no memory"); });
  assert.equal(broken.download_begin(0, 1, 0), 0);
  assert.equal(broken.download_append(1, 0, 1), 0);
  const imports = sink.imports(() => memory);
  new Uint8Array(memory.buffer).set([0x61], 0);
  const file = imports.download_begin(0, 1, 0);
  assert.equal(imports.download_append(file, 0, 1), 1);
  assert.doesNotThrow(() => imports.download_finish(file));
  assert.equal(sink.heldFiles, 0, "a file whose finish the page was not told of frees its place");
  assert.equal(sink.heldBytes, 0);
  assert.doesNotThrow(() => imports.download_discard(file));
});
