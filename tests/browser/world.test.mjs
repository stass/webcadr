// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// The World picker (docs/worlds.md 3.6; web/worlds.ts): the page starts
// System 100 and fetches nothing of System 304's until System 304 is
// picked; picking it starts System 304's release disk from its shipped
// Listener checkpoint, whose screen, the boot banner, is the first one
// shown, with System 304's pack served and System 304's own tour and
// Demos shown; and the choice is kept, so a reload starts System 304
// again.

import assert from "node:assert/strict";
import { existsSync } from "node:fs";
import { readFile } from "node:fs/promises";
import { join, resolve } from "node:path";
import { test } from "node:test";
import { BROWSERS, hook, openPage, serve, skipReason, waitFor, WEB_BUILD, whenRunning } from "./harness.mjs";

const PIN_304 = JSON.parse(await readFile(resolve(import.meta.dirname, "../../web/listener-checkpoint-304.json"), "utf8"));
const FILES_304 = ["assets/disk-sys-304-0.img.gz", `assets/${PIN_304.file}`, "assets/sys-304-0.lmpk"];
const missing304 = FILES_304.filter((file) => !existsSync(join(WEB_BUILD, file)));

/* Waits until the page's machine runs on world's disk; answers the hook's status then. */
const runningOn = (page, world) => waitFor(`the machine to run System ${world}`, async () => {
  const status = await hook(page, "status");
  if (status.phase === "failed") throw new Error(`the page failed: ${status.failure}`);
  return status.phase === "running" && status.frames > 0 && status.world === world ? status : undefined;
}, { timeout: 120_000 });

for (const name of BROWSERS) {
  test(`${name}: the World picker starts System 304 from its checkpoint, and the choice is kept`,
    { skip: skipReason(name) ?? (missing304.length > 0 ? `no ${missing304.join(", ")}: run make web-release` : undefined),
      timeout: 300_000 }, async (t) => {
      const server = await serve();
      t.after(() => server.close());
      const session = await openPage(name, server.origin);
      t.after(() => session.close());
      const { page } = session;
      const fetched304 = [];
      page.on("request", (request) => { if (/sys-304-0/.test(request.url())) fetched304.push(request.url()); });

      const first = await whenRunning(page);
      assert.equal(first.world, "100");
      assert.deepEqual(await page.$$eval("#world option", (options) => options.map((o) => [o.value, o.textContent])),
        [["100", "System 100.0"], ["304", "System 304.0"]]);
      assert.equal(await page.inputValue("#world"), "100");
      assert.deepEqual(fetched304, [], "nothing of System 304's is fetched while System 100 runs");

      await page.selectOption("#world", "304");
      const started = await runningOn(page, "304");
      const notices = started.notices.join("; ");
      assert.ok(started.notices.some((text) => /starts from the shipped Listener checkpoint/.test(text)), notices);
      assert.ok(started.notices.includes("the file server is ready: it serves the System 304.0 sources under /sys/ and /ams/site/"),
        notices);
      /* The checkpoint's screen holds System 304's banner alone; nothing has been typed. */
      await waitFor("System 304's Listener screen", async () =>
        (await hook(page, "screenDigest")) === PIN_304.screen_sha256 ? true : undefined, { timeout: 30_000 });
      assert.deepEqual(await page.evaluate(() => ["help-body", "help-elsewhere", "demos-link"]
        .map((id) => document.getElementById(id).hidden)), [false, true, false], "System 304 has a tour");
      assert.deepEqual(await page.$$eval("#help-body [data-world], #demos-body [data-world]",
        (blocks) => blocks.filter((block) => !block.hidden).map((block) => block.dataset.world)), ["304", "304"],
        "Help and Demos show System 304's own items");

      assert.equal(await page.evaluate(() => localStorage.getItem("webcadr.world")), "304");
      await page.reload();
      await runningOn(page, "304");
      assert.equal(await page.inputValue("#world"), "304");
      assert.deepEqual(session.errors, []);
      assert.deepEqual(session.offsite, [], "no request left 127.0.0.1");
    });
}
