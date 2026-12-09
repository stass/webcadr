// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// The Help panel (web/help.ts) in Chromium: Help opens the tour, its Type
// it buttons are disabled until the machine runs, and Type it on (+ 1 2)
// closes the panel and types the form into the Listener, whose screen
// then shows what it never showed before the click. With SCREENSHOTS set
// to a directory, the open panel is saved there as help.png.

import assert from "node:assert/strict";
import { join } from "node:path";
import { test } from "node:test";
import { hook, openPage, serve, skipReason, whenRunning, waitFor } from "./harness.mjs";

/* The screen's rows above the who-line, whose clock and run state change by themselves. */
const WHO_LINE_TOP = 938;

test("chromium: Help's Type it types (+ 1 2) into the running Listener", { skip: skipReason("chromium"), timeout: 900_000 },
  async (t) => {
    const server = await serve();
    t.after(() => server.close());
    const session = await openPage("chromium", server.origin);
    t.after(() => session.close());
    const { page } = session;
    /* Help holds a block per world; the page shows the starting world's, System 100's. */
    const typeIt = page.locator("#help [data-world]:visible .typed", { has: page.locator("code", { hasText: /^\(\+ 1 2\)$/ }) }).locator("button");

    await page.click("#help-link");
    assert.equal(await page.locator("#help").isVisible(), true);
    assert.equal(await page.locator("#help [data-world]:visible li").count(), 29);
    assert.equal(await typeIt.isDisabled(), true, "disabled before the machine runs");
    await page.click("#help .close");
    await whenRunning(page);
    /*
     * The screens before the click, once three seconds show no more than
     * both phases of the cursor's blink, which the screen after must not match.
     */
    const before = await waitFor("the Listener's screen to settle", async () => {
      const seen = new Set();
      for (let i = 0; i < 30; i++) {
        seen.add(await hook(page, "rowsDigest", 0, WHO_LINE_TOP));
        await page.waitForTimeout(100);
      }
      return seen.size <= 2 ? seen : undefined;
    }, { timeout: 600_000, interval: 100 });

    await page.click("#help-link");
    assert.equal(await typeIt.isEnabled(), true, "enabled while the machine runs");
    if (process.env.SCREENSHOTS !== undefined) await page.screenshot({ path: join(process.env.SCREENSHOTS, "help.png") });
    await typeIt.click();
    assert.equal(await page.locator("#help").isVisible(), false, "the panel closes");
    assert.equal(await page.evaluate(() => document.activeElement?.id), "screen");
    await waitFor("the Listener to take (+ 1 2)", async () =>
      (!before.has(await hook(page, "rowsDigest", 0, WHO_LINE_TOP)) || undefined), { timeout: 120_000, interval: 100 });

    const status = await hook(page, "status");
    assert.equal(status.failure, null);
    assert.ok(!status.notices.includes("the page stopped typing: a key was typed first"));
    assert.deepEqual(session.errors, []);
    assert.deepEqual(session.offsite, [], "no request left 127.0.0.1");
  });
