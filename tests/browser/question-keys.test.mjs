// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// The download question's keys in each browser (docs/chaosnet-peer.md
// 6.4; web/index.html, web/main.ts ask): when the question opens, Discard
// has the focus, so Enter or Space, which a user typing to the machine
// may press as the question appears, answers discard and never saves.

import assert from "node:assert/strict";
import { test } from "node:test";
import { BROWSERS, openPage, serve, skipReason } from "./harness.mjs";

/* Opens the question as web/main.ts ask does, presses key, and returns the focused button and the answer. */
async function answerByKey(page, key) {
  const focused = await page.evaluate(() => {
    const dialog = document.getElementById("download-question");
    dialog.returnValue = "";
    dialog.showModal();
    return document.activeElement?.getAttribute("value") ?? null;
  });
  await page.keyboard.press(key);
  const answer = await page.evaluate(() => {
    const dialog = document.getElementById("download-question");
    return { open: dialog.open, returnValue: dialog.returnValue };
  });
  return { focused, ...answer };
}

for (const name of BROWSERS) {
  test(`${name}: Enter or Space while the download question is open discards, never saves`,
    { skip: skipReason(name), timeout: 120_000 }, async (t) => {
      const server = await serve();
      t.after(() => server.close());
      const session = await openPage(name, server.origin);
      t.after(() => session.close());
      for (const key of ["Enter", "Space"])
        assert.deepEqual(await answerByKey(session.page, key), { focused: "discard", open: false, returnValue: "discard" }, key);
      assert.deepEqual(session.errors, []);
    });
}
