// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// The shipped Listener checkpoint as a user first meets it (design.md
// 11.2): it was taken after `(si:setup-cpt)`, so its TV mode has bit 2
// set and the page's first frame is black on white (device contract 8.3),
// and bit 3 set, so the microcode reads the mouse at every frame of the
// idle Listener (device contract 7.3) and a click reaches the window
// system with nothing typed. The click is the reference's pointer
// session's (tests/fixtures/100/pointer-session.events): the right button
// pressed and released twice, which brings up the System menu
// (profiles/100/evidence/E12.md). The menu is seen as a change to many
// bands of the screen above the who-line; the blinking cursor changes one.

import assert from "node:assert/strict";
import { test } from "node:test";
import { BROWSERS, hook, openPage, serve, skipReason, whenRunning, waitFor } from "./harness.mjs";

const WHO_LINE_TOP = 938;
const BAND = 14;
/* The secondary button as PointerEvent.buttons, which the page sends as the right button. */
const RIGHT = 2;

/* SHA-256 of each band of BAND rows above the who-line, in one call into the page. */
const bands = (page) => page.evaluate(([band, bottom]) => Promise.all(
  Array.from({ length: bottom / band }, (_, i) => window.webcadrTestHook.rowsDigest(i * band, (i + 1) * band))),
[BAND, WHO_LINE_TOP]);

/*
 * The wall-clock milliseconds between button transitions. The page's
 * guest time keeps up with the host clock (web/machine.ts), so each
 * transition falls a few 60 Hz frames after the one before, and the four
 * together inside the guest's double-click time.
 */
const TRANSITION_MS = 40;

for (const name of BROWSERS) {
  test(`${name}: the shipped checkpoint starts black on white, and a double right click brings up the System menu with nothing typed`,
    { skip: skipReason(name), timeout: 300_000 }, async (t) => {
      const server = await serve();
      t.after(() => server.close());
      const session = await openPage(name, server.origin);
      t.after(() => session.close());
      const { page } = session;
      const started = await whenRunning(page);
      assert.ok(started.notices.some((text) => /starts from the shipped Listener checkpoint/.test(text)), started.notices.join("; "));

      /* The canvas's pixels as the first frames painted them: an idle Listener is mostly background, which black on white makes white. */
      const { white, black } = await page.evaluate(() => {
        const canvas = document.getElementById("screen");
        const { data } = canvas.getContext("2d").getImageData(0, 0, canvas.width, canvas.height);
        let [white, black] = [0, 0];
        for (let i = 0; i < data.length; i += 4) {
          if (data[i] === 255 && data[i + 1] === 255 && data[i + 2] === 255) white++;
          else if (data[i] === 0 && data[i + 1] === 0 && data[i + 2] === 0) black++;
        }
        return { white, black };
      });
      assert.ok(white > 4 * black, `the first frame is black on white: ${white} white pixels, ${black} black`);

      const before = await bands(page);
      for (const buttons of [RIGHT, 0, RIGHT, 0]) {
        await hook(page, "mouse", 0, 0, buttons);
        await page.waitForTimeout(TRANSITION_MS);
      }
      const changed = await waitFor("the System menu", async () => {
        const now = await bands(page);
        const count = now.filter((digest, i) => digest !== before[i]).length;
        return count >= 6 ? count : undefined;
      }, { timeout: 120_000, interval: 200 });
      t.diagnostic(`${changed} of ${before.length} bands changed`);
      assert.equal((await hook(page, "status")).failure, null);
      assert.deepEqual(session.errors, []);
      assert.deepEqual(session.offsite, [], "no request left 127.0.0.1");
    });

  /*
   * The browser reports a fast double click's transitions at once; the
   * run loop holds them a switch spacing apart (web/machine.ts
   * SWITCH_SPACING_US), so the guest reads the presses and the menu
   * comes up (tests/web/click-core.test.mjs fails without the spacing).
   */
  test(`${name}: a double right click with no pause between its transitions brings up the System menu`,
    { skip: skipReason(name), timeout: 300_000 }, async (t) => {
      const server = await serve();
      t.after(() => server.close());
      const session = await openPage(name, server.origin);
      t.after(() => session.close());
      const { page } = session;
      await whenRunning(page);
      const box = await page.locator("#screen").boundingBox();
      await page.mouse.move(box.x + box.width / 2, box.y + box.height / 3);
      await page.waitForTimeout(500);
      const before = await bands(page);
      await page.mouse.dblclick(box.x + box.width / 2, box.y + box.height / 3, { button: "right" });
      const changed = await waitFor("the System menu", async () => {
        const now = await bands(page);
        const count = now.filter((digest, i) => digest !== before[i]).length;
        return count >= 6 ? count : undefined;
      }, { timeout: 120_000, interval: 200 });
      t.diagnostic(`${changed} of ${before.length} bands changed`);
      assert.equal((await hook(page, "status")).failure, null);
      assert.deepEqual(session.errors, []);
    });
}
