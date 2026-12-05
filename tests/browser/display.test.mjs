// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// The shown canvas against the page's screen, in a real browser: at the
// harness's viewport (DPR 1, about 1.3 CSS pixels a screen pixel) the
// Smooth rendering draws every screen pixel as a 2 by 2 block of canvas
// pixels (web/screen.ts screenScale, web/main.ts); the Settings panel's Sharp
// choice draws it at one canvas pixel, pixelated, and is kept in local
// storage. Either way every block is one colour and the blocks are the
// screen's pixels: their digest equals the hook's rowsDigest of the whole
// screen. The backing of 2 follows from the harness's 1024 by 1400
// viewport and the console's layout around the screen; a layout change
// that moves the fit past 2 device pixels a pixel changes it. tests/web/display.test.mjs checks the scale choice in Node.

import assert from "node:assert/strict";
import { test } from "node:test";
import { BROWSERS, hook, openPage, serve, skipReason, startRelease, waitFor } from "./harness.mjs";

/*
 * The shown canvas in the page: its backing (canvas pixels a screen
 * pixel), image-rendering, how many canvas pixels differ from their
 * block's top-left one, and the SHA-256 of the block colours as
 * Screen.rowPixels writes pixels ('1' for black, the Listener's ink).
 */
const canvasShown = (page) => page.evaluate(async () => {
  const canvas = document.getElementById("screen");
  const backing = canvas.width / 768;
  const pixels = new Uint32Array(canvas.getContext("2d").getImageData(0, 0, canvas.width, canvas.height).data.buffer);
  const blocks = new Uint8Array(768 * 963);
  let uneven = 0;
  for (let y = 0; y < 963; y++) {
    for (let x = 0; x < 768; x++) {
      const corner = pixels[y * backing * canvas.width + x * backing];
      for (let dy = 0; dy < backing; dy++)
        for (let dx = 0; dx < backing; dx++)
          if (pixels[(y * backing + dy) * canvas.width + x * backing + dx] !== corner) uneven++;
      blocks[y * 768 + x] = corner === 0xff000000 ? 0x31 : 0x30;
    }
  }
  const digest = [...new Uint8Array(await crypto.subtle.digest("SHA-256", blocks))]
    .map((byte) => byte.toString(16).padStart(2, "0")).join("");
  return { backing, rendering: canvas.style.imageRendering, uneven, digest };
});

/* Waits until the canvas shows the screen the page holds (a frame may be applied and not yet painted, the clock ticks). */
const settled = (page) => waitFor("the canvas to show the screen", async () => {
  const shown = await canvasShown(page);
  return shown.digest === await hook(page, "rowsDigest", 0, 963) ? shown : undefined;
}, { timeout: 20_000 });

for (const name of BROWSERS) {
  test(`${name}: the canvas shows each screen pixel as one even block, smooth and sharp`,
    { skip: skipReason(name), timeout: 300_000 }, async (t) => {
      const server = await serve();
      t.after(() => server.close());
      const session = await openPage(name, server.origin);
      t.after(() => session.close());
      const { page } = session;
      await startRelease(page);

      const smooth = await settled(page);
      assert.deepEqual([smooth.backing, smooth.rendering, smooth.uneven], [2, "auto", 0]);

      await page.click("#settings-link");
      await page.check('input[name="rendering"][value="sharp"]');
      const sharp = await settled(page);
      assert.deepEqual([sharp.backing, sharp.rendering, sharp.uneven], [1, "pixelated", 0]);
      assert.equal(await page.evaluate(() => localStorage.getItem("webcadr-rendering")), "sharp");

      assert.equal((await hook(page, "status")).failure, null);
      assert.deepEqual(session.errors, []);
    });
}
