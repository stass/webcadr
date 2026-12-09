// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// Shared-code links (web/share.ts): the link's encoding round trip, the
// fragment's reading and refusals, the characters a code may hold, and
// which codes are typed and which are loaded from shared.lisp.

import assert from "node:assert/strict";
import { test } from "node:test";
import { CADET_TYPING } from "../../web/cadet-keys.ts";
import { CODE_MAX, codeProblem, LOAD_FORM, readFragment, SHARED_FILE, sharedRun, shareLink, singleListForm,
  TYPED_MAX } from "../../web/share.ts";

const BASE = "https://example.test/webcadr/";
const fragmentOf = (link) => link.slice(link.indexOf("#"));

test("a link's code and system come back from its fragment exactly, every typable character included", () => {
  const every = [...CADET_TYPING.keys()].join("");
  for (const code of ["(+ 1 2)", every, "(defun f (x)\n\t(* x x))\n(print (f 3))", "(format t \"100% & #run=x\")"]) {
    for (const system of ["100", "304"]) {
      const link = shareLink(BASE, code, system);
      assert.ok(link.startsWith(`${BASE}#run=`));
      const read = readFragment(fragmentOf(link));
      assert.equal(read.kind, "run", link);
      assert.deepEqual([read.code, read.system], [code, system]);
    }
  }
  assert.equal(shareLink(BASE, "(+ 1 2)", "100"), `${BASE}#run=(%2B%201%202)&system=100`, "a short form stays readable");
});

test("a fragment typed by hand reads as written: + is itself, and the system may be left out", () => {
  const read = readFragment("#run=(+%201%202)");
  assert.deepEqual([read.kind, read.code, read.system, read.run], ["run", "(+ 1 2)", null, { kind: "type", text: "(+ 1 2)" }]);
  assert.equal(readFragment("run=(+ 1 2)&system=304&other=1").system, "304", "without its #, and other parts ignored");
  assert.equal(readFragment("#run=(print%201)%0D%0A(print%202)%0D").code, "(print 1)\n(print 2)\n", "CR LF and CR are LF");
});

test("a fragment without a run part is no shared link", () => {
  for (const hash of ["", "#", "#help", "#inside", "#system=100", "#runner=(+ 1 2)"])
    assert.deepEqual(readFragment(hash), { kind: "none" }, hash);
});

test("a malformed, doubled, empty, overlong or unknown-system link is refused, showing its code where it was read", () => {
  const refused = (hash, reason, code = null) => {
    const read = readFragment(hash);
    assert.equal(read.kind, "refused", hash.slice(0, 40));
    assert.match(read.reason, reason);
    assert.equal(read.code, code);
  };
  refused("#run=(print%20%E0%A4%A)", /not well-formed/);
  refused("#run=%", /not well-formed/);
  refused("#run=(a)&run=(b)", /more than one code/);
  refused("#run=(a)&system=100&system=304", /more than one system/);
  refused("#run=", /no code/, "");
  refused("#run=%20%0A", /no code/, " \n");
  refused("#run=(a)&system=%E0", /system is not well-formed/, "(a)");
  refused("#run=(a)&system=303", /system this page does not have \("303"\)/, "(a)");
  refused(`#run=${"x".repeat(CODE_MAX + 1)}`, /longer than 65,536 characters/);
  refused(`#run=${"%41".repeat(CODE_MAX + 22)}`, /too long/);
  assert.equal(readFragment(`#run=${"%41".repeat(CODE_MAX)}&system=304`).kind, "run", "the longest code, every character escaped");
});

test("a code holding characters no Space Cadet key types is refused, naming them once each", () => {
  assert.equal(codeProblem("(print \"caf\u00e9\")\t\n"), "the code holds characters the Lisp Machine's keyboard cannot type: " +
    "\u00e9 (U+00E9)");
  assert.match(codeProblem("(a)\r\u0007\u00e9\u00e9 \u201c"), /: U\+000D, U\+0007, \u00e9 \(U\+00E9\), \u201c \(U\+201C\)$/);
  const many = Array.from({ length: 15 }, (_, i) => String.fromCodePoint(0x3b1 + i)).join("");
  assert.match(codeProblem(many), /\u03bc \(U\+03BC\), and 3 more$/);
  assert.equal(codeProblem("(+ 1 2)"), null);
  for (const char of [...CADET_TYPING.keys(), " ", "\t", "\n"]) assert.equal(codeProblem(`a${char}`), null, char);
  const read = readFragment("#run=(print%20%22%E2%80%9Chi%E2%80%9D%22)");
  assert.equal(read.kind, "refused");
  assert.match(read.reason, /\u201c \(U\+201C\), \u201d \(U\+201D\)$/);
  assert.equal(read.code, "(print \"\u201chi\u201d\")");
});

test("one list form on one line is told from anything else, strings followed and other syntax left to the loader", () => {
  for (const text of ["(+ 1 2)", "(a (b) \"c)\" (d))", "(f \"OZ: //upload//x\" 'y `(z ,w))", "(a \"/\"\")"])
    assert.equal(singleListForm(text), true, text);
  for (const text of ["", "x", "'(a)", "(a) (b)", "(a))", "(a", "(a \"b)", "(a ; c\n)", "(a |b|)", "(a #/x)",
    "(a b//c)", "(a \\b)", "(a \"b/\")", "(a\n b)", "(a\tb)", "(a \"b\\c\")", "(a \"b\nc\")"])
    assert.equal(singleListForm(text), false, text);
});

test("a short single form is typed; anything longer or not one form is loaded from shared.lisp", () => {
  assert.deepEqual(sharedRun("  (+ 1 2)\n"), { kind: "type", text: "(+ 1 2)" });
  const longest = `(list ${"1 ".repeat((TYPED_MAX - 7) / 2)})`.replace(" )", ")");
  assert.equal(longest.length <= TYPED_MAX, true);
  assert.equal(sharedRun(longest).kind, "type");
  for (const code of [`(list ${"1 ".repeat(TYPED_MAX / 2)})`, "(print 1) (print 2)", "foo", "(a ; why\n)", "(defun f ()\n  1)"]) {
    const run = sharedRun(code);
    assert.equal(run.kind, "load", code.slice(0, 20));
    assert.deepEqual([run.name, run.text], [SHARED_FILE, LOAD_FORM]);
    assert.equal(new TextDecoder().decode(run.bytes), `${code.trim()}\n`);
  }
  assert.equal(LOAD_FORM, "(load \"OZ: //upload//shared.lisp\")");
});
