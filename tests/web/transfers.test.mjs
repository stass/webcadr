// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// The page's side of uploads and downloads (web/transfers.ts;
// docs/chaosnet-peer.md 6.3, 6.4, 11): each refusal of an upload, made
// before the file is read and named with the file and the reason; uploads
// taken one at a time in order; the download question asked one at a
// time, Save saving exactly the bytes asked about under the name asked
// about; and the worker's file messages checked (web/protocol.ts).

import assert from "node:assert/strict";
import { test } from "node:test";
import { checkPageMessage, refusalAnswer } from "../../web/protocol.ts";
import { downloadQuestion, Transfers, UPLOAD_FILES_MAX, UPLOAD_TOTAL_MAX } from "../../web/transfers.ts";

const MIB = 1024 * 1024;

/*
 * A Transfers over a fake worker that adds each upload unless refuse
 * names it, a user who answers with answers in turn, and a browser whose
 * save throws saveError when one is given.
 */
function transfersOver({ refuse = new Map(), answers = [], saveError = undefined } = {}) {
  const posted = [];
  const notices = [];
  const asked = [];
  const saved = [];
  let transfers;
  const host = {
    post: (message) => {
      posted.push(message);
      if (message.type === "upload") queueMicrotask(() => transfers.uploadAnswered(refuse.get(message.name) ?? null));
    },
    notice: (text) => notices.push(text),
    ask: async (question) => (asked.push(question), answers.shift() ?? "discard"),
    save: (parts, name) => {
      if (saveError !== undefined) throw saveError;
      saved.push({ bytes: Buffer.concat(parts.map((part) => Buffer.from(part))), name });
    },
  };
  transfers = new Transfers(host);
  return { transfers, posted, notices, asked, saved };
}

/* A file whose reads are counted; its bytes are size bytes of 0x61, or read when given. */
function file(name, size, read = undefined) {
  const f = { name, size, reads: 0 };
  f.arrayBuffer = async () => (f.reads++, read ?? new Uint8Array(size).fill(0x61).buffer);
  return f;
}

test("an upload that breaks a name rule or the entry size is refused unread, with the file and the reason", async () => {
  const t = transfersOver();
  const refused = [
    [file("", 1), "the name is not 1 to 255 characters"],
    [file("x".repeat(256), 1), "the name is not 1 to 255 characters"],
    [file("my notes.text", 1), "the name holds a space"],
    [file("caf\u00e9.text", 1), "outside printable ASCII"],
    [file("a/b", 1), "a '/'"],
    [file(".profile", 1), "starts with '.'"],
    [file("big.bin", 16 * MIB + 1), "over 16 MiB"],
  ];
  await t.transfers.upload(refused.map(([f]) => f));
  assert.deepEqual(refused.map(([f]) => f.reads), refused.map(() => 0), "no refused file is read");
  assert.equal(t.posted.length, 0);
  refused.forEach(([f, reason], i) => {
    assert.ok(t.notices[i].startsWith(`upload ${f.name} refused: `), t.notices[i]);
    assert.ok(t.notices[i].includes(reason), `${t.notices[i]} names ${reason}`);
  });
});

test("an upload past the count or the total, or equal to an uploaded name ignoring case, is refused unread", async () => {
  const t = transfersOver();
  assert.deepEqual(await t.transfers.upload([file("Notes.text", 3), file("a.bin", 16 * MIB), file("b.bin", 16 * MIB),
    file("c.bin", 16 * MIB), file("NOTES.TEXT", 1)]), [true, true, true, true, false], "each file's outcome, in order");
  const duplicate = t.notices.at(-1);
  assert.match(duplicate, /^upload NOTES\.TEXT refused: a file of that name, ignoring case, is uploaded already$/);
  const rest = UPLOAD_TOTAL_MAX - 48 * MIB - 3;
  const over = file("over.bin", rest + 1);
  await t.transfers.upload([over]);
  assert.equal(over.reads, 0);
  assert.match(t.notices.at(-1), /^upload over\.bin refused: the uploads would pass 64 MiB in all$/);
  await t.transfers.upload([file("exact.bin", rest)]);
  assert.match(t.notices.at(-1), /^upload exact\.bin, .* bytes, is \/upload\/exact\.bin on the file server$/);

  const many = transfersOver();
  await many.transfers.upload(Array.from({ length: UPLOAD_FILES_MAX }, (_, i) => file(`f${i}`, 0)));
  const last = file("one-more", 0);
  await many.transfers.upload([last]);
  assert.equal(last.reads, 0);
  assert.equal(many.notices.at(-1), `upload one-more refused: ${UPLOAD_FILES_MAX} files are uploaded already`);
});

test("uploads go one at a time in order, a short read and the worker's refusal are notices, and a refused name stays free", async () => {
  const t = transfersOver({ refuse: new Map([["second.text", "the upload is refused: no peer"]]) });
  const short = file("short.text", 10, new ArrayBuffer(9));
  await Promise.all([t.transfers.upload([file("first.text", 2), short]), t.transfers.upload([file("second.text", 4)])]);
  assert.deepEqual(t.posted.map((m) => [m.type, m.name, m.bytes.byteLength]), [["upload", "first.text", 2], ["upload", "second.text", 4]]);
  assert.match(t.notices[0], /^upload first\.text, 2 bytes, is \/upload\/first\.text on the file server$/);
  assert.equal(t.notices[1], "upload short.text refused: reading it gave 9 bytes, not 10");
  assert.equal(t.notices[2], "upload second.text refused: the upload is refused: no peer");
  assert.equal(t.transfers.refusal({ name: "second.text", size: 1 }), null, "a refused upload's name is not taken");
  t.transfers.uploadAnswered(null);
  assert.equal(t.notices.at(-1), "upload answer refused: no upload is in flight");
});

