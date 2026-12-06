// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// The Inside view in Chromium (docs/inside-view.md 5, 6, 9, 13). Layout:
// at 1600 by 900 and 1920 by 1080 the rail stands beside the monitor,
// overlapping neither the screen nor the key clusters, and the screen's
// size is the same with the rail hidden, after which the screen has the
// focus, and a window resized across the threshold places it again
// without failing the page; at 1280 by 900 and at 375 by 667 there is no rail, Inside (in
// the Menu sheet on the phone) opens the view over the console within the
// window, its tabs one row with their names, the screen's size unchanged,
// and Close gives the screen the focus. Running: the rail names a Lisp
// function within seconds of the start, inside messages arrive while it
// is shown, and once it is hidden no more arrive. With SCREENSHOTS set to
// a directory, the running rail and the view are saved there as
// inside-*.png.

import assert from "node:assert/strict";
import { join } from "node:path";
import { test } from "node:test";
import { hook, openPage, serve, skipReason, waitFor, whenRunning } from "./harness.mjs";

const WINDOWS = {
  "1600x900": { viewport: { width: 1600, height: 900 }, rail: true },
  "1920x1080": { viewport: { width: 1920, height: 1080 }, rail: true },
  "1280x900": { viewport: { width: 1280, height: 900 }, rail: false },
  "375x667": { viewport: { width: 375, height: 667 }, deviceScaleFactor: 2, isMobile: true, hasTouch: true, rail: false },
};

const measure = (page) => page.evaluate(() => {
  const box = (id) => {
    const element = document.getElementById(id);
    return element.offsetParent === null ? null : element.getBoundingClientRect().toJSON();
  };
  return { scrollWidth: document.documentElement.scrollWidth, screen: box("screen"), rail: box("rail"),
    clusters: [box("keys-shift"), box("keys-command")].filter((b) => b !== null && b.width > 0), focus: document.activeElement?.id };
});

const overlap = (a, b) => a.left < b.right && b.left < a.right && a.top < b.bottom && b.top < a.bottom;
const sameSize = (a, b) => Math.abs(a.width - b.width) < 0.5 && Math.abs(a.height - b.height) < 0.5;

async function opened(options) {
  const server = await serve();
  const session = await openPage("chromium", server.origin, options);
  const { page } = session;
  await waitFor("web/main.ts to run", async () =>
    (await page.evaluate(() => document.getElementById("status").hasAttribute("data-page"))) || undefined);
  await page.evaluate(() => new Promise(requestAnimationFrame));
  return { page, close: async () => { await session.close(); server.close(); } };
}

