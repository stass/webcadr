// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// Doom under Demos (web/doom.ts): the build's files.json (tools/gen-doom-index)
// and the page's reading of it, the checked fetch of the files, and the
// Demos panel's hidden entry for System 100 only.

import { test } from "node:test";
import assert from "node:assert/strict";
import { execFileSync, spawnSync } from "node:child_process";
import { createHash } from "node:crypto";
import { mkdtempSync, rmSync, writeFileSync } from "node:fs";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { DOOM, DOOM_INDEX, DoomError, doomAssets, fetchDoom, findDoom } from "../../web/doom.ts";
import { renderDemos } from "../../web/help.ts";

const RUBY = process.env.RUBY ?? "ruby";
const BASE = "https://example.test/page/";
const sha = (bytes) => createHash("sha256").update(bytes).digest("hex");
const enc = (text) => new TextEncoder().encode(text);
/* A QFASL file's bytes: the QFASL check (143150 and 71660 octal, low byte first), then bytes no text decoder keeps. */
const QFASL = new Uint8Array([0x68, 0xc6, 0xb0, 0x73, 0x00, 0xff, 0x0d, 0x0a, 0x80, 0xc3]);
/* A bundle's kinds of file, in gen-doom-index's order: doom.lisp first, then by name. */
const FILES = new Map([["doom.lisp", enc("(load 1)\n")], ["e1m1.map", enc("; map\n")], ["e1m1.spr", enc("; spr\n")],
  ["front.pic", enc("; pic\n")], ["front.qfasl", QFASL], ["render.lisp", enc("(defun f ())\n")], ["render.qfasl", QFASL]]);
const INDEX = { files: [...FILES].map(([name, bytes]) => ({ name, size: bytes.byteLength, sha256: sha(bytes) })) };

/* A host whose fetch serves files under assets/doom/ and records each URL, checking the page fetches same-origin past the HTTP cache. */
function host(served) {
  const urls = [];
  return {
    urls, base: BASE,
    fetch: async (url, init) => {
      urls.push(url);
      assert.deepEqual(init, { mode: "same-origin", cache: "no-store" });
      const body = served.get(url.slice(BASE.length));
      return body === undefined ? new Response("", { status: 404, statusText: "Not Found" }) : new Response(body);
    },
  };
}
const servedTree = (index = INDEX, files = FILES) => new Map([[DOOM_INDEX, JSON.stringify(index)],
  ...[...files].map(([name, bytes]) => [`assets/doom/${name}`, bytes])]);

