// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// The page on a phone (web/input.ts TextInput, TouchMouse, Latches), in
// Chromium emulating an iPhone's viewport and touch: a tap on the screen
// focuses the text sink, a soft keyboard's text typed into it reaches
// the guest, a tap on a modifier's keycap latches it and a second lets
// it go, and the screen, the command bar and the Keys pop-up fit the
// phone's width. The guest must end where a desktop page does that is
// sent the same click and key words through the test hook (whose key
// words tests/browser/g3.test.mjs checks against lm boot), above the
// who-line, which shows the time of day. Headless Chromium shows no soft
// keyboard, so the text arrives as the soft keyboard's input events
// (Playwright's insertText). With SCREENSHOTS set to a directory, the
// phone's page is saved there as ios-*.png.

import assert from "node:assert/strict";
import { join } from "node:path";
import { test } from "node:test";
import { hook, openPage, serve, skipReason, whenRunning, waitFor } from "./harness.mjs";

const WHO_LINE_TOP = 938;
const IPHONE = { viewport: { width: 390, height: 844 }, deviceScaleFactor: 3, isMobile: true, hasTouch: true };
const TYPED = "(+ 1 2)";

/* The Space Cadet keys that type TYPED and a Return, in turn. */
const KEYS = ["Open parenthesis", ["Equals"], "Space", "One", "Space", "Two", "Close parenthesis", "Return"];

const shot = async (page, name, prefix = "ios") => {
  if (process.env.SCREENSHOTS !== undefined) await page.screenshot({ path: join(process.env.SCREENSHOTS, `${prefix}-${name}.png`) });
};

/* Whether the element's box lies within the viewport's width. */
const fitsWidth = (page, selector) => page.evaluate((selector) => {
  const box = document.querySelector(selector).getBoundingClientRect();
  return box.left >= 0 && box.right <= document.documentElement.clientWidth;
}, selector);

test("chromium as an iPhone: a tap opens typing, the soft keyboard's text reaches the guest, keycaps latch",
  { skip: skipReason("chromium"), timeout: 300_000 }, async (t) => {
    const server = await serve();
    t.after(() => server.close());
    const [phone, desk] = await Promise.all([openPage("chromium", server.origin, IPHONE), openPage("chromium", server.origin)]);
    t.after(() => Promise.all([phone.close(), desk.close()]));
    await Promise.all([whenRunning(phone.page), whenRunning(desk.page)]);
    const { page } = phone;
    await shot(page, "start");
    for (const selector of ["#screen", "#menu"]) assert.ok(await fitsWidth(page, selector), `${selector} fits the phone's width`);

    /* A tap on a modifier's keycap latches it, a second (after the double-tap time) lets it go; neither sends a key. */
    await page.tap("#keys");
    assert.ok(await fitsWidth(page, "#keys-menu"), "the Keys pop-up fits the phone's width");
    await shot(page, "keys");
    const control = page.locator('#keys-shift button[aria-label="Left control"]');
    await control.tap();
    assert.equal(await control.getAttribute("aria-pressed"), "true");
    assert.equal(await control.getAttribute("data-latch"), "latched");
    await shot(page, "latched");
    await page.waitForTimeout(500);
    await control.tap();
    assert.equal(await control.getAttribute("aria-pressed"), null);
    await page.tap("#keys");

    /* The screens before any input, both phases of the cursor's blink, which the screens after must not match. */
    const before = new Set();
    for (let i = 0; i < 30; i++) {
      before.add(await hook(page, "rowsDigest", 0, WHO_LINE_TOP));
      await page.waitForTimeout(100);
    }

    /* A tap on the screen focuses the sink and clicks MOUSE-L; the text and a line break go through it. */
    await page.tap("#screen");
    assert.equal(await page.evaluate(() => document.activeElement?.id), "text-sink");
    await page.keyboard.insertText(TYPED);
    await page.keyboard.insertText("\n");
    assert.equal(await page.evaluate(() => document.getElementById("text-sink").value), "", "the sink stays empty");

    await hook(desk.page, "mouse", 0, 0, 1);
    await hook(desk.page, "mouse", 0, 0, 0);
    for (const key of KEYS) {
      const [name, shifted] = Array.isArray(key) ? [key[0], true] : [key, false];
      if (shifted) await hook(desk.page, "key", "Left Shift", true);
      await hook(desk.page, "key", name, true);
      await hook(desk.page, "key", name, false);
      if (shifted) await hook(desk.page, "key", "Left Shift", false);
    }
    await waitFor("the phone's screen to show what the desktop's does", async () => {
      const [a, b] = await Promise.all([phone.page, desk.page].map((p) => hook(p, "rowsDigest", 0, WHO_LINE_TOP)));
      return (a === b && !before.has(a)) || undefined;
    }, { timeout: 120_000, interval: 100 });
    await shot(page, "listener");

    for (const session of [phone, desk]) {
      assert.equal((await hook(session.page, "status")).failure, null);
      assert.deepEqual(session.errors, []);
      assert.deepEqual(session.offsite, [], "no request left 127.0.0.1");
    }
  });

