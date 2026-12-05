// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// S5.3's browser test (plan.md): a session typed and clicked through in a
// real browser, with nothing left down after focus loss. The input is
// the browser's own trusted events (Playwright's keyboard and mouse), so
// it goes through the page's key map and pointer handling, not the hook;
// the hook only reports what the page holds (its held keys and buttons,
// which the page clears in the same call that sends their release to the
// guest, web/input.ts). That typed keys reach the guest, and that a Shift
// released by focus loss is released in the guest, is
// tests/browser/g3.test.mjs's part.
// tests/web/input.test.mjs checks the same logic in Node through a fake
// DOM.

import assert from "node:assert/strict";
import { test } from "node:test";
import { BROWSERS, hook, openPage, serve, skipReason, startRelease } from "./harness.mjs";

for (const name of BROWSERS) {
  test(`${name}: a session is typed and clicked through, and nothing stays down after focus loss`,
    { skip: skipReason(name), timeout: 300_000 }, async (t) => {
      const server = await serve();
      t.after(() => server.close());
      const session = await openPage(name, server.origin);
      t.after(() => session.close());
      const { page } = session;
      await startRelease(page);
      /* The page holds the primary button pressed on the screen until it is released; the click focuses the screen. */
      const box = await page.locator("#screen").boundingBox();
      await page.mouse.move(box.x + box.width / 2, box.y + box.height / 2);
      await page.mouse.down();
      assert.equal(await hook(page, "heldSwitches"), 1, "the primary button is held");
      await page.mouse.up();
      assert.equal(await hook(page, "heldSwitches"), 0);
      assert.equal(await page.evaluate(() => document.activeElement?.id), "screen");

      /* Shift and a letter held, and a button held, then the screen loses focus: nothing stays down. */
      await page.keyboard.down("Shift");
      await page.keyboard.down("KeyA");
      assert.equal((await hook(page, "heldWords")).length, 2, "Shift and A are held");
      await page.mouse.down();
      assert.equal(await hook(page, "heldSwitches"), 1);
      await page.focus("#cold-boot");
      assert.deepEqual(await hook(page, "heldWords"), [], "no key is held after the screen loses focus");
      assert.equal(await hook(page, "heldSwitches"), 0, "no button is held after the screen loses focus");
      await page.mouse.up();
      await page.keyboard.up("KeyA");
      await page.keyboard.up("Shift");

      const status = await hook(page, "status");
      assert.equal(status.failure, null);
      assert.deepEqual(session.errors, []);
      assert.deepEqual(session.offsite, [], "no request left 127.0.0.1");
    });
}
