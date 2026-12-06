// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// The page's two key clusters (web/key-clusters.ts): between them they
// hold every palette key once, and arrangeKeys gives each button its cap,
// keeps its full name as its accessible name and puts a key neither
// cluster names among the command keys.

import assert from "node:assert/strict";
import { test } from "node:test";
import { ACTING_KEYS, arrangeKeys, COMMAND_KEYS, latchedLabel, legend, SHIFT_KEYS } from "../../web/key-clusters.ts";
import { CADET_SHIFTING, FUNCTION_KEYS, LOCK_KEYS, PALETTE_KEYS } from "../../web/keymap.ts";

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

test("Keys names the latched keys short: the prefixes run together, then numerals and locks, in the order latched", () => {
  assert.equal(latchedLabel([]), "");
  assert.equal(latchedLabel(["Left control", "Left Meta"]), "C-M-");
  assert.equal(latchedLabel(["Left super", "Left Hyper", "Left Top", "Left Greek"]), "S-H-T-G-");
  assert.equal(latchedLabel(["Right Super", "Right Meta"]), "S-M-", "either side, whatever the name's case");
  assert.equal(latchedLabel(["Caps Lock", "Left control", "Roman III", "Left Meta"]), "C-M- Caps III");
  assert.equal(latchedLabel(["Roman I", "Roman II", "Roman IV", "Mode lock", "Alt Lock"]), "I II IV Mode Alt");
  assert.equal(latchedLabel(["Left Shift"]), "Shift", "a key without a short name shows its name without its side");
});

test("every latching palette key has a short name on Keys", () => {
  const latching = [...PALETTE_KEYS].filter((name) => LOCK_KEYS.has(name) || CADET_SHIFTING.has(name) || name.startsWith("Roman "));
  assert.ok(latching.length >= 13);
  for (const name of latching) assert.ok(latchedLabel([name]).length <= 4, `${name} shows as ${latchedLabel([name])}`);
});

test("only the command keys that act on the machine close the Keys pop-up; typing and editing keys leave it open", () => {
  assert.deepEqual([...ACTING_KEYS].filter((name) => !COMMAND_KEYS.includes(name)), [], "each is a command key");
  for (const name of ["Abort", "Break", "resume", "Call", "Help", "network", "system", "terminal", "status", "macro",
    "Clear Input", "clear screen", "hold output", "Stop Output", "End", "Line"]) assert.ok(ACTING_KEYS.has(name), name);
  for (const name of ["Open parenthesis", "Close parenthesis", "plus-minus", "{", "}", "rubout", "Delete", "Quote",
    "Overstrike", "Alt Mode", "Hand Left", "Hand Right", "Up Thumb", "Down Thumb", "Roman I", "Repeat"]) {
    assert.ok(!ACTING_KEYS.has(name), name);
  }
});
