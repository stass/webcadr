// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// An ordinary session and a reload (web/checkpoint.ts, web/block-store.ts
// WriteBehind): the page starts from the shipped Listener checkpoint with
// its automatic login on, as a visitor's does, the user types a form and
// Return, and the tab reloads, at once and again after the disk has been
// quiet for longer than QUIET_MS. Neither reload cold boots. The second
// resumes the saved session, because the machine is checkpointed before its
// first slice, when its disk holds the shipped checkpoint's blocks; the first,
// which may come before that checkpoint is stored, resumes it or starts
// again from the shipped checkpoint, never a saved disk without its session.

import assert from "node:assert/strict";
import { test } from "node:test";
import { BROWSERS, hook, openPage, serve, skipReason, whenRunning } from "./harness.mjs";


for (const name of BROWSERS) {
  test(`${name}: a session typed into and reloaded never cold boots`,
    { skip: skipReason(name), timeout: 300_000 }, async (t) => {
      const server = await serve();
      t.after(() => server.close());
      const session = await openPage(name, server.origin, {}, { autoLogin: true });
      t.after(() => session.close());
      const { page } = session;
      /* The question on closing a machine typed into: leaving answers it, as a user who reloads does. */
      page.on("dialog", (dialog) => dialog.accept());
      const started = await whenRunning(page);
      assert.ok(started.notices.some((text) => /starts from the shipped Listener checkpoint/.test(text)),
        started.notices.join("; "));

      const warm = async (what, starts) => {
        const status = await whenRunning(page);
        const notices = status.notices.join("; ");
        assert.ok(status.notices.some((text) => starts.test(text)), `${what}: ${notices}`);
        assert.ok(!status.notices.some((text) => /cold boots/.test(text)), `${what}: ${notices}`);
      };
      await page.focus("#screen");
      await page.keyboard.type("(+ 1 2)\n");
      await page.waitForTimeout(2000);
      await page.reload();
      await warm("the reload just after typing", /resumes your saved session|starts from the shipped Listener checkpoint/);

      /* Storing the start's checkpoint writes the shipped checkpoint's blocks, about 12 to 15 s in headless Chromium. */
      await page.waitForTimeout(40_000);
      await page.reload();
      await warm("the reload after a quiet disk", /resumes your saved session/);
      assert.deepEqual(session.errors, []);
      assert.deepEqual(session.offsite, [], "no request left 127.0.0.1");
      assert.equal((await hook(page, "status")).failure, null);
    });
}
