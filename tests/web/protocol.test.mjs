// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// The worker's check of the page's messages (web/protocol.ts): every
// field's type, range and size, and a reason for each refusal.

import assert from "node:assert/strict";
import { test } from "node:test";
import { inspect } from "node:util";
import { checkPageMessage, DISK_MAX_BYTES } from "../../web/protocol.ts";

const start = (more = {}) => ({
  type: "start", disk: { kind: "user", bytes: new ArrayBuffer(1024) }, stepLimit: 0, coldBoot: false, discard: false, unsaved: false,
  offerT1: true, ...more,
});
const refused = (data, reason) => {
  const checked = checkPageMessage(data);
  assert.equal(checked.ok, false, `accepted ${inspect(data)}`);
  assert.match(checked.reason, reason);
};

test("well-formed messages are accepted with only their own fields", () => {
  assert.deepEqual(checkPageMessage({ type: "key", word: 0xffffff, extra: 1 }),
    { ok: true, message: { type: "key", word: 0xffffff } });
  assert.deepEqual(checkPageMessage({ type: "mouse", dx: -2048, dy: 2047, switches: 7 }),
    { ok: true, message: { type: "mouse", dx: -2048, dy: 2047, switches: 7 } });
  const checked = checkPageMessage(start({ stepLimit: 5 }));
  assert.equal(checked.ok, true);
  assert.equal(checked.message.stepLimit, 5);
  assert.deepEqual(checkPageMessage(start({ disk: { kind: "release", world: "304", bytes: new ArrayBuffer(8) } })),
    { ok: true, message: { type: "start", disk: { kind: "release", world: "304" }, stepLimit: 0, coldBoot: false, discard: false,
      unsaved: false, offerT1: true } });
  for (const world of [undefined, "", 304, "../100", "X".repeat(17)])
    assert.equal(checkPageMessage(start({ disk: { kind: "release", world } })).ok, false, `world ${String(world)}`);
  assert.equal(checkPageMessage(start({ offerT1: false })).message.offerT1, false);
  assert.equal(checkPageMessage(start({ coldBoot: true })).message.coldBoot, true);
  assert.equal(checkPageMessage(start({ discard: true })).message.discard, true);
  assert.equal(checkPageMessage(start({ unsaved: true })).message.unsaved, true);
});

test("a start without a boolean cold boot, discard or unsaved choice is refused, as is one both discarding and unsaved", () => {
  refused(start({ unsaved: undefined }), /unsaved/);
  refused(start({ unsaved: "no" }), /unsaved/);
  refused(start({ discard: true, unsaved: true }), /cannot discard/);
  refused(start({ coldBoot: undefined }), /cold boot/);
  refused(start({ coldBoot: 1 }), /cold boot/);
  refused(start({ discard: undefined }), /discard/);
  refused(start({ discard: "yes" }), /discard/);
  refused(start({ offerT1: undefined }), /T1/);
  refused(start({ offerT1: 0 }), /T1/);
});

test("the saved disk's messages, page hidden and export, are accepted with only their type", () => {
  for (const type of ["hidden", "export"])
    assert.deepEqual(checkPageMessage({ type, extra: 1 }), { ok: true, message: { type } });
});

test("a reset message is refused: Reset is a start that discards (web/page.ts Page.reset)", () => {
  refused({ type: "reset" }, /unknown|type/);
});

test("a message that is not an object, or of an unknown type, is refused", () => {
  for (const data of [null, undefined, 3, "key", [], [{ type: "key", word: 1 }]]) refused(data, /not an object/);
  refused({ type: "boot" }, /unknown type/);
  refused({ type: { toString: () => "key" } }, /unknown type/);
});

test("key words outside 24 bits and non-integers are refused", () => {
  for (const word of [-1, 0x1000000, 1.5, "1", 1n, NaN, Infinity, undefined]) refused({ type: "key", word }, /24-bit/);
});

test("mouse counts and switches outside the board's range are refused", () => {
  refused({ type: "mouse", dx: -2049, dy: 0, switches: 0 }, /counts/);
  refused({ type: "mouse", dx: 0, dy: 2048, switches: 0 }, /counts/);
  refused({ type: "mouse", dx: 0, dy: 0.5, switches: 0 }, /counts/);
  refused({ type: "mouse", dx: 0, dy: 0, switches: 8 }, /switches/);
});

test("a pointer's place is a pixel of the mouse sheet: its corners are accepted with only x and y", () => {
  for (const [x, y] of [[0, 0], [767, 938]])
    assert.deepEqual(checkPageMessage({ type: "pointer", x, y, extra: 1 }), { ok: true, message: { type: "pointer", x, y } });
});

test("a pointer's place off the sheet, not an integer, or missing a coordinate is refused", () => {
  for (const [x, y] of [[-1, 0], [0, -1], [768, 0], [0, 939], [1.5, 0], [0, 0.5], [NaN, 0], [0, Infinity], ["1", 0], [0, 1n],
    [undefined, 0], [0, undefined], [null, 0]])
    refused({ type: "pointer", x, y }, /mouse sheet/);
  refused({ type: "pointer" }, /mouse sheet/);
  refused({ type: "pointer", x: 1 }, /mouse sheet/);
  refused({ type: "pointer", y: 1 }, /mouse sheet/);
});

test("a start message names the release disk or a user's disk of an ArrayBuffer within bounds, and its step limit a count", () => {
  const user = (bytes) => start({ disk: { kind: "user", bytes } });
  refused(user(new Uint8Array(8)), /disk image/);
  refused(user(new ArrayBuffer(0)), /disk image/);
  refused(user(new SharedArrayBuffer(1024)), /disk image/);
  refused(user("disk.img"), /disk image/);
  refused(start({ disk: "disk.img" }), /disk choice is not an object/);
  refused(start({ disk: new ArrayBuffer(1024) }), /neither/);
  refused(start({ disk: { kind: "prom" } }), /neither/);
  refused(start({ stepLimit: -1 }), /step limit/);
  refused(start({ stepLimit: 2 ** 53 }), /step limit/);
  refused(start({ stepLimit: undefined }), /step limit/);
  assert.ok(DISK_MAX_BYTES % 1024 === 0);
});

test("a shown message names a frame by its serial, a positive safe integer", () => {
  assert.deepEqual(checkPageMessage({ type: "shown", serial: 1, extra: 2 }), { ok: true, message: { type: "shown", serial: 1 } });
  for (const serial of [0, -1, 1.5, "1", 2 ** 53, undefined]) refused({ type: "shown", serial }, /serial is not a frame number/);
});
