// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// Doom under Demos (web/doom.ts) in a build made with LM_DOOM: Run fetches,
// checks and uploads the files, types the LOAD, and the game's title
// screen, a dithered picture between black bands, covers the screen.
// Skipped for a build without Doom. DOOM_SCREENSHOT names a PNG to save
// the screen to once the title shows.

import assert from "node:assert/strict";
import { existsSync } from "node:fs";
import { join } from "node:path";
import { test } from "node:test";
import { BROWSERS, hook, openPage, serve, skipReason, WEB_BUILD, whenRunning, waitFor } from "./harness.mjs";

const noDoom = existsSync(join(WEB_BUILD, "assets/doom/files.json")) ? false : "the build has no Doom (make web-release LM_DOOM=DIR)";

/*
 * The share of the screen's pixels that are black, as the user sees them:
 * the Listener's is small, the title screen's most of it (0.85). The browser
 * decodes a screenshot of the screen, whatever draws it.
 */
const blackShare = async (page) => page.evaluate(async (png) => {
  const image = new Image();
  image.src = `data:image/png;base64,${png}`;
  await image.decode();
  const copy = Object.assign(document.createElement("canvas"), { width: image.width, height: image.height });
  const context = copy.getContext("2d");
  context.drawImage(image, 0, 0);
  const { data } = context.getImageData(0, 0, copy.width, copy.height);
  let black = 0;
  for (let i = 0; i < data.length; i += 4) if (data[i] < 64) black += 1;
  return black / (data.length / 4);
}, (await page.locator("#screen").screenshot()).toString("base64"));

for (const name of BROWSERS) {
  test(`${name}: Doom's Run loads the game, whose title screen covers the screen`,
    { skip: skipReason(name) || noDoom, timeout: 3_600_000 }, async (t) => {
      const server = await serve();
      t.after(() => server.close());
      const session = await openPage(name, server.origin, {}, { autoLogin: true, fragment: "#demos" });
      t.after(() => session.close());
      const { page } = session;
      const entry = page.locator('#demos-body [data-world="100"] li[data-optional]');
      await entry.waitFor({ state: "visible" });
      await whenRunning(page);
      assert.ok(await blackShare(page) < 0.5, "the Listener is mostly white");
      const started = Date.now();
      await entry.getByRole("button", { name: "Run", exact: true }).click();
      await waitFor("the files uploaded and the LOAD typed", async () =>
        (await hook(page, "status")).notices.some((text) => text.startsWith("Doom: loading")) || undefined, { timeout: 120_000 });
      await waitFor("the title screen", async () => await blackShare(page) > 0.6 || undefined, { timeout: 3_000_000, interval: 1_000 });
      const seconds = Math.round((Date.now() - started) / 1000);
      t.diagnostic(`Doom's title showed ${seconds} s after Run`);
      if (process.env.DOOM_SCREENSHOT) await page.locator("#screen").screenshot({ path: process.env.DOOM_SCREENSHOT });
      const after = await hook(page, "status");
      assert.equal(after.failure, null);
      assert.ok(!after.notices.some((text) => text.startsWith("Doom was not run")), after.notices.join("; "));
      assert.deepEqual(session.errors, []);
      assert.deepEqual(session.offsite, [], "no request left 127.0.0.1");
    });
}
