// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// The page's layout (web/index.html's viewport, web/style.css) in Chromium
// at a phone held upright and sideways, a tablet and a desktop window:
// the page never scrolls sideways and is no taller than the window, the
// screen lies wholly within the window's width, the command bar's
// commands do not overlap and each can be scrolled to (on a short
// window the bar is one row that scrolls sideways), a touch device's commands are at least 40px tall, and
// the Help panel and the Keys pop-up fit the window. The machine need not run: the layout is the
// page's alone. With SCREENSHOTS set to a directory, each window's page
// is saved there as layout-*.png.

import assert from "node:assert/strict";
import { join } from "node:path";
import { test } from "node:test";
import { openPage, serve, skipReason, waitFor } from "./harness.mjs";

const TOUCH = { isMobile: true, hasTouch: true };
const WINDOWS = {
  "phone-portrait": { viewport: { width: 390, height: 844 }, deviceScaleFactor: 3, ...TOUCH },
  "phone-landscape": { viewport: { width: 844, height: 390 }, deviceScaleFactor: 3, ...TOUCH },
  /* Narrower than the command bar's one row, which then scrolls sideways. */
  "small-phone-landscape": { viewport: { width: 667, height: 375 }, deviceScaleFactor: 2, ...TOUCH },
  "tablet": { viewport: { width: 768, height: 1024 }, deviceScaleFactor: 2, ...TOUCH },
  "desktop": { viewport: { width: 1280, height: 900 } },
};

/* What the page shows sideways: its scroll width, the window's, the screen's box and the commands' boxes. */
const measure = (page) => page.evaluate(() => {
  const box = (element) => {
    const { left, right, top, bottom, width, height } = element.getBoundingClientRect();
    return { left, right, top, bottom, width, height };
  };
  return {
    scrollWidth: document.documentElement.scrollWidth,
    scrollHeight: document.documentElement.scrollHeight,
    width: innerWidth,
    height: innerHeight,
    /* What the command bar can be scrolled across: its box's left edge to its scroll width past it. */
    bar: { left: document.getElementById("menu").getBoundingClientRect().left,
      right: document.getElementById("menu").getBoundingClientRect().left + document.getElementById("menu").scrollWidth },
    screen: box(document.getElementById("screen")),
    commands: [...document.querySelectorAll("#menu button, #menu .item")]
      .filter((element) => element.offsetParent !== null).map((element) => ({ name: element.textContent.trim(), ...box(element) })),
  };
});

const within = (box, width) => box.left >= 0 && box.right <= width;
const overlap = (a, b) => a.left < b.right && b.left < a.right && a.top < b.bottom && b.top < a.bottom;

for (const [name, options] of Object.entries(WINDOWS)) {
  const { width, height } = options.viewport;
  test(`chromium at ${width}x${height} (${name}): nothing scrolls sideways, the screen and panels fit the width`,
    { skip: skipReason("chromium"), timeout: 120_000 }, async (t) => {
      const server = await serve();
      t.after(() => server.close());
      const session = await openPage("chromium", server.origin, options);
      t.after(() => session.close());
      const { page } = session;
      await waitFor("web/main.ts to run", async () =>
        (await page.evaluate(() => document.getElementById("status").hasAttribute("data-page"))) || undefined);
      await page.evaluate(() => new Promise(requestAnimationFrame));
      if (process.env.SCREENSHOTS !== undefined) await page.screenshot({ path: join(process.env.SCREENSHOTS, `layout-${name}.png`) });

      const shown = await measure(page);
      assert.equal(shown.width, width, "the page is laid out at the window's own width");
      assert.ok(shown.scrollWidth <= shown.width, `the page is ${shown.scrollWidth}px wide in a ${shown.width}px window`);
      assert.ok(shown.scrollHeight <= shown.height, `the page is ${shown.scrollHeight}px tall in a ${shown.height}px window`);
      assert.ok(within(shown.screen, width) && shown.screen.width > 0, `the screen ${JSON.stringify(shown.screen)} lies within the width`);
      assert.ok(Math.abs(shown.screen.height / shown.screen.width - 963 / 768) < 0.01, "the screen keeps its aspect");
      for (const [i, a] of shown.commands.entries()) {
        assert.ok(a.left >= shown.bar.left && a.right <= shown.bar.right, `${a.name} can be scrolled to`);
        for (const b of shown.commands.slice(i + 1)) assert.ok(!overlap(a, b), `${a.name} and ${b.name} do not overlap`);
        if (options.hasTouch) assert.ok(a.height >= 40, `${a.name} is ${a.height}px tall, under a finger's 40px`);
      }

      await page.click("#help-link");
      const help = await page.evaluate(() => ({ scrollWidth: document.documentElement.scrollWidth,
        box: document.getElementById("help").getBoundingClientRect().toJSON() }));
      assert.ok(help.scrollWidth <= width && within(help.box, width), "the Help panel fits the width");
      assert.ok(help.box.top >= 0 && help.box.bottom <= height, "the Help panel fits the height, scrolling within");
      await page.evaluate(() => { location.hash = ""; });

      if (await page.locator("#keys").isVisible()) {
        await page.click("#keys");
        const keys = await page.evaluate(() => ({ scrollWidth: document.documentElement.scrollWidth,
          box: document.getElementById("keys-menu").getBoundingClientRect().toJSON() }));
        assert.ok(keys.scrollWidth <= width && within(keys.box, width), "the Keys pop-up fits the width");
        assert.ok(keys.box.top >= 0 && keys.box.bottom <= height, "the Keys pop-up fits the height, scrolling within");
      }
      assert.deepEqual(session.errors, []);
      assert.deepEqual(session.offsite, [], "no request left 127.0.0.1");
    });
}