test("each download is asked about in turn and Save saves exactly the bytes asked about under its name", async () => {
  const t = transfersOver({ answers: ["save", "discard", "refuse"] });
  t.transfers.downloadFinished(1, "notes.text", 5);
  t.transfers.downloadFinished(2, "other.text", 7);
  t.transfers.downloadFinished(3, "third.text", 0);
  t.transfers.downloadFinished(4, "../evil", 1);
  await new Promise((resolve) => setTimeout(resolve, 0));
  assert.deepEqual(t.asked, [downloadQuestion("notes.text", 5), downloadQuestion("other.text", 7), downloadQuestion("third.text", 0)]);
  assert.equal(t.asked[0], "Save notes.text (5 bytes) from the guest?");
  assert.deepEqual(t.posted, [{ type: "download-answer", id: 4, answer: "discard" }, { type: "download-answer", id: 1, answer: "save" },
    { type: "download-answer", id: 2, answer: "discard" }, { type: "download-answer", id: 3, answer: "refuse" }]);
  assert.match(t.notices[0], /^download 4 refused: the name/);
  /* Bytes for a file not asked to be saved, or of another length, are never saved. */
  t.transfers.downloadBytes(2, [new Uint8Array(7)]);
  t.transfers.downloadBytes(1, [new Uint8Array([1, 2]), new Uint8Array([3, 4])]);
  assert.deepEqual(t.saved, []);
  assert.match(t.notices.at(-2), /^download 2 refused: the user was not asked to save it$/);
  assert.match(t.notices.at(-1), /^download notes\.text not saved: its bytes are not the 5 asked about$/);
  const again = transfersOver({ answers: ["save"] });
  again.transfers.downloadFinished(9, "notes.text", 5);
  await new Promise((resolve) => setTimeout(resolve, 0));
  again.transfers.downloadBytes(9, [new Uint8Array([104, 105]), new Uint8Array([33, 10, 12])]);
  assert.deepEqual(again.saved, [{ bytes: Buffer.from("hi!\n\f"), name: "notes.text" }]);
});

test("the worker takes an upload or a download answer only in its checked shape", () => {
  assert.ok(checkPageMessage({ type: "upload", name: "a.text", bytes: new ArrayBuffer(0) }).ok);
  assert.ok(!checkPageMessage({ type: "upload", name: "", bytes: new ArrayBuffer(1) }).ok);
  assert.ok(!checkPageMessage({ type: "upload", name: "a", bytes: new ArrayBuffer(16 * MIB + 1) }).ok);
  assert.ok(!checkPageMessage({ type: "upload", name: "a", bytes: new Uint8Array(1) }).ok);
  assert.ok(checkPageMessage({ type: "download-answer", id: 1, answer: "save" }).ok);
  assert.ok(!checkPageMessage({ type: "download-answer", id: 0, answer: "save" }).ok);
  assert.ok(!checkPageMessage({ type: "download-answer", id: 2 ** 32, answer: "save" }).ok);
  assert.ok(!checkPageMessage({ type: "download-answer", id: 1, answer: "yes" }).ok);
});

test("an upload the worker's check refuses is answered as refused, so the page's queue moves on", () => {
  const big = { type: "upload", name: "a", bytes: new ArrayBuffer(16 * MIB + 1) };
  const checked = checkPageMessage(big);
  assert.ok(!checked.ok);
  assert.deepEqual(refusalAnswer(big, checked.reason), { type: "uploaded", name: "a", refused: checked.reason });
  assert.deepEqual(refusalAnswer({ type: "upload", name: 7 }, "r"), { type: "uploaded", name: "", refused: "r" });
  assert.equal(refusalAnswer({ type: "download-answer", id: 0, answer: "save" }, "r"), null);
  assert.equal(refusalAnswer(null, "r"), null);
  assert.equal(refusalAnswer(["upload"], "r"), null);
});

test("after Refuse further downloads, the downloads already waiting are discarded without being asked", async () => {
  const t = transfersOver({ answers: ["refuse", "save"] });
  t.transfers.downloadFinished(1, "first.text", 1);
  t.transfers.downloadFinished(2, "second.text", 2);
  t.transfers.downloadFinished(3, "third.text", 3);
  await new Promise((resolve) => setTimeout(resolve, 0));
  t.transfers.downloadFinished(4, "fourth.text", 4);
  await new Promise((resolve) => setTimeout(resolve, 0));
  assert.deepEqual(t.asked, [downloadQuestion("first.text", 1)]);
  assert.deepEqual(t.posted, [{ type: "download-answer", id: 1, answer: "refuse" },
    { type: "download-answer", id: 2, answer: "discard" }, { type: "download-answer", id: 3, answer: "discard" },
    { type: "download-answer", id: 4, answer: "discard" }]);
});

test("a save the browser refuses is a notice, not a page failure", async () => {
  const t = transfersOver({ answers: ["save"], saveError: new Error("no blob") });
  t.transfers.downloadFinished(1, "notes.text", 2);
  await new Promise((resolve) => setTimeout(resolve, 0));
  assert.doesNotThrow(() => t.transfers.downloadBytes(1, [new Uint8Array(2)]));
  assert.equal(t.notices.at(-1), "download notes.text not saved: the browser did not take it (Error: no blob)");
});
