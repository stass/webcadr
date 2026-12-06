// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// The page's two key clusters (web/key-clusters.ts): between them they
// hold every palette key once, and arrangeKeys gives each button its cap,
// keeps its full name as its accessible name and puts a key neither
// cluster names among the command keys.

import assert from "node:assert/strict";
import { test } from "node:test";
import { arrangeKeys, COMMAND_KEYS, legend, SHIFT_KEYS } from "../../web/key-clusters.ts";
import { FUNCTION_KEYS, PALETTE_KEYS } from "../../web/keymap.ts";

/* A palette button as web/input.ts makes it: named by its text. */
const button = (name) => {
  const attributes = new Map();
  return {
    textContent: name,
    title: "",
    dataset: {},
    attributes,
    setAttribute: (attribute, value) => attributes.set(attribute, value),
  };
};

const cluster = () => {
  const buttons = [];
  return { buttons, append: (b) => buttons.push(b) };
};

const arranged = (names) => {
  const shift = cluster();
  const command = cluster();
  arrangeKeys(names.map(button), shift, command);
  return { shift: shift.buttons, command: command.buttons };
};

const names = (buttons) => buttons.map((b) => b.attributes.get("aria-label"));

test("the two clusters hold every palette key exactly once", () => {
  const listed = [...SHIFT_KEYS, ...COMMAND_KEYS];
  assert.equal(new Set(listed).size, listed.length, "a key is listed twice");
  assert.deepEqual([...listed].sort(), [...PALETTE_KEYS].sort());
});

test("arrangeKeys places each palette button in its cluster in the clusters' order", () => {
  const { shift, command } = arranged([...PALETTE_KEYS]);
  assert.deepEqual(names(shift), [...SHIFT_KEYS]);
  assert.deepEqual(names(command), [...COMMAND_KEYS]);
});

test("each key keeps its full name as its accessible name and title, and shows its cap", () => {
  const { shift, command } = arranged([...PALETTE_KEYS]);
  for (const b of [...shift, ...command]) {
    const name = b.attributes.get("aria-label");
    assert.equal(b.title, name);
    assert.equal(b.textContent, legend(name));
  }
});

test("a cap drops the key's side and stands its words one to a line", () => {
  assert.equal(legend("Left control"), "control");
  assert.equal(legend("Right Hyper"), "Hyper");
  assert.equal(legend("Left Hyper"), "Hyper");
  assert.equal(legend("Caps Lock"), "Caps\nLock");
  assert.equal(legend("Hand Left"), "Hand\nLeft");
  assert.equal(legend("Abort"), "Abort");
});

test("a symbol key shows its symbol, marked as one", () => {
  const { shift, command } = arranged(["plus-minus", "Open parenthesis", "{", "Abort"]);
  assert.deepEqual(shift.map((b) => b.textContent), ["{"]);
  assert.deepEqual(command.map((b) => b.textContent), ["Abort", "(", "\u00b1"]);
  assert.ok("symbol" in shift[0].dataset);
  assert.ok("symbol" in command[1].dataset);
  assert.ok("symbol" in command[2].dataset);
  assert.ok(!("symbol" in command[0].dataset));
});

test("each cluster is whole rows of four keys, so its grid has no holes", () => {
  assert.equal(SHIFT_KEYS.length % 4, 0);
  assert.equal(COMMAND_KEYS.length % 4, 0);
});

test("the palette offers only the left hand's Top, Greek and Hyper, captioned without the side", () => {
  assert.deepEqual(PALETTE_KEYS.filter((name) => /Top|Greek|Hyper/.test(name)), ["Left Hyper", "Left Top", "Left Greek"]);
  assert.deepEqual(["Left Greek", "Left Top", "Left Hyper"].map(legend), ["Greek", "Top", "Hyper"]);
});

test("a Roman numeral key's cap is its numeral, not set as a symbol, and keeps its full name", () => {
  const roman = ["Roman I", "Roman II", "Roman III", "Roman IV"];
  assert.deepEqual(roman.map(legend), ["I", "II", "III", "IV"]);
  const { shift } = arranged(roman);
  assert.deepEqual(shift.map((b) => b.textContent), ["I", "II", "III", "IV"]);
  assert.deepEqual(names(shift), roman);
  assert.deepEqual(shift.map((b) => b.title), roman);
  assert.ok(shift.every((b) => !("symbol" in b.dataset)));
});

test("a key neither cluster names joins the command keys, after the listed ones", () => {
  const { shift, command } = arranged(["Abort", "Mystery Key", "Left Meta"]);
  assert.deepEqual(names(shift), ["Left Meta"]);
  assert.deepEqual(names(command), ["Abort", "Mystery Key"]);
  assert.equal(command[1].textContent, "Mystery\nKey");
  assert.equal(command[1].title, "Mystery Key");
});

test("a key a function key presses names it on its cap, and only those do", () => {
  const { shift, command } = arranged([...PALETTE_KEYS]);
  const fkeys = new Map([...shift, ...command].filter((b) => "fkey" in b.dataset)
    .map((b) => [b.attributes.get("aria-label"), b.dataset.fkey]));
  assert.deepEqual(fkeys, new Map(FUNCTION_KEYS.map(([code, name]) => [name, code])));
  assert.equal(fkeys.get("system"), "F1");
});
