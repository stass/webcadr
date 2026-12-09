// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// The page session of docs/chaosnet-peer.md package P7 (sections 6.5, 11,
// 12) in each browser: from the shipped Listener checkpoint the page
// attaches the Chaosnet peer over the release pack's checked index, the
// guest asks for the time and loads file/fsacc.qfasl through the lazy pack
// (tests/web/peer-session.mjs), and the page fetches that file's entry
// with its read-ahead by Range requests from the harness's server on
// 127.0.0.1 and verifies it. The test reports the session's requests, their
// bytes and the slowest request's time, which section 12 records.

import assert from "node:assert/strict";
import { test } from "node:test";
import { CADET_KEYS } from "../../web/cadet-keys.ts";
import { RELEASE_BIT } from "../../web/keymap.ts";
import { LOADED, pieces } from "../web/peer-session.mjs";
import { BROWSERS, hook, openPage, serve, skipReason, whenRunning, waitFor } from "./harness.mjs";

/* Each key word to its Space Cadet key name and whether it is a press. */
const NAMES = new Map([...CADET_KEYS].map(([name, word]) => [word, name]));
const keyOf = (word) => {
  const name = NAMES.get(word & ~RELEASE_BIT) ?? assert.fail(`no Space Cadet key has the word ${word.toString(8)}`);
  return [name, (word & RELEASE_BIT) === 0];
};

/* The machine's icount from the page's last status; 0 before the first one arrives. */
const icount = async (page) => Number((await hook(page, "status")).run?.icount ?? 0);
const packLines = async (page) => (await hook(page, "status")).notices.filter((text) => text.startsWith("release pack: "));

for (const name of BROWSERS) {
  test(`${name}: the guest loads a QFASL file through the lazy pack, every byte fetched by Range and verified`,
    { skip: skipReason(name), timeout: 1_800_000 }, async (t) => {
      const server = await serve();
      t.after(() => server.close());
      const session = await openPage(name, server.origin);
      t.after(() => session.close());
      await whenRunning(session.page);
      await waitFor("the peer", async () => (await hook(session.page, "status")).notices
        .find((text) => /the file server is ready/.test(text)));
      const peer = (await hook(session.page, "status")).notices.find((text) => /the file server is ready/.test(text));
      assert.equal(peer, "the file server is ready: it serves the System 100.0 sources under /tree/");
      /* The session counts its boundaries from the checkpoint's, once the page has a status to read it from. */
      const start = Number(await waitFor("the run's status", async () => (await hook(session.page, "status")).run?.icount));
      const begin = Date.now();
      for (const piece of pieces(start)) {
        await waitFor(`boundary ${piece.at}`, async () => ((await icount(session.page)) >= piece.at || undefined),
          { timeout: 600_000, interval: 100 });
        for (const word of piece.words) await hook(session.page, "key", ...keyOf(word));
      }
      const served = await waitFor(`the fetch of ${LOADED.name}`, async () => (await packLines(session.page))
        .find((text) => text.startsWith(`release pack: entries ${LOADED.entry}-`) || text.startsWith(`release pack: entry ${LOADED.entry} `)),
      { timeout: 600_000, interval: 250 });
      /* The load reads the file after its fetch; ten million boundaries more see it through. */
      const after = (await icount(session.page)) + 10_000_000;
      await waitFor("the load's end", async () => ((await icount(session.page)) >= after || undefined),
        { timeout: 600_000, interval: 250 });
      const lines = await packLines(session.page);
      const requests = lines.map((text) => /, (\d+) bytes in (\d+) ms/.exec(text)).filter((m) => m !== null);
      t.diagnostic(`${lines.length} pack requests: ${lines.join("; ")}; ` +
        `${requests.reduce((sum, m) => sum + Number(m[1]), 0)} bytes; slowest ${Math.max(...requests.map((m) => Number(m[2])))} ms; ` +
        `${(await icount(session.page)) - start} boundaries in ${Date.now() - begin} ms`);
      assert.match(served, /^release pack: entries 261-\d+, \d+ bytes in \d+ ms$/);
      assert.equal(requests.length, lines.length, `every request succeeded: ${lines.join("; ")}`);
      assert.equal((await hook(session.page, "status")).failure, null);
      assert.deepEqual(session.errors, []);
      assert.deepEqual(session.offsite, [], "no request left 127.0.0.1");
    });
}
