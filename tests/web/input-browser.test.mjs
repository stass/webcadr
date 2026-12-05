// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// S5.3's browser test: a session typed and clicked through in a real
// browser, with no key left down after focus loss. It waits for a
// browser runner over the DevTools protocol (S5.7b) and the page's test
// hook (S5.7a); tests/web/input.test.mjs checks the same logic in Node
// through a fake DOM meanwhile.
//
// What it does once they exist, through the hook (which S5.7a defines:
// a screen digest, injected events, and here also the held keys, from
// Input.keyboard.heldWords() and Input.mouse.heldSwitches()):
// 1. Serve the page with the PROM and the release disk (make serve-web
//    WEB_PROM=... WEB_DISK=...) and open it in headless Chromium.
// 2. Wait for the date prompt's screen digest; click the screen
//    (Input.dispatchMouseEvent pressed and released), then type a date
//    and Return with Input.dispatchKeyEvent (trusted keydown and keyup
//    with their `code`), and wait for the Listener's digest.
// 3. Hold Shift and a letter, then take focus from the page (open and
//    activate a second target, Target.activateTarget); the hook reports
//    no key and no button held, and the worker's last key events are the
//    two releases.

import { test } from "node:test";

test("a browser session is typed and clicked through, and no key stays down after focus loss",
  { skip: "needs the S5.7b browser runner and the S5.7a page hook; no browser runner is installed here" }, () => {});
