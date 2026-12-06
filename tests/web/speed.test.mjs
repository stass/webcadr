// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// The who-line's speed against a CADR (web/speed.ts): a steady rate gives
// its ratio to a CADR's 5.56 M microinstructions a second, the window
// smooths a spike, and there is no figure before the samples span enough
// time or once the meter is reset.

import assert from "node:assert/strict";
import { test } from "node:test";
import { CADR_STEPS_PER_SECOND, SPEED_MIN_SPAN_MS, SPEED_WINDOW_MS, SpeedMeter, speedText } from "../../web/speed.ts";

/* A status every 500 ms, as the worker posts them; steps(i) is the count at the i-th. */
const feed = (meter, count, steps, start = 0) => {
  for (let i = 0; i < count; i++) meter.sample(start + i * 500, steps(i));
};

test("a CADR runs one microinstruction each 180 ns", () => {
  assert.equal(Math.round(CADR_STEPS_PER_SECOND), 5_555_556);
});

test("a steady rate gives its ratio to a CADR, shown to one decimal", () => {
  const meter = new SpeedMeter();
  feed(meter, 20, (i) => BigInt(i) * 5_000_000n);
  assert.ok(Math.abs(meter.ratio - 10_000_000 / CADR_STEPS_PER_SECOND) < 1e-9);
  assert.equal(speedText(meter.ratio), "1.8x a CADR");
});

test("the window smooths a spike in one status's interval", () => {
  const meter = new SpeedMeter();
  /* 1 M steps each 500 ms, but 10 M in the interval ending at the 15th status. */
  feed(meter, 20, (i) => BigInt(i) * 1_000_000n + (i >= 15 ? 9_000_000n : 0n));
  const steady = 2_000_000 / CADR_STEPS_PER_SECOND;
  const spike = 20_000_000 / CADR_STEPS_PER_SECOND;
  assert.ok(meter.ratio > steady && meter.ratio < steady + (spike - steady) / 5,
    `the spike moves the figure by less than a fifth: ${meter.ratio}`);
});

test("the window keeps only about SPEED_WINDOW_MS of samples, so an old rate passes", () => {
  const meter = new SpeedMeter();
  feed(meter, 20, (i) => BigInt(i) * 9_000_000n);
  const at = 19 * 500;
  const base = 19n * 9_000_000n;
  feed(meter, SPEED_WINDOW_MS / 500 + 1, (i) => base + BigInt(i + 1) * 1_000_000n, at + 500);
  assert.ok(Math.abs(meter.ratio - 2_000_000 / CADR_STEPS_PER_SECOND) < 1e-9);
});

test("no figure before the samples span SPEED_MIN_SPAN_MS", () => {
  const meter = new SpeedMeter();
  assert.equal(meter.ratio, null);
  feed(meter, SPEED_MIN_SPAN_MS / 500, (i) => BigInt(i) * 1_000_000n);
  assert.equal(meter.ratio, null, "the samples span just under the minimum");
  meter.sample(SPEED_MIN_SPAN_MS, BigInt(SPEED_MIN_SPAN_MS / 500) * 1_000_000n);
  assert.notEqual(meter.ratio, null);
});

test("a reset, as on a pause, leaves no figure until a new window fills", () => {
  const meter = new SpeedMeter();
  feed(meter, 20, (i) => BigInt(i) * 1_000_000n);
  meter.reset();
  assert.equal(meter.ratio, null);
  feed(meter, 2, (i) => 20_000_000n + BigInt(i) * 1_000_000n, 60_000);
  assert.equal(meter.ratio, null);
});

test("a sample at a time that does not advance is dropped, and steps going backwards start again", () => {
  const meter = new SpeedMeter();
  feed(meter, 10, (i) => BigInt(i) * 1_000_000n);
  meter.sample(4500, 1_000_000_000n);
  assert.ok(Math.abs(meter.ratio - 2_000_000 / CADR_STEPS_PER_SECOND) < 1e-9);
  meter.sample(5000, 0n);
  assert.equal(meter.ratio, null);
});

test("a gap between samples longer than the window starts it again", () => {
  const meter = new SpeedMeter();
  feed(meter, 10, (i) => BigInt(i) * 1_000_000n);
  meter.sample(4500 + SPEED_WINDOW_MS + 1, 10_000_000n);
  assert.equal(meter.ratio, null);
});
