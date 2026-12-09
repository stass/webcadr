// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// A shared link (web/share.ts) in each browser: the page opened with
// #run=CODE&system=100 takes the fragment off its address, starts System
// 100 in a session that saves nothing and shows the code, as text, with
// Run enabled once the machine runs. Run types the code after the page's
// login. The code prints (+ 1 2) into a file under /download/
// (docs/things-to-try.md item 26 writes one the same way), so the value
// the machine computed comes back as the download's bytes rather than as
// pixels, which the tests compare only against reference screens.

import assert from "node:assert/strict";
import { readFile } from "node:fs/promises";
import { test } from "node:test";
import { BROWSERS, hook, openPage, serve, skipReason, whenRunning, waitFor } from "./harness.mjs";

const CODE = "(with-open-file (s \"OZ: //download//three.text\" ':direction ':output) (print (+ 1 2) s))";

for (const name of BROWSERS) {
  test(`${name}: a shared link shows its code, and Run computes (+ 1 2) in a session that saves nothing`,
    { skip: skipReason(name), timeout: 1_800_000 }, async (t) => {
      const server = await serve();
      t.after(() => server.close());
      const session = await openPage(name, server.origin, {},
        { autoLogin: true, fragment: `#run=${encodeURIComponent(CODE)}&system=100` });
      t.after(() => session.close());
      const { page } = session;
      await page.waitForSelector("#shared[open]");
      assert.equal(await page.textContent("#shared-code"), CODE);
      assert.equal(new URL(page.url()).hash, "", "the fragment is off the address");
      await whenRunning(page);
      const status = await hook(page, "status");
      assert.match(status.storage, /this shared link's session leaves your saved session as it was/);
      await page.click("#shared-run");
      const question = await page.waitForSelector("#download-question[open]", { timeout: 600_000 });
      assert.match(await page.textContent("#download-text"), /^Save three\.text \(\d+ bytes\) from the guest\?$/);
      const [download] = await Promise.all([page.waitForEvent("download"),
        page.click('#download-question button[value="save"]')]);
      assert.equal((await readFile(await download.path(), "latin1")).trim(), "3");
      assert.equal(await question.evaluate((dialog) => dialog.open), false);
      const after = await hook(page, "status");
      assert.equal(after.failure, null);
      assert.ok(after.notices.some((text) => text.startsWith("logged in as LISPM")), after.notices.join("; "));
      assert.deepEqual(session.errors, []);
      assert.deepEqual(session.offsite, [], "no request left 127.0.0.1");
    });
}
