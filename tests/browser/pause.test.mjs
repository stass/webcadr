// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// Pause and a reload (web/autosuspend.ts, web/page.ts): a key typed into
// the screen makes the machine worth keeping, so closing it would ask;
// the Pause button saves the session as a host checkpoint and holds the
// machine, reading Continue, its run light amber; the tab then reloads
// with no question, and the next load resumes the paused session rather
// than the shipped Listener checkpoint. The machine is held while paused,
// so its run counters do not move.

import assert from "node:assert/strict";
import { test } from "node:test";
import { BROWSERS, hook, openPage, serve, skipReason, whenRunning, waitFor } from "./harness.mjs";

for (const name of BROWSERS) {
  test(`${name}: Pause saves and holds the machine, and a reload resumes the paused session`,
    { skip: skipReason(name), timeout: 300_000 }, async (t) => {
      const server = await serve();
      t.after(() => server.close());
      const session = await openPage(name, server.origin);
      t.after(() => session.close());
      const { page } = session;
      const started = await whenRunning(page);
      assert.ok(started.notices.some((text) => /starts from the shipped Listener checkpoint/.test(text)), started.notices.join("; "));
      await waitFor("the disk's changes to be saved", async () =>
        /saved in this browser/.test((await hook(page, "status")).storage) ? true : undefined);

      /* A Space typed into the Listener, which only echoes it. */
      await page.focus("#screen");
      await page.keyboard.press("Space");
      await page.click("#pause");
      await waitFor("Pause to read Continue", async () =>
        (await page.textContent("#pause")) === "Continue" ? true : undefined, { timeout: 120_000 });
      assert.equal(await page.getAttribute("#run-light", "class"), "paused");
      const held = (await hook(page, "status")).run;
      await page.waitForTimeout(1500);
      assert.equal((await hook(page, "status")).run?.steps, held?.steps, "a paused machine runs no steps");

      /* A dialog would be the question on closing, which a paused machine is not asked. */
      const dialogs = [];
      page.on("dialog", (dialog) => {
        dialogs.push(dialog.type());
        return dialog.dismiss();
      });
      await page.reload();
      const resumed = await whenRunning(page);
      assert.deepEqual(dialogs, []);
      assert.ok(resumed.notices.some((text) => /resumes your saved session/.test(text)), resumed.notices.join("; "));
      assert.match(resumed.statusLine, /resumed your saved session/);
      assert.equal(await page.textContent("#pause"), "Pause");
      assert.deepEqual(session.errors, []);
      assert.deepEqual(session.offsite, [], "no request left 127.0.0.1");
    });
}