for (const [name, { rail, ...options }] of Object.entries(WINDOWS)) {
  const { width, height } = options.viewport;
  test(`chromium at ${name}: the rail is ${rail ? "shown beside" : "absent from"} the monitor and the view opens over it`,
    { skip: skipReason("chromium"), timeout: 120_000 }, async (t) => {
      const { page, close } = await opened(options);
      t.after(close);
      const shown = await measure(page);
      assert.ok(shown.scrollWidth <= width, `the page is ${shown.scrollWidth}px wide in a ${width}px window`);
      assert.equal(shown.rail !== null, rail, `the rail is ${rail ? "shown" : "absent"}`);
      if (rail) {
        assert.ok(shown.rail.left >= 0 && shown.rail.right <= width && shown.rail.top >= 0 && shown.rail.bottom <= height,
          `the rail ${JSON.stringify(shown.rail)} lies within the window`);
        assert.ok(!overlap(shown.rail, shown.screen), "the rail does not overlap the screen");
        assert.equal(shown.clusters.length, 2, "the clusters stand");
        for (const cluster of shown.clusters) {
          assert.ok(!overlap(shown.rail, cluster), "the rail does not overlap a cluster");
          assert.ok(!overlap(shown.screen, cluster), "a cluster does not overlap the screen");
        }
        /* A window resized across the threshold drops the rail and places it again, and the page does not fail. */
        const frames = () => page.evaluate(() => new Promise((done) => requestAnimationFrame(() => requestAnimationFrame(done))));
        await page.setViewportSize({ width: 1280, height: 900 });
        await frames();
        assert.equal((await measure(page)).rail, null, "no rail at 1280 by 900");
        await page.setViewportSize({ width, height });
        await frames();
        const again = await measure(page);
        assert.notEqual(again.rail, null, "the rail is placed again");
        assert.ok(sameSize(again.screen, shown.screen), "the screen is back to its size");
        assert.equal((await hook(page, "status")).failure, null, "resizing does not fail the page");
        /* Hide: the screen keeps its size and takes the focus; the view's switch brings the rail back. */
        await page.click("#rail-hide");
        const hidden = await measure(page);
        assert.equal(hidden.rail, null, "Hide removes the rail");
        assert.ok(sameSize(hidden.screen, shown.screen), `the screen is ${JSON.stringify(hidden.screen)} without the rail, ` +
          `${JSON.stringify(shown.screen)} with it`);
        assert.equal(hidden.focus, "screen", "Hide gives the screen the focus");
        await page.evaluate(() => { location.hash = "#inside"; });
        await page.check("#rail-switch");
        await page.evaluate(() => { location.hash = ""; });
        assert.notEqual((await measure(page)).rail, null, "the view's switch brings the rail back");
      }

      /* Inside, from the bar or the phone's Menu sheet, opens the view over the console within the window. */
      if (options.isMobile) await page.tap("#menu-toggle");
      await page.click("#inside-link");
      const view = await page.evaluate(() => ({
        box: document.getElementById("inside").getBoundingClientRect().toJSON(),
        scrollWidth: document.documentElement.scrollWidth,
        tabs: [...document.querySelectorAll('#inside [role="tab"]')].map((tab) => ({ name: tab.textContent,
          top: tab.getBoundingClientRect().top, selected: tab.getAttribute("aria-selected") })),
        panel: document.querySelector('#inside [role="tabpanel"]')?.getAttribute("aria-labelledby"),
      }));
      assert.ok(view.box.left >= 0 && view.box.right <= width && view.box.top >= 0 && view.box.bottom <= height,
        `the view ${JSON.stringify(view.box)} lies within the window`);
      assert.ok(view.scrollWidth <= width, "the view does not widen the page");
      assert.deepEqual(view.tabs.map((tab) => tab.name), ["Lisp", "Speed"]);
      assert.equal(new Set(view.tabs.map((tab) => tab.top)).size, 1, "the tabs stand in one row");
      await waitFor("the focus on the selected tab", async () =>
        (await page.evaluate(() => document.activeElement?.getAttribute("aria-selected") === "true")) || undefined,
        { timeout: 5_000 });
      assert.match(view.panel, /^inside-tab-/);
      await page.keyboard.press("ArrowRight");
      assert.deepEqual(await page.evaluate(() => [document.activeElement.textContent,
        document.activeElement.getAttribute("aria-selected")]), ["Speed", "true"], "Right moves the selection");
      assert.ok(sameSize((await measure(page)).screen, shown.screen), "the screen keeps its size under the view");
      await page.keyboard.press("Escape");
      const closed = await measure(page);
      assert.equal(await page.locator("#inside").isVisible(), false, "Escape closes the view");
      assert.equal(closed.focus, "screen", "closing gives the screen the focus");
      assert.ok(sameSize(closed.screen, shown.screen), "the screen keeps its size after the view");
    });
}

for (const name of ["1600x900", "1920x1080"]) {
  const { rail: _, ...options } = WINDOWS[name];
  test(`chromium at ${name}: the rail names a running function within seconds, and hidden it stops the sampling`,
    { skip: skipReason("chromium"), timeout: 180_000 }, async (t) => {
      const { page, close } = await opened(options);
      t.after(close);
      await whenRunning(page);
      const named = await waitFor("the rail to name a function", async () => {
        const text = await page.textContent("#rail-now");
        return text !== "" && text !== "waiting for a sample" ? text : undefined;
      }, { timeout: 15_000 });
      assert.ok(named.length > 0);
      const before = (await hook(page, "status")).inside;
      await page.waitForTimeout(1_500);
      const during = (await hook(page, "status")).inside;
      assert.ok(during.messages > before.messages && during.samples > before.samples, "the count is live while the rail is shown");
      /* Let the sparkline and the figure fill before the picture. */
      await waitFor("the speed figure", async () => ((await page.textContent("#rail-figure")).startsWith("--") ? undefined : true),
        { timeout: 15_000 });
      await waitFor("a segment of the sparkline", async () =>
        ((await page.getAttribute("#rail-spark .line", "d")) ?? "").includes("L") ? true : undefined, { timeout: 15_000 });
      if (process.env.SCREENSHOTS !== undefined) {
        await page.screenshot({ path: join(process.env.SCREENSHOTS, `inside-rail-${name}.png`) });
        for (const tab of ["lisp", "speed"]) {
          await page.click(`#rail button[data-tab="${tab}"]`);
          await page.waitForTimeout(1_000);
          await page.screenshot({ path: join(process.env.SCREENSHOTS, `inside-view-${tab}-${name}.png`) });
          await page.keyboard.press("Escape");
        }
      }

      await page.click("#rail-hide");
      /* A message already posted may still arrive; then none for two of the watch's intervals and more. */
      await page.waitForTimeout(500);
      const hidden = (await hook(page, "status")).inside;
      await page.waitForTimeout(1_500);
      assert.equal((await hook(page, "status")).inside.messages, hidden.messages, "no message arrives once nothing is shown");
    });
}