test("files.json's files become assets served under assets/doom/, the program GPL-2.0-only and Freedoom's data BSD-3-Clause, a QFASL with no .lisp beside it included", () => {
  const assets = doomAssets(INDEX);
  assert.deepEqual(assets.map((asset) => [asset.file, asset.path, asset.license]), [
    ["doom.lisp", "assets/doom/doom.lisp", "GPL-2.0-only"],
    ["e1m1.map", "assets/doom/e1m1.map", "BSD-3-Clause"],
    ["e1m1.spr", "assets/doom/e1m1.spr", "BSD-3-Clause"],
    ["front.pic", "assets/doom/front.pic", "BSD-3-Clause"],
    ["front.qfasl", "assets/doom/front.qfasl", "BSD-3-Clause"],
    ["render.lisp", "assets/doom/render.lisp", "GPL-2.0-only"],
    ["render.qfasl", "assets/doom/render.qfasl", "GPL-2.0-only"]]);
  assert.equal(assets[0].source, "https://github.com/stass/cadr-doom");
  assert.equal(assets[1].licenseText, "assets/doom/NOTICE");
  assert.match(assets[5].notice, /the program's source/);
  assert.match(assets[6].notice, /compiled by the CADR's compiler from the \.lisp file of the same name/);
  assert.equal(assets[6].licenseText, "assets/doom/COPYING");
});

test("a files.json the page cannot trust is refused: paths, sizes, digests, duplicates, no doom.lisp, a program QFASL without its source", () => {
  const good = INDEX.files[0];
  const refused = (files) => assert.throws(() => doomAssets({ files }), DoomError, JSON.stringify(files));
  refused([{ ...good, name: "../doom.lisp" }]);
  refused([{ ...good, name: "https://evil.test/doom.lisp" }]);
  refused([{ ...good, name: "DOOM.LISP" }]);
  refused([good, { ...good, name: "x.exe" }]);
  refused([{ ...good, size: 16 * 1024 * 1024 + 1 }]);
  refused([{ ...good, size: -1 }]);
  refused([{ ...good, size: "9" }]);
  refused([{ ...good, sha256: "00" }]);
  refused([good, good]);
  refused([good, { ...good, name: "render.qfasl" }]);
  refused([INDEX.files[1]]);
  refused([]);
  assert.throws(() => doomAssets(null));
  assert.throws(() => doomAssets({ files: Array.from({ length: 65 }, (_, i) => ({ ...good, name: `f${i}.lisp` })) }));
});

test("a build without Doom answers 404 for files.json and the page finds no Doom; any other failure is an error", async () => {
  assert.equal(await findDoom(host(new Map())), null);
  assert.equal((await findDoom(host(servedTree()))).length, FILES.size);
  await assert.rejects(findDoom(host(new Map([[DOOM_INDEX, "not json"]]))), /not JSON/);
  await assert.rejects(findDoom({ base: BASE, fetch: async () => new Response("", { status: 500 }) }), /500/);
  await assert.rejects(findDoom({ base: BASE, fetch: async () => { throw new TypeError("offline"); } }), /fetch failed/);
});

test("Run's fetch checks every file against files.json, in order, telling each before it is fetched", async () => {
  const h = host(servedTree());
  const told = [];
  const files = await fetchDoom(doomAssets(INDEX), h, (file, done) => told.push([file, done]));
  assert.deepEqual(files, [...FILES].map(([name, bytes]) => ({ name, bytes })), "each file's bytes as served, the QFASL's too");
  assert.deepEqual(told, [...FILES.keys()].map((name, i) => [name, i]));
  assert.deepEqual(h.urls, [...FILES.keys()].map((name) => `${BASE}assets/doom/${name}`));
  const damaged = new Map(FILES).set("e1m1.map", enc("; MAP\n"));
  await assert.rejects(fetchDoom(doomAssets(INDEX), host(servedTree(INDEX, damaged)), () => {}), /e1m1\.map: its SHA-256/);
  const short = new Map(FILES).set("e1m1.map", enc("; m\n"));
  await assert.rejects(fetchDoom(doomAssets(INDEX), host(servedTree(INDEX, short)), () => {}), /e1m1\.map: 4 bytes, not the list's 6/);
});

/* Just enough of a document for renderDemos: elements that hold text, children, a dataset and the attributes it sets. */
const fakeDocument = {
  createElement: (tag) => ({
    tag, children: [], dataset: {}, hidden: false, textContent: "",
    append(...nodes) { this.children.push(...nodes); },
    replaceChildren(...nodes) { this.children = nodes; },
  }),
};
const walk = (node) => typeof node === "object" ? [node, ...node.children.flatMap(walk)] : [];

test("Demos holds Doom for System 100 only, hidden until the page finds the build has it, and its Run hands over DOOM", () => {
  const body = fakeDocument.createElement("div");
  const ran = [];
  const buttons = renderDemos(fakeDocument, body, ["100", "304"], (demo) => ran.push(demo), () => {}, [DOOM]);
  const optional = (world) => walk(body.children.find((block) => block.dataset.world === world))
    .filter((node) => node.dataset.optional !== undefined);
  assert.equal(optional("304").length, 0);
  const [entry] = optional("100");
  assert.equal(entry.hidden, true);
  assert.equal(entry.dataset.optional, DOOM.title);
  const run = walk(entry).find((node) => node.tag === "button");
  assert.ok(buttons.includes(run) && run.disabled, "a Run the page enables while the machine runs");
  run.onclick();
  assert.deepEqual(ran, [DOOM]);
});

test("tools/gen-doom-index lists the guest's files of a bundle, doom.lisp first, and refuses one without it", () => {
  const dir = mkdtempSync(join(tmpdir(), "doom-index-"));
  try {
    for (const [name, bytes] of [...FILES].reverse()) writeFileSync(join(dir, name), bytes);
    writeFileSync(join(dir, "NOTICE"), "notice\n");
    const index = JSON.parse(execFileSync(RUBY, ["tools/gen-doom-index", dir], { encoding: "utf8" }));
    assert.deepEqual(index, INDEX);
    rmSync(join(dir, "doom.lisp"));
    const refused = spawnSync(RUBY, ["tools/gen-doom-index", dir], { encoding: "utf8" });
    assert.notEqual(refused.status, 0);
    assert.match(refused.stderr, /no doom\.lisp/);
  } finally {
    rmSync(dir, { recursive: true, force: true });
  }
});
