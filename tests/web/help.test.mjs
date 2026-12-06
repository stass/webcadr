// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// The Help panel's tour (web/tour.ts) against its source of truth,
// docs/things-to-try.md: the same sections and item titles in order, every
// form it types written in the doc, the Keys table row for row; and that
// Type it types each form as the soft keyboard's text path types it.

import assert from "node:assert/strict";
import { readFileSync } from "node:fs";
import { test } from "node:test";
import { Keyboard, Latches, TextInput } from "../../web/input.ts";
import { KEYS, TOUR, typedText } from "../../web/tour.ts";
import { DEMOS } from "../../web/demos.ts";
import { FUNCTION_KEYS } from "../../web/keymap.ts";
import { PacedTyping, PIECE, SPACING } from "../../web/typing.ts";

const DOC = readFileSync(new URL("../../docs/things-to-try.md", import.meta.url), "utf8");
const docLines = DOC.split("\n");
/* The doc as one line, as Markdown joins a paragraph's lines. */
const docText = DOC.replace(/\n/g, " ");
/* The doc's sections after Keys, each with its numbered item titles. */
const docSections = docLines.reduce((sections, line) => {
  const section = /^## (.+)$/.exec(line);
  const item = /^### (\d+)\. (.+)$/.exec(line);
  if (section) return [...sections, { title: section[1], items: [] }];
  if (item) sections.at(-1).items.push({ number: Number(item[1]), title: item[2] });
  return sections;
}, []).filter((section) => section.title !== "Keys");
const docCode = new Set([...docText.matchAll(/`([^`]+)`/g)].map((m) => m[1]));
const forms = TOUR.flatMap((section) => section.items).flatMap((item) => [...item.steps, ...item.see])
  .filter((part) => typeof part === "object" && "type" in part);

test("the tour has the doc's 28 items, its sections and titles in order", () => {
  assert.equal(TOUR.flatMap((section) => section.items).length, 28);
  assert.deepEqual(TOUR.map((section) => section.title), docSections.map((section) => section.title));
  assert.deepEqual(TOUR.map((section) => section.items.map((item) => item.title)),
    docSections.map((section) => section.items.map((item) => item.title)));
  assert.deepEqual(docSections.flatMap((section) => section.items.map((item) => item.number)),
    Array.from({ length: 28 }, (_, i) => i + 1), "the doc numbers its items 1 to 28");
});

test("every form Type it types is written in the doc", () => {
  assert.ok(forms.length > 27);
  for (const form of forms) assert.ok(docCode.has(form.type), `the doc has no \`${form.type}\``);
});

test("Type it adds a RETURN only where the doc's item types one, and never after a Lisp form", () => {
  const entered = forms.filter((form) => form.enter === true).map((form) => form.type);
  assert.deepEqual(entered, ["OZ: /tree/demo/worm.lisp", "hacks:qix"]);
  /* In the doc, RETURN follows the form's code span in the same sentence. */
  for (const text of entered) {
    const at = docText.indexOf(`\`${text}\``);
    assert.ok(at >= 0 && /^[^.]*RETURN/.test(docText.slice(at + text.length + 2)), `the doc types RETURN after ${text}`);
  }
  for (const form of forms.filter((form) => form.type.startsWith("("))) assert.equal(typedText(form), form.type);
});

test("the Keys table is the doc's, row for row", () => {
  const rows = docLines.filter((line) => /^\| [A-Z]/.test(line) && !line.startsWith("| Key |"))
    .map((line) => line.split("|").slice(1, -1).map((cell) => cell.trim()))
    .map(([key, keycap, pc, does]) => ({ key, keycap: keycap.replace(/`/g, ""), pc, does }));
  assert.equal(rows.length, 10);
  assert.deepEqual(KEYS, rows);
  const pcKey = new Map(FUNCTION_KEYS.map(([code, name]) => [name, code]));
  for (const row of KEYS) assert.equal(row.pc, pcKey.get(row.keycap) ?? "", `${row.key}'s PC key is the key map's`);
});

/* The key words the soft keyboard's text path sends for each piece typed. */
const wordsOf = (pieces) => {
  const words = [];
  const typist = new TextInput(null, new Latches(new Keyboard((event) => words.push(event.word))));
  pieces.forEach((piece) => typist.text(piece));
  return words;
};

test("Type it types each form in paced pieces whose keys are the text path's keys for the whole form", () => {
  for (const form of forms) {
    const text = typedText(form);
    const typed = [];
    const typing = new PacedTyping((piece) => typed.push(piece));
    typing.add(text);
    for (let at = 0n; typing.pending; at += SPACING) typing.status(at);
    assert.equal(typed.length, Math.ceil(text.length / PIECE), "one piece a status");
    assert.ok(typed.every((piece) => piece.length <= PIECE));
    assert.equal(typed.join(""), text);
    assert.deepEqual(wordsOf(typed), wordsOf([text]), text);
    for (const c of text) assert.ok(wordsOf([c]).length > 0, `no Space Cadet key types ${JSON.stringify(c)} in ${text}`);
  }
});

test("the page's typing keeps its texts in order, SPACING apart, and a user's key drops all of them", () => {
  const typed = [];
  const done = [];
  const typing = new PacedTyping((piece) => typed.push(piece));
  typing.add("(+ 1 2)", { typed: () => done.push("sum") });
  typing.status(10n);
  assert.deepEqual(done, ["sum"], "a text added to an empty queue goes at the next status");
  typing.add("(room)", { wait: 5n });
  typing.status(10n + SPACING - 1n);
  assert.deepEqual(typed, ["(+ 1 2)"], "never sooner than SPACING after the piece before");
  typing.status(10n + SPACING);
  assert.deepEqual(typed, ["(+ 1 2)"], "and not before its own wait from the status it reached the head");
  typing.status(10n + SPACING + 5n);
  assert.deepEqual(typed, ["(+ 1 2)", "(room)"]);
  const dropped = [];
  typing.add("x".repeat(PIECE * 2), { dropped: () => dropped.push("x") });
  typing.add("(hi)", { dropped: () => dropped.push("hi") });
  typing.status(10n + 2n * SPACING + 5n);
  typing.cancel();
  assert.equal(typing.pending, false);
  assert.deepEqual(dropped, ["x", "hi"]);
  typing.status(10n + 10n * SPACING);
  assert.equal(typed.length, 3);
});

test("the tour's show-offs are the demos table, which no other page module repeats", () => {
  const showOffs = TOUR.find((section) => section.title === "Show-offs").items;
  assert.deepEqual(showOffs.map((item) => item.title), DEMOS.map((demo) => demo.title));
  assert.deepEqual(showOffs.map((item) => item.steps[1]), DEMOS.map((demo) => ({ type: demo.form })),
    "each show-off types its demo's form, with no RETURN");
  for (const file of ["tour.ts", "help.ts", "main.ts"]) {
    const source = readFileSync(new URL(`../../web/${file}`, import.meta.url), "utf8");
    for (const demo of DEMOS) assert.ok(!source.includes(demo.form), `web/${file} does not repeat ${demo.form}`);
  }
});
