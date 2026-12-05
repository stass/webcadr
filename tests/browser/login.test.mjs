// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// The page's automatic login (web/login.ts) in Chromium: from the shipped
// Listener checkpoint with the Chaosnet peer attached the page types
// (login 'lispm) once, and the guest is then logged in, so a load from
// MIT-OZ: /tree/ goes straight to the pack. The peer test
// (peer.test.mjs) types the same load with the login off, and there the
// guest asks for a login first and fetches nothing until the session
// answers; here nothing answers, so the fetch shows the login took.

import assert from "node:assert/strict";
import { test } from "node:test";
import { CADET_KEYS } from "../../web/cadet-keys.ts";
import { RELEASE_BIT } from "../../web/keymap.ts";
import { LOADED, pieces, SCRIPT } from "../web/peer-session.mjs";
import { hook, openPage, serve, skipReason, startRelease, waitFor } from "./harness.mjs";

/* Each key word to its Space Cadet key name and whether it is a press. */
const NAMES = new Map([...CADET_KEYS].map(([name, word]) => [word, name]));
const keyOf = (word) => {
  const name = NAMES.get(word & ~RELEASE_BIT) ?? assert.fail(`no Space Cadet key has the word ${word.toString(8)}`);
  return [name, (word & RELEASE_BIT) === 0];
};
const status = (page) => hook(page, "status");
const icount = async (page) => Number((await status(page)).run?.icount ?? 0);
const fetched = async (page) => (await status(page)).notices
  .find((text) => text.startsWith(`release pack: entries ${LOADED.entry}-`) || text.startsWith(`release pack: entry ${LOADED.entry} `));

/* The session's load, typed ten million boundaries after the login, with no answer to a login prompt after it. */
const LOAD = { ...SCRIPT.find(({ text }) => text.startsWith("(load ")), after: 10_000_000 };

test("chromium: the page logs in from the Listener checkpoint, and a load from MIT-OZ then needs no login",
  { skip: skipReason("chromium"), timeout: 1_800_000 }, async (t) => {
    const server = await serve();
    t.after(() => server.close());
    const session = await openPage("chromium", server.origin, {}, { autoLogin: true });
    t.after(() => session.close());
    await startRelease(session.page);
    const notice = await waitFor("the login", async () => (await status(session.page)).notices
      .find((text) => text.startsWith("logged in as ")), { timeout: 600_000, interval: 250 });
    assert.match(notice, /^logged in as LISPM: the page typed \(login 'lispm\) into the Listener/);
    for (const piece of pieces(await icount(session.page), [LOAD])) {
      await waitFor(`boundary ${piece.at}`, async () => ((await icount(session.page)) >= piece.at || undefined),
        { timeout: 600_000, interval: 100 });
      for (const word of piece.words) await hook(session.page, "key", ...keyOf(word));
    }
    await waitFor(`the fetch of ${LOADED.name}`, () => fetched(session.page), { timeout: 600_000, interval: 250 });
    const final = await status(session.page);
    assert.equal(final.notices.filter((text) => text.startsWith("logged in as ")).length, 1, "the page logs in once");
    assert.equal(final.failure, null);
    assert.deepEqual(session.errors, []);
    assert.deepEqual(session.offsite, [], "no request left 127.0.0.1");
  });