/* An iPhone's viewport with the soft keyboard up. */
const IPHONE_TYPING = { ...IPHONE, viewport: { width: 390, height: 664 } };

test("chromium as an iPhone: taps keep the text sink focused while typing, ABORT from Keys stops (loop) and closes the pop-up, a latch shows on Keys",
  { skip: skipReason("chromium"), timeout: 300_000 }, async (t) => {
    const server = await serve();
    t.after(() => server.close());
    const [phone, desk] = await Promise.all([openPage("chromium", server.origin, IPHONE_TYPING), openPage("chromium", server.origin)]);
    t.after(() => Promise.all([phone.close(), desk.close()]));
    await Promise.all([whenRunning(phone.page), whenRunning(desk.page)]);
    const { page } = phone;
    const focused = () => page.evaluate(() => document.activeElement?.id);
    const screen = () => hook(page, "rowsDigest", 0, WHO_LINE_TOP);

    /* A tap opens typing; the characters typed one by one, and taps on the screen between them, keep the sink focused. */
    await page.tap("#screen");
    for (const char of "(loop)") {
      await page.keyboard.insertText(char);
      assert.equal(await focused(), "text-sink");
    }
    await page.tap("#screen", { position: { x: 100, y: 100 } });
    assert.equal(await focused(), "text-sink", "a tap on the screen while typing keeps the soft keyboard");
    await page.keyboard.insertText("\n");
    /* The desktop is sent the same: the keys, the second tap's click of MOUSE-L, then Return. */
    const deskKey = async (name) => {
      await hook(desk.page, "key", name, true);
      await hook(desk.page, "key", name, false);
    };
    for (const name of ["Open parenthesis", "L/lambda", "O", "O", "P", "Close parenthesis"]) await deskKey(name);
    await hook(desk.page, "mouse", 0, 0, 1);
    await hook(desk.page, "mouse", 0, 0, 0);
    await deskKey("Return");
    /* (loop) runs: its screen holds still, the who-line aside. */
    await page.waitForTimeout(2000);
    const busy = await screen();

    /* ABORT from the Keys pop-up stops it, closes the pop-up and leaves the Listener where a desktop's ABORT does. */
    await page.tap("#keys");
    await page.locator('#keys-command button[aria-label="Abort"]').tap();
    assert.equal(await page.locator("#keys-menu").isHidden(), true, "a command key closes the pop-up");
    assert.equal(await page.getAttribute("#keys", "aria-expanded"), "false");
    await deskKey("Abort");
    await waitFor("the phone's screen to show the Abort the desktop's does", async () => {
      const [a, b] = await Promise.all([page, desk.page].map((p) => hook(p, "rowsDigest", 0, WHO_LINE_TOP)));
      return (a === b && a !== busy) || undefined;
    }, { timeout: 120_000, interval: 100 });

    /* A latched CONTROL is lit on its keycap and named on Keys while the pop-up is closed, and lets go after the next key. */
    await page.tap("#keys");
    const control = page.locator('#keys-shift button[aria-label="Left control"]');
    await control.tap();
    assert.equal(await control.getAttribute("aria-pressed"), "true");
    assert.equal(await page.locator("#keys-menu").isVisible(), true, "a shift key leaves the pop-up open");
    await shot(page, "latched-open", "touch");
    await page.tap("#keys");
    assert.equal(await page.textContent("#keys-latched"), "C-");
    await shot(page, "latched-closed", "touch");
    await page.tap("#screen");
    await page.keyboard.insertText("g");
    assert.equal(await page.textContent("#keys-latched"), "");
    assert.equal(await control.getAttribute("aria-pressed"), null);

    for (const session of [phone, desk]) {
      assert.equal((await hook(session.page, "status")).failure, null);
      assert.deepEqual(session.errors, []);
      assert.deepEqual(session.offsite, [], "no request left 127.0.0.1");
    }
  });
