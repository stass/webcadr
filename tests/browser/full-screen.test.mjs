// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// Full screen (web/main.ts showFullScreen, web/style.css "Full screen") on
// a 1920 by 1080 window that stands for the display. The Full screen
// command asks the browser for full screen; where a headless browser
// refuses it or leaves the document out of full screen, the test stands in
// for the browser: it makes document.fullscreenElement answer the root
// element and fires the fullscreenchange the browser would, so the page's
// side, everything from the event on, is tested in every browser, and the
// diagnostic says which path ran. Esc's exit is the browser's own and no
// page event can start it, so it is not tested here.
//
// In full screen the command bar, the who-line, the key clusters and the
// rail are hidden, the screen fills the window's height centred, the focus
// is on it, and a pointer lands on the guest pixel under it; leaving
// restores the screen's size and place to the pixel. With SCREENSHOTS set
// to a directory, a screenshot of the full-screen layout is kept there.

import assert from "node:assert/strict";
import { join } from "node:path";
import { test } from "node:test";
import { BROWSERS, hook, openPage, serve, skipReason, waitFor, whenRunning } from "./harness.mjs";

const near = (arrow, x, y) => arrow !== null && Math.abs(arrow.x - x) <= 1 && Math.abs(arrow.y - y) <= 1;

/* What leaving full screen must restore: the screen's box, whether the rail stands, and the bar and who-line shown. */
const layout = (page) => page.evaluate(() => {
  const { x, y, width, height } = document.getElementById("screen").getBoundingClientRect();
  return { x, y, width, height, rail: document.getElementById("console").hasAttribute("data-rail"),
    menu: document.getElementById("menu").getBoundingClientRect().height > 0,
    wholine: document.getElementById("wholine").getBoundingClientRect().height > 0 };
});

/* The browser's side of a change of full screen, where the headless browser does not do it: the state and the event. */
const standIn = (page, full) => page.evaluate((full) => {
  Object.defineProperty(document, "fullscreenElement", { configurable: true,
    get: () => (full ? document.documentElement : null) });
  document.dispatchEvent(new Event("fullscreenchange"));
}, full);

const marked = (page, full) => waitFor(`the console ${full ? "" : "un"}marked full screen`, async () =>
  (await page.locator("#console[data-full-screen]").count() === (full ? 1 : 0) ? true : undefined), { timeout: 10_000 });

for (const name of BROWSERS) {
  test(`${name}: full screen shows the screen alone at the display's height, the pointer lands on its guest pixel, and leaving restores the layout`,
    { skip: skipReason(name), timeout: 300_000 }, async (t) => {
      const server = await serve();
      t.after(() => server.close());
      const session = await openPage(name, server.origin, { viewport: { width: 1920, height: 1080 } });
      t.after(() => session.close());
      const { page } = session;
      await whenRunning(page);
      const before = await layout(page);
      /* The rail stands beside the screen at 1920 by 1080, so its return is tested too. */
      assert.ok(before.menu && before.wholine && before.rail && before.height < 1080, JSON.stringify(before));

      /* The command is shown only where the browser offers full screen. */
      const offered = await page.evaluate(() => document.fullscreenEnabled);
      assert.equal(await page.locator("#full-screen").isVisible(), offered);
      let real = false;
      if (offered) {
        await page.click("#full-screen");
        real = await waitFor("the browser's full screen", async () =>
          (await page.evaluate(() => document.fullscreenElement !== null) ? true : undefined), { timeout: 5_000 })
          .catch(() => false);
      }
      t.diagnostic(`${name}: ${real ? "the browser entered full screen" : "full screen stood in for (headless refused it)"}`);
      if (!real) await standIn(page, true);
      await marked(page, true);

      /* The screen alone: no bar, who-line, key clusters or rail; the exit control shown; the focus on the screen. */
      for (const id of ["menu", "wholine", "rail", "keys-shift", "keys-command", "badge"])
        assert.equal(await page.locator(`#${id}`).isVisible(), false, `#${id} hidden`);
      assert.equal(await page.locator("#console[data-rail]").count(), 0);
      assert.ok(await page.locator("#leave-full-screen").isVisible());
      assert.equal(await page.evaluate(() => document.activeElement?.id), "screen");

      /* As tall as the window, centred: Smooth, the default, shows the screen at the window's height. */
      const full = await waitFor("the screen fitted to the window", async () => {
        const shown = await page.evaluate(() => {
          const box = document.getElementById("screen").getBoundingClientRect();
          return { x: box.x, y: box.y, width: box.width, height: box.height, innerWidth, innerHeight };
        });
        return Math.abs(shown.height - shown.innerHeight) < 0.5 ? shown : undefined;
      }, { timeout: 10_000 });
      assert.ok(Math.abs(full.y) < 0.5 && Math.abs(full.x + full.width / 2 - full.innerWidth / 2) < 0.5, JSON.stringify(full));
      /* Larger than the page showed it, where the full-screen window is the page's 1920 by 1080 (a headless display can be smaller). */
      const display = full.innerWidth === 1920 && full.innerHeight === 1080;
      if (display) assert.ok(full.height > before.height, `${full.height} > ${before.height}`);
      if (process.env.SCREENSHOTS !== undefined && display)
        await page.screenshot({ path: join(process.env.SCREENSHOTS, "fullscreen-1920x1080.png") });

      /* A move to a place on the screen lands on the guest pixel under it. */
      const per = full.width / 768;
      const arrow = async () => (await hook(page, "status")).run?.arrow ?? null;
      for (const [x, y] of [[400, 800], [100, 120]]) {
        const [px, py] = [Math.round(full.x + (x + 0.5) * per), Math.round(full.y + (y + 0.5) * per)];
        const to = [Math.floor((px - full.x) / per), Math.floor((py - full.y) / per)];
        await page.mouse.move(px, py, { steps: 4 });
        let seen = null;
        await waitFor(`the arrow at ${to}`, async () => {
          seen = await arrow();
          return near(seen, ...to) ? seen : undefined;
        }, { timeout: 30_000, interval: 50 }).catch((error) => assert.fail(`${error.message}; last at ${JSON.stringify(seen)}`));
      }

      /* Leaving: the exit control where the browser is in full screen, else the browser's side stood in for. */
      if (real) {
        await page.click("#leave-full-screen");
        await waitFor("the browser out of full screen", async () =>
          (await page.evaluate(() => document.fullscreenElement === null) ? true : undefined), { timeout: 10_000 });
      } else {
        await standIn(page, false);
      }
      await marked(page, false);
      const after = await waitFor("the layout restored", async () => {
        const now = await layout(page);
        return now.height === before.height && now.rail === before.rail ? now : undefined;
      }, { timeout: 10_000 }).catch(async () => layout(page));
      assert.deepEqual(after, before);

      assert.equal((await hook(page, "status")).failure, null);
      assert.deepEqual(session.errors, []);
    });
}
