// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// The worker's check of the page's messages (web/protocol.ts): every
// field's type, range and size, and a reason for each refusal.

import assert from "node:assert/strict";
import { test } from "node:test";
import { inspect } from "node:util";
import { checkPageMessage, DISK_MAX_BYTES, PROM_MAX_BYTES } from "../../web/protocol.ts";

const start = (more = {}) => ({
  type: "start", prom: new ArrayBuffer(8), disk: new ArrayBuffer(1024), stepLimit: 0, ...more,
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

test("a start message's buffers must be ArrayBuffers within their bounds, and its step limit a count", () => {
  refused(start({ prom: new Uint8Array(8) }), /PROM/);
  refused(start({ prom: new ArrayBuffer(0) }), /PROM/);
  refused(start({ disk: new SharedArrayBuffer(1024) }), /disk/);
  refused(start({ prom: new ArrayBuffer(PROM_MAX_BYTES + 1) }), /PROM/);
  refused(start({ disk: "disk.img" }), /disk/);
  refused(start({ stepLimit: -1 }), /step limit/);
  refused(start({ stepLimit: 2 ** 53 }), /step limit/);
  refused(start({ stepLimit: undefined }), /step limit/);
  assert.ok(DISK_MAX_BYTES % 1024 === 0);
});

test("a shown message names a frame by its serial, a positive safe integer", () => {
  assert.deepEqual(checkPageMessage({ type: "shown", serial: 1, extra: 2 }), { ok: true, message: { type: "shown", serial: 1 } });
  for (const serial of [0, -1, 1.5, "1", 2 ** 53, undefined]) refused({ type: "shown", serial }, /serial is not a frame number/);
});
