// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// The built page's code references (tools/name-web-code, docs/build.md
// Publishing): every script, style sheet, worker and core module that
// index.html, licenses.html, main.js and worker.js name is a file in the
// tree under a name carrying the SHA-256 of its content, so one
// index.html loads one matching set, and no code file is left under its
// unhashed name for a stale page to load.

import assert from "node:assert/strict";
import { createHash } from "node:crypto";
import { existsSync, readFileSync } from "node:fs";
import { basename, join } from "node:path";
import { test } from "node:test";
import { codeFile, hashedName } from "./code-names.mjs";

const dir = process.env.WEB_BUILD ?? "build/web";
const read = (path) => readFileSync(path, "utf8");

/* The code files a page or bundle names: script and style sheet links, and new URL(...) literals. */
const references = (text) => [
  ...[...text.matchAll(/<script[^>]*\ssrc="([^"]+)"/g)].map((m) => m[1]),
  ...[...text.matchAll(/<link[^>]*\shref="([^"]+)"/g)].map((m) => m[1]),
  ...[...text.matchAll(/new URL\("([^"]+)",\s*import\.meta\.url\)/g)].map((m) => m[1]),
];

/* Asserts name is unhashed's hashed form, is in the tree, and carries its content's hash. */
function assertHashed(name, unhashed) {
  const match = hashedName(unhashed).exec(name);
  assert.ok(match, `${name} is not ${unhashed} under a hashed name`);
  assert.ok(existsSync(join(dir, name)), `${name} is not in ${dir}`);
  const digest = createHash("sha256").update(readFileSync(join(dir, name))).digest("hex");
  assert.equal(match[1], digest.slice(0, 16), `${name}'s hash is not its content's`);
}

test("the built pages, page script and worker name only hashed code files that exist", () => {
  const expected = [
    ["index.html", join(dir, "index.html"), ["main.js", "style.css"]],
    ["licenses.html", join(dir, "licenses.html"), ["licenses.js", "style.css"]],
    ["main.js", codeFile(dir, "main.js"), ["worker.js"]],
    ["worker.js", codeFile(dir, "worker.js"), ["lm-core.wasm"]],
  ];
  for (const [file, path, names] of expected) {
    const found = references(read(path));
    assert.deepEqual(found.length, names.length, `${file} names ${found.join(", ")}`);
    found.forEach((name, i) => assertHashed(name, names[i]));
  }
});

test("the built tree holds each code file once, under its hashed name only", () => {
  for (const name of ["main.js", "licenses.js", "worker.js", "style.css", "lm-core.wasm"]) {
    assert.equal(existsSync(join(dir, name)), false, `${name} is in ${dir} unhashed`);
    assertHashed(basename(codeFile(dir, name)), name);
  }
});
