// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// The page switch (docs/design-ucode-compiler.md 7, 11): the page loads
// T1's module beside the running machine, which then retires steps in
// compiled code; a page whose URL carries tier=0 loads none and runs T0
// alone, retiring no step in compiled code.

import assert from "node:assert/strict";
import { test } from "node:test";
import { BROWSERS, hook, openPage, serve, skipReason, whenRunning, waitFor } from "./harness.mjs";

/* Steps a machine must run past its start before a tier=0 page's count of compiled steps is read. */
const RUN_STEPS = 20_000_000n;

const notUsed = (status) => status.notices.filter((text) => /compiled microcode is not used/.test(text));

for (const name of BROWSERS) {
  test(`${name}: the page offers T1's module, which then retires steps in compiled code`,
    { skip: skipReason(name), timeout: 300_000 }, async (t) => {
      const server = await serve();
      t.after(() => server.close());
      const session = await openPage(name, server.origin);
      t.after(() => session.close());
      const { page } = session;
      await whenRunning(page);
      const status = await waitFor("the compiled microcode to retire steps", async () => {
        const s = await hook(page, "status");
        assert.deepEqual(notUsed(s), []);
        return s.tier === 1 && BigInt(s.run?.compiledSteps ?? "0") > 0n ? s : undefined;
      });
      assert.equal(status.phase, "running");
      assert.deepEqual(session.errors, []);
      assert.deepEqual(session.offsite, [], "no request left 127.0.0.1");
    });

  test(`${name}: a page whose URL carries tier=0 runs the emulator alone`,
    { skip: skipReason(name), timeout: 300_000 }, async (t) => {
      const server = await serve();
      t.after(() => server.close());
      const session = await openPage(name, server.origin, {}, { query: "&tier=0" });
      t.after(() => session.close());
      const { page } = session;
      const started = BigInt((await whenRunning(page)).run?.steps ?? "0");
      const status = await waitFor(`the machine to run ${RUN_STEPS} steps`, async () => {
        const s = await hook(page, "status");
        return BigInt(s.run?.steps ?? "0") >= started + RUN_STEPS ? s : undefined;
      }, { timeout: 120_000 });
      assert.equal(status.phase, "running");
      assert.equal(status.tier, 0);
      assert.equal(status.run?.compiledSteps, "0");
      assert.deepEqual(notUsed(status), []);
      assert.deepEqual(session.errors, []);
    });
}
