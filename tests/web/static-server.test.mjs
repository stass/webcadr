// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// The browser harness's static server (tests/browser/static-server.mjs)
// serves only regular files whose real path lies under the real path of
// its root: a symbolic link under the root that leads outside it, and a
// name that is not a regular file, are refused.

import assert from "node:assert/strict";
import { execFileSync } from "node:child_process";
import { mkdtemp, mkdir, rm, symlink, writeFile } from "node:fs/promises";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { after, before, test } from "node:test";
import { serve } from "../browser/static-server.mjs";

let scratch;
let server;

before(async () => {
  scratch = await mkdtemp(join(tmpdir(), "static-server-"));
  const root = join(scratch, "root");
  await mkdir(join(root, "dir"), { recursive: true });
  await writeFile(join(root, "inside.txt"), "inside");
  await writeFile(join(scratch, "secret.txt"), "secret");
  await symlink(join(scratch, "secret.txt"), join(root, "leak.txt"));
  await symlink(scratch, join(root, "up"));
  await symlink(join(root, "inside.txt"), join(root, "alias.txt"));
  execFileSync("mkfifo", [join(root, "pipe")]);
  server = await serve(root);
});

after(async () => {
  await server?.close();
  await rm(scratch, { recursive: true, force: true });
});

const get = async (path) => {
  const response = await fetch(`${server.origin}${path}`);
  return { status: response.status, text: await response.text() };
};

test("a regular file under the root is served", async () => {
  assert.deepEqual(await get("/inside.txt"), { status: 200, text: "inside" });
});

test("a link under the root to a file under the root is served", async () => {
  assert.deepEqual(await get("/alias.txt"), { status: 200, text: "inside" });
});

for (const path of ["/leak.txt", "/up/secret.txt"]) {
  test(`a link under the root that leads outside it is refused (${path})`, async () => {
    const { status, text } = await get(path);
    assert.equal(status, 404);
    assert.equal(text, "");
  });
}

for (const [path, what] of [["/dir", "a directory"], ["/pipe", "a FIFO, whose read would wait for a writer,"]]) {
  test(`${what} is not a regular file and is refused`, async () => {
    assert.equal((await get(path)).status, 404);
  });
}

test("a missing file is refused", async () => {
  assert.equal((await get("/missing.txt")).status, 404);
});
