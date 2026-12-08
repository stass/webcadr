// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// The page's layout (web/index.html's viewport, web/style.css) in Chromium
// at a phone held upright and sideways, a tablet and a desktop window:
// the page never scrolls sideways and is no taller than the window, the
// screen lies wholly within the window's width, the command bar's
// commands do not overlap and each can be scrolled to (on a short
// window the bar is one row that scrolls sideways), a touch device's commands are at least 40px tall,
// the Help and Demos panels and the Keys pop-up fit the window, two keys latched by touch are named whole
// on Keys, and the maker strip stays one line in its box. On a
// phone's width the bar is one row, Keys, Demos, Help and Menu, and Menu opens a sheet in which every
// other command is reachable, How it works among them. The machine need not run: the layout is the
// page's alone. With SCREENSHOTS set to a directory, each window's page
// is saved there as layout-*.png.

import assert from "node:assert/strict";
import { join } from "node:path";
import { test } from "node:test";
import { openPage, serve, skipReason, waitFor } from "./harness.mjs";

const TOUCH = { isMobile: true, hasTouch: true };
const WINDOWS = {
  "phone-portrait": { viewport: { width: 390, height: 844 }, deviceScaleFactor: 3, ...TOUCH },
  "small-phone-portrait": { viewport: { width: 375, height: 667 }, deviceScaleFactor: 2, ...TOUCH },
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

      for (const [link, id, name] of [["#help-link", "help", "Help"], ["#demos-link", "demos", "Demos"]]) {
        await page.click(link);
        const panel = await page.evaluate((panelId) => ({ scrollWidth: document.documentElement.scrollWidth,
          box: document.getElementById(panelId).getBoundingClientRect().toJSON() }), id);
        assert.ok(panel.scrollWidth <= width && within(panel.box, width), `the ${name} panel fits the width`);
        assert.ok(panel.box.top >= 0 && panel.box.bottom <= height, `the ${name} panel fits the height, scrolling within`);
        await page.evaluate(() => { location.hash = ""; });
      }

      if (await page.locator("#keys").isVisible()) {
        await page.click("#keys");
        const keys = await page.evaluate(() => ({ scrollWidth: document.documentElement.scrollWidth,
          box: document.getElementById("keys-menu").getBoundingClientRect().toJSON() }));
        assert.ok(keys.scrollWidth <= width && within(keys.box, width), "the Keys pop-up fits the width");
        assert.ok(keys.box.top >= 0 && keys.box.bottom <= height, "the Keys pop-up fits the height, scrolling within");
        if (options.hasTouch) {
          /* Two keys latched by touch are named whole on Keys, within its button. */
          for (const name of ["Left control", "Left Meta"]) await page.locator(`#keys-shift button[aria-label="${name}"]`).tap();
          await page.tap("#keys");
          const label = await page.evaluate(() => {
            const element = document.getElementById("keys-latched");
            return { text: element.textContent, scrollWidth: element.scrollWidth, clientWidth: element.clientWidth,
              box: element.getBoundingClientRect().toJSON(), button: document.getElementById("keys").getBoundingClientRect().toJSON() };
          });
          assert.equal(label.text, "C-M-");
          assert.ok(label.scrollWidth <= label.clientWidth, `the label's ${label.scrollWidth}px fit its ${label.clientWidth}px`);
          assert.ok(label.box.left >= label.button.left && label.box.right <= label.button.right, "the label lies within Keys");
          assert.ok(within(label.button, width), "Keys, named, fits the width");
          /* A typed key lets them go; a typing key leaves the pop-up open. */
          await page.tap("#keys");
          await page.locator('#keys-command button[aria-label="Open parenthesis"]').tap();
          assert.equal(await page.locator("#keys-menu").isVisible(), true, "a typing key leaves the pop-up open");
          await page.tap("#keys");
          assert.equal(await page.textContent("#keys-latched"), "");
        } else {
          await page.click("#keys");
        }
      }

      const maker = await page.evaluate(() => {
        const element = document.getElementById("maker");
        return { shown: element.offsetParent !== null, scrollWidth: element.scrollWidth, clientWidth: element.clientWidth,
          height: element.getBoundingClientRect().height };
      });
      if (maker.shown) {
        assert.ok(maker.scrollWidth <= maker.clientWidth, `the maker strip's ${maker.scrollWidth}px fit its ${maker.clientWidth}px`);
        assert.ok(maker.height <= 10, `the maker strip is one line, not ${maker.height}px`);
      }

      /* A phone's width: one row of commands, and Menu opens the rest as a sheet, each command in it reachable. */
      if (await page.locator("#menu-toggle").isVisible()) {
        assert.equal(new Set(shown.commands.map((c) => Math.round(c.top))).size, 1, "the command bar is one row");
        assert.deepEqual(shown.commands.toSorted((a, b) => a.left - b.left).map((c) => c.name), ["Keys", "Demos", "Help", "Menu"]);
        await page.click("#menu-toggle");
        const sheet = await page.evaluate(() => [...document.querySelectorAll("#menu button, #menu .item")].map((element) => {
          const { left, top, width, height } = element.getBoundingClientRect();
          const hit = document.elementFromPoint(left + width / 2, top + height / 2);
          return { name: element.textContent.trim(), reachable: hit !== null && element.contains(hit), height, bottom: top + height };
        }));
        assert.deepEqual(sheet.map((c) => c.name).sort(),
          ["About", "Cold boot", "Demos", "Export", "Full screen", "Help", "How it works", "Keys", "Menu", "Monitor", "Pause", "Reset",
            "Settings", "Upload"]);
        for (const command of sheet) {
          assert.ok(command.reachable && command.bottom <= height, `${command.name} is reachable in the sheet`);
          assert.ok(command.height >= 40, `${command.name} is ${command.height}px tall in the sheet`);
        }
        assert.match(await page.locator("#menu-storage").textContent(), /^Disk: /, "the sheet shows the storage line");
        await page.click("#how-link");
        await waitFor("the sheet to close", async () =>
          (await page.evaluate(() => !document.getElementById("menu").hasAttribute("data-open"))) || undefined);
        assert.ok(await page.locator("#how").isVisible(), "How it works, chosen in the sheet, opens its panel");
        assert.equal(await page.locator("#upload").evaluate((input) => input.labels[0].offsetParent), null,
          "the sheet closed behind it");
      }
      assert.deepEqual(session.errors, []);
      assert.deepEqual(session.offsite, [], "no request left 127.0.0.1");
    });
}
