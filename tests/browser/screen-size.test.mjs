// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// The screen size in Settings (web/screen.ts screenScale, web/main.ts
// setLeastScreenArea). Under Actual size the screen is never under one CSS pixel a
// screen pixel: at 1600 by 900 it is larger than the window leaves, so the
// console's grid outgrows the window and the page scrolls, and a pointer on
// the scrolled page still lands on the guest pixel under it. A browser zoom
// is emulated as a display of 1.5 device pixels a CSS pixel and a CSS
// viewport smaller by as much: the screen then covers 1.5 times the device
// pixels. With SCREENSHOTS set to a directory, a screenshot of each is kept there.

import assert from "node:assert/strict";
import { join } from "node:path";
import { test } from "node:test";
import { BROWSERS, hook, openPage, serve, skipReason, waitFor, whenRunning } from "./harness.mjs";

const near = (arrow, x, y) => arrow !== null && Math.abs(arrow.x - x) <= 1 && Math.abs(arrow.y - y) <= 1;

/* Chooses Actual size in Settings, closes the panel and waits until the screen is shown at least 768 by 963. */
async function chooseActualSize(page) {
  await page.click("#settings-link");
  await page.check('input[name="screen-size"][value="actual"]');
  await page.click("#settings .close");
  return waitFor("the screen at one CSS pixel a pixel or more", async () => {
    const box = await page.locator("#screen").boundingBox();
    return box !== null && box.width >= 768 - 0.01 && box.height >= 963 - 0.01 ? box : undefined;
  }, { timeout: 20_000 });
}

/* The screen's size in device pixels, and how far the page scrolls each way. */
const measure = (page) => page.evaluate(() => {
  const box = document.getElementById("screen").getBoundingClientRect();
  const root = document.scrollingElement;
  return { width: box.width * devicePixelRatio, height: box.height * devicePixelRatio,
    scrollX: root.scrollWidth - root.clientWidth, scrollY: root.scrollHeight - root.clientHeight };
});

async function keep(page, file) {
  if (process.env.SCREENSHOTS !== undefined) await page.screenshot({ path: join(process.env.SCREENSHOTS, file) });
}

for (const name of BROWSERS) {
  test(`${name}: actual size at 1600 by 900 makes the page scroll, and the pointer lands on its guest pixel scrolled`,
    { skip: skipReason(name), timeout: 300_000 }, async (t) => {
      const server = await serve();
      t.after(() => server.close());
      const session = await openPage(name, server.origin, { viewport: { width: 1600, height: 900 } });
      t.after(() => session.close());
      const { page } = session;
      await whenRunning(page);
      /* Fit the window, the default: the whole screen in view, the page not scrolled. */
      const fitted = await measure(page);
      assert.ok(fitted.height < 900 && fitted.scrollY <= 0, JSON.stringify(fitted));

      await chooseActualSize(page);
      assert.equal(await page.evaluate(() => localStorage.getItem("webcadr-screen-size")), "actual");
      const actual = await measure(page);
      assert.ok(actual.width >= 768 - 0.01 && actual.height >= 963 - 0.01, JSON.stringify(actual));
      assert.ok(actual.scrollY > 0, `the page scrolls: ${JSON.stringify(actual)}`);
      /* The screen at one CSS pixel a pixel leaves no room for the rail beside it. */
      assert.equal(await page.locator("#console[data-rail]").count(), 0);
      await keep(page, "actual-size-1600x900.png");

      /* Scrolled to the bottom, the screen's lower rows are in view; a move to one lands on its guest pixel. */
      await page.evaluate(() => window.scrollTo(0, document.scrollingElement.scrollHeight));
      assert.ok(await page.evaluate(() => window.scrollY) > 0);
      const box = await page.locator("#screen").boundingBox();
      const per = box.width / 768;
      const arrow = async () => (await hook(page, "status")).run?.arrow ?? null;
      /*
       * The pointer goes to a whole CSS pixel of the window near the middle of the screen pixel, where every
       * browser places it alike (Firefox drops a fraction); the screen's top, under a scrolled grid of fractional
       * rows, need not be on a whole pixel. The guest pixel expected is the one under that place.
       */
      for (const [x, y] of [[400, 800], [200, 700]]) {
        const [px, py] = [Math.round(box.x + (x + 0.5) * per), Math.round(box.y + (y + 0.5) * per)];
        const to = [Math.floor((px - box.x) / per), Math.floor((py - box.y) / per)];
        await page.mouse.move(px, py, { steps: 4 });
        let seen = null;
        await waitFor(`the arrow at ${to}`, async () => {
          seen = await arrow();
          return near(seen, ...to) ? seen : undefined;
        }, { timeout: 30_000, interval: 50 }).catch((error) => assert.fail(`${error.message}; last at ${JSON.stringify(seen)}`));
      }

      /* Back to Fit the window: the page fits the window again. */
      await page.click("#settings-link");
      await page.check('input[name="screen-size"][value="fit"]');
      await page.click("#settings .close");
      await waitFor("the page to stop scrolling", async () => ((await measure(page)).scrollY <= 0 ? true : undefined),
        { timeout: 20_000 });

      assert.equal((await hook(page, "status")).failure, null);
      assert.deepEqual(session.errors, []);
    });

  test(`${name}: under actual size a 150% zoom shows the screen 1.5 times as large in device pixels`,
    { skip: skipReason(name), timeout: 300_000 }, async (t) => {
      const server = await serve();
      t.after(() => server.close());
      /* 1600 by 900 device pixels at 150%: a CSS viewport of 1067 by 600. */
      const session = await openPage(name, server.origin, { viewport: { width: 1067, height: 600 }, deviceScaleFactor: 1.5 });
      t.after(() => session.close());
      const { page } = session;
      await whenRunning(page);
      assert.equal(await page.evaluate(() => devicePixelRatio), 1.5);
      await chooseActualSize(page);
      const zoomed = await measure(page);
      /* 768 by 963 CSS pixels at 1.5 device pixels each, where 100% shows 768 by 963 device pixels. */
      assert.ok(Math.abs(zoomed.width - 768 * 1.5) < 0.5 && Math.abs(zoomed.height - 963 * 1.5) < 0.5, JSON.stringify(zoomed));
      assert.ok(zoomed.scrollY > 0, `the page scrolls: ${JSON.stringify(zoomed)}`);
      await keep(page, "actual-size-zoom150.png");

      assert.equal((await hook(page, "status")).failure, null);
      assert.deepEqual(session.errors, []);
    });
}
