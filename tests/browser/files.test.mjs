// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// The page session of docs/chaosnet-peer.md package P7's uploads and
// downloads (sections 6.3, 6.4, 11) in each browser: from the shipped
// Listener checkpoint the user picks a text file holding tabs and form
// feeds with the page's file picker; the guest copies it with COPY-FILE
// from MIT-OZ: /upload/ to MIT-OZ: /download/, passing :CHARACTERS T
// (section 5.6) and answering the login prompt as the native session
// does (tests/integration/test_s4_peer_files.rb); the page asks whether to
// save the file, naming it and its size; Save hands the browser exactly
// the uploaded bytes under the guest's name.

import assert from "node:assert/strict";
import { readFile } from "node:fs/promises";
import { test } from "node:test";
import { CADET_KEYS } from "../../web/cadet-keys.ts";
import { RELEASE_BIT } from "../../web/keymap.ts";
import { pieces } from "../web/peer-session.mjs";
import { BROWSERS, hook, openPage, serve, skipReason, whenRunning, waitFor } from "./harness.mjs";

const NOTES = Buffer.from("Notes from the host\n\tindented by a tab\n\fA new page\n\t\ttwo tabs\tand one\n\f\n", "latin1");

/* The Listener reads / as an escape, so each / of a pathname is typed twice; the login prompt follows the form. */
const SCRIPT = [
  { after: 1_000_000, text: '(copy-file "mit-oz://upload//notes.text" "mit-oz://download//notes.text" :characters t)' },
  { after: 15_000_000, text: "lispm\n" },
];

/* Each key word to its Space Cadet key name and whether it is a press. */
const NAMES = new Map([...CADET_KEYS].map(([name, word]) => [word, name]));
const keyOf = (word) => {
  const name = NAMES.get(word & ~RELEASE_BIT) ?? assert.fail(`no Space Cadet key has the word ${word.toString(8)}`);
  return [name, (word & RELEASE_BIT) === 0];
};

const icount = async (page) => Number((await hook(page, "status")).run?.icount ?? 0);

for (const name of BROWSERS) {
  test(`${name}: a file picked for upload, copied by the guest to /download/ and saved after the question keeps its bytes`,
    { skip: skipReason(name), timeout: 1_800_000 }, async (t) => {
      const server = await serve();
      t.after(() => server.close());
      const session = await openPage(name, server.origin);
      t.after(() => session.close());
      await whenRunning(session.page);
      await waitFor("the peer", async () => (await hook(session.page, "status")).notices
        .find((text) => /the file server is ready/.test(text)));
      await session.page.setInputFiles("#upload", { name: "notes.text", mimeType: "text/plain", buffer: NOTES });
      const uploaded = await waitFor("the upload", async () => (await hook(session.page, "status")).notices
        .find((text) => text.startsWith("upload notes.text")));
      assert.equal(uploaded, `upload notes.text, ${NOTES.length} bytes, is /upload/notes.text on the file server`);
      const start = await icount(session.page);
      for (const piece of pieces(start, SCRIPT)) {
        await waitFor(`boundary ${piece.at}`, async () => ((await icount(session.page)) >= piece.at || undefined),
          { timeout: 600_000, interval: 100 });
        for (const word of piece.words) await hook(session.page, "key", ...keyOf(word));
      }
      const question = await session.page.waitForSelector("#download-question[open]", { timeout: 600_000 });
      assert.equal(await session.page.textContent("#download-text"), `Save notes.text (${NOTES.length} bytes) from the guest?`);
      const [download] = await Promise.all([session.page.waitForEvent("download"),
        session.page.click('#download-question button[value="save"]')]);
      assert.equal(download.suggestedFilename(), "notes.text");
      assert.deepEqual(await readFile(await download.path()), NOTES);
      assert.equal(await question.evaluate((dialog) => dialog.open), false);
      const notices = (await hook(session.page, "status")).notices;
      assert.ok(notices.includes(`download notes.text, ${NOTES.length} bytes, handed to the browser's save`), notices.join("; "));
      assert.equal((await hook(session.page, "status")).failure, null);
      assert.deepEqual(session.errors, []);
      assert.deepEqual(session.offsite, [], "no request left 127.0.0.1");
    });
}
