// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// Absolute pointer tracking on the page (web/pointer.ts): the browser's
// own mouse moves to the screen's corners, and the guest's arrow, read
// from the status the worker posts (the last current reading of
// lm_mouse_observe), follows it there. While the pointer circles the
// screen the test reports the frames the page drew a second, as a
// diagnostic, not an assertion: headless timing says little about a
// user's machine.

import assert from "node:assert/strict";
import { test } from "node:test";
import { BROWSERS, hook, openPage, serve, skipReason, waitFor, whenRunning } from "./harness.mjs";

const near = (arrow, x, y) => arrow !== null && Math.abs(arrow.x - x) <= 1 && Math.abs(arrow.y - y) <= 1;

for (const name of BROWSERS) {
  test(`${name}: the guest's arrow follows the pointer to the screen's corners`,
    { skip: skipReason(name), timeout: 300_000 }, async (t) => {
      const server = await serve();
      t.after(() => server.close());
      const session = await openPage(name, server.origin);
      t.after(() => session.close());
      const { page } = session;
      await whenRunning(page);
      await page.setViewportSize({ width: 1800, height: 1100 });
      const box = await page.locator("#screen").boundingBox();
      const per = box.width / 768;
      const arrow = async () => (await hook(page, "status")).run?.arrow ?? null;

      /*
       * Into the screen's middle, then to the top-left pixel (1, 1), then past the sheet's bottom (the who-line's rows
       * clamp to row 938), then back inside. A move's last step can miss the canvas at a corner or edge; the screen's
       * pointerleave then brings the arrow the rest of the way, but it fires only for a pointer that was inside the
       * screen, so each corner is approached from inside. Firefox and WebKit place a pointer at whole CSS pixels, and
       * Firefox hit-tests (1.5, 1.5)'s whole-pixel place as the canvas's parent, past the screen's rounded corner
       * (border-radius); Chromium was seen to hit-test the canvas's right column as its parent.
       */
      for (const [x, y, to] of [[400.5, 300.5, [400, 300]], [1.5, 1.5, [1, 1]], [767.5, 962, [767, 938]],
        [200.5, 500.5, [200, 500]]]) {
        const started = Date.now();
        await page.mouse.move(box.x + x * per, box.y + y * per, { steps: 4 });
        /* waitFor ends on any value but undefined: the probe answers the arrow once near, so a null arrow times out. */
        let seen = null;
        const at = await waitFor(`the arrow at ${to}`, async () => {
          seen = await arrow();
          return near(seen, ...to) ? seen : undefined;
        }, { timeout: 30_000, interval: 50 }).catch((error) => assert.fail(`${error.message}; last at ${JSON.stringify(seen)}`));
        t.diagnostic(`arrow at ${JSON.stringify(at)} for ${to}, ${Date.now() - started} ms after the move (status every 500 ms)`);
      }

      /* The page's drawn frame rate while the pointer circles the screen's middle for two seconds. */
      const before = (await hook(page, "status")).frames;
      const start = Date.now();
      for (let step = 0; Date.now() - start < 2000; step++) {
        const angle = step / 10;
        await page.mouse.move(box.x + box.width / 2 + Math.cos(angle) * 200, box.y + box.height / 2 + Math.sin(angle) * 200);
        await page.waitForTimeout(8);
      }
      const frames = (await hook(page, "status")).frames - before;
      t.diagnostic(`${frames} frames in ${Date.now() - start} ms while the pointer moved`);

      const status = await hook(page, "status");
      assert.equal(status.failure, null);
      assert.deepEqual(session.errors, []);
    });
}
