// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// The G3 workload subset in a browser (plan.md S5.7b): from the shipped
// Listener checkpoint, the page evaluates a form at the Listener, defines,
// compiles and calls a function, takes an error into the debugger and
// aborts out of it, and selects Zmacs and the Listener again through the
// window system. The first two steps type through the browser's own
// keyboard events (Playwright's, with the screen focused), so the page's
// map from KeyboardEvent.code to Space Cadet keys is checked end to end:
// a Shift held while the screen loses focus is released in the guest (the
// letters after it echo unshifted), letters, a space and digits echo, and
// Backspace rubs them out. The rest type through the page's test hook. After each step the screen above
// the who-line must be exactly what lm boot
// (T0, native, deterministic time) shows after the same key words from
// the same checkpoint. The who-line is left out because it shows the time
// of day, which in the browser follows the host's clock (design.md 8.2).
// The rest does not depend on when a key arrived, except for the blinking
// cursor, so the test polls until the browser's blinker is in the phase
// the native screen caught.
//
// G3's forced collection, local files, DISK-SAVE and reboot are not in the
// subset: the page has no file peer, and the S4.3 collection session
// alone runs about 130,000,000 boundaries, minutes at the browser's T0
// speed.

import assert from "node:assert/strict";
import { execFile } from "node:child_process";
import { createHash } from "node:crypto";
import { existsSync } from "node:fs";
import { mkdtemp, readFile, rm, writeFile } from "node:fs/promises";
import { join, resolve } from "node:path";
import { after, before, test } from "node:test";
import { promisify } from "node:util";
import { gunzipSync } from "node:zlib";
import { CADET_KEYS } from "../../web/cadet-keys.ts";
import { RELEASE_BIT } from "../../web/keymap.ts";
import { BROWSERS, hook, LISTENER, openPage, serve, skipReason, startRelease, waitFor, WEB_BUILD } from "./harness.mjs";

const ROOT = resolve(import.meta.dirname, "../..");
const LM = resolve(ROOT, process.env.LM ?? "build/native/lm");
const PROM = join(ROOT, "tests/fixtures/100/microload/promh.mcr");

/* The who-line: the screen's rows from here down, a rule and the line with the clock. */
const WHO_LINE_TOP = 938;

/*
 * The keys that type text: a lowercase letter (the key named by its
 * letter, alone or before a slash and its Greek letter, as "L/lambda"), a
 * digit, a parenthesis, a space or a newline.
 */
const DIGITS = ["Zero", "One", "Two", "Three", "Four", "Five", "Six", "Seven", "Eight", "Nine"];
const CHARACTER_KEYS = new Map([
  ...[...CADET_KEYS.keys()].filter((name) => /^[A-Z](\/|$)/.test(name)).map((name) => [name[0].toLowerCase(), name]),
  ...DIGITS.map((name, digit) => [String(digit), name]),
  ["(", "Open parenthesis"], [")", "Close parenthesis"], [" ", "Space"], ["\n", "Return"],
]);
const typed = (text) => [...text].map((c) => CHARACTER_KEYS.get(c) ?? assert.fail(`no key types ${JSON.stringify(c)}`));

/*
 * The workload, in order: each step's Space Cadet keys, pressed and
 * released one after another, and the boundaries the native run allows
 * after its last key before it takes the screen, ample for the answer to
 * be complete. A step with browser types in the browser with the
 * browser's own key events, which the page must send to the guest as
 * the step's keys; any other step types its keys through the hook.
 */
const STEPS = [
  { name: "Shift released by focus loss, then letters, a space and digits typed with the browser's keyboard",
    keys: ["Left Shift", ...typed("lisp 42")], browser: async (page) => {
      await page.focus("#screen");
      await page.keyboard.down("ShiftLeft");
      await page.focus("#cold-boot");
      await page.keyboard.up("ShiftLeft");
      await pressCodes(page, ["KeyL", "KeyI", "KeyS", "KeyP", "Space", "Digit4", "Digit2"]);
    }, settle: 2_000_000 },
  { name: "the line rubbed out with Backspace", keys: Array(7).fill("rubout"),
    browser: (page) => pressCodes(page, Array(7).fill("Backspace")), settle: 2_000_000 },
  { name: "a form evaluated at the Listener", keys: typed("(list 4 2)\n"), settle: 2_000_000 },
  { name: "a function defined", keys: typed("(defun two (x) (list x x))\n"), settle: 2_000_000 },
  { name: "the function compiled", keys: typed("(compile (quote two))\n"), settle: 2_000_000 },
  { name: "the compiled function called", keys: typed("(two 12)\n"), settle: 2_000_000 },
  { name: "an error, and the question whether to enter the debugger", keys: typed("(car 5)\n"), settle: 2_000_000 },
  { name: "the debugger entered", keys: typed("y"), settle: 2_000_000 },
  { name: "the debugger aborted back to the Listener", keys: ["Abort"], settle: 2_000_000 },
  { name: "Zmacs selected through the window system (System E)", keys: ["system", "E"], settle: 3_000_000 },
  { name: "the Listener selected again (System L)", keys: ["system", "L/lambda"], settle: 2_000_000 },
];

/* Focuses the screen and presses and releases each key named by its KeyboardEvent code in turn. */
async function pressCodes(page, codes) {
  await page.focus("#screen");
  for (const code of codes) await page.keyboard.press(code);
}

/* Each step's first key's boundary and its screen's boundary, after the checkpoint's. */
const SCHEDULE = STEPS.reduce((list, step) => {
  const start = (list.at(-1)?.screen ?? LISTENER.boundary) + 1_000;
  return [...list, { start, screen: start + 2 * step.keys.length + step.settle }];
}, []);

/*
 * The checkpoint's own log up to its boundary (its header and the date
 * typed at the cold boot's prompt): a state image carries its place in
 * the log it ran, so lm boot takes only a log that begins with it.
 */
const CHECKPOINT_LOG = (await readFile(join(ROOT, LISTENER.events), "latin1")).split("\n")
  .filter((line) => line.startsWith("#") || (line !== "" && Number(line.split(" ")[0]) < LISTENER.boundary));

/* lm boot's event log for the whole workload: each key's press word at one boundary and its release word at the next. */
const EVENT_LOG = [
  ...CHECKPOINT_LOG,
  ...STEPS.flatMap((step, i) => step.keys.flatMap((name, k) => {
    const word = CADET_KEYS.get(name) ?? assert.fail(`no Space Cadet key is named ${name}`);
    const at = SCHEDULE[i].start + 2 * k;
    return [`${at} key ${word.toString(8)}`, `${at + 1} key ${(word | RELEASE_BIT).toString(8)}`];
  })),
].join("\n") + "\n";

/* SHA-256 of a plain PBM's pixels in the rows above the who-line, as the hook's rowsDigest(0, WHO_LINE_TOP) takes them. */
const aboveWhoLine = (pbm) => {
  const [magic, size, ...lines] = pbm.split("\n");
  assert.deepEqual([magic, size], ["P1", "768 963"]);
  return createHash("sha256").update(lines.join("").slice(0, WHO_LINE_TOP * 768)).digest("hex");
};

const nativeSkip = existsSync(LM) ? undefined : `no lm at ${LM}: run make native`;
const runs = nativeSkip === undefined && BROWSERS.some((name) => skipReason(name) === undefined);

/*
 * The native screens above the who-line: the checkpoint's, then each
 * step's. lm boot runs once per screen, each run loading the state the
 * one before saved (the first, the checkpoint) and stopping at its
 * screen's boundary, so the workload runs once, one run after another,
 * over one copy of the disk. Each screen is a promise, so the browser
 * plays a step as soon as its screen exists.
 */
let screens = [];
let work;
before(async () => {
  if (!runs) return;
  work = await mkdtemp(join(resolve(WEB_BUILD, ".."), "browser-g3-"));
  const [disk, events] = [join(work, "disk.img"), join(work, "workload.events")];
  await writeFile(disk, gunzipSync(await readFile(join(WEB_BUILD, "assets/disk-sys-100-0.img.gz"))));
  await writeFile(events, EVENT_LOG);
  let chain = Promise.resolve();
  screens = [LISTENER.boundary + 1, ...SCHEDULE.map((step) => step.screen)].map((boundary, j) => {
    const from = j === 0 ? join(WEB_BUILD, "assets", LISTENER.file) : join(work, `${j - 1}.state`);
    const [state, screen] = [join(work, `${j}.state`), join(work, `${j}.pbm`)];
    chain = chain.then(async () => {
      const { stdout } = await promisify(execFile)(LM, ["boot", "--load-state", from, "--events", events,
        "--boundaries", String(boundary), "--steps", String(boundary * 64), "--save-state", state, "--screen", screen,
        PROM, disk], { timeout: 600_000 });
      /* lm boot succeeds on an exhausted step budget too; only a run that reached its boundary has the screen. */
      assert.match(stdout, /^stop BOUNDARY\b/m, `lm boot to boundary ${boundary}: ${stdout}`);
      return aboveWhoLine(await readFile(screen, "latin1"));
    });
    /* A failure reaches the test awaiting this screen, and is not also reported as unhandled. */
    chain.catch(() => undefined);
    return chain;
  });
});
after(async () => {
  await Promise.allSettled(screens);
  if (work !== undefined && process.env.KEEP_WORK === undefined) await rm(work, { recursive: true, force: true });
});

/* Polls the page until its screen above the who-line has digest; returns the milliseconds that took. */
async function reach(page, what, digest) {
  const start = Date.now();
  await waitFor(what, async () => (await hook(page, "rowsDigest", 0, WHO_LINE_TOP)) === digest || undefined,
    { timeout: 120_000, interval: 100 });
  return Date.now() - start;
}

for (const name of BROWSERS) {
  test(`${name}: the G3 workload subset leaves the screen above the who-line as lm boot does`,
    { skip: skipReason(name) ?? nativeSkip, timeout: 900_000 }, async (t) => {
      const server = await serve();
      t.after(() => server.close());
      const session = await openPage(name, server.origin);
      t.after(() => session.close());
      const started = await startRelease(session.page);
      assert.ok(started.notices.some((text) => /starts from the shipped Listener checkpoint/.test(text)), started.notices.join("; "));
      await reach(session.page, "the checkpoint's screen", await screens[0]);
      for (const [i, step] of STEPS.entries()) {
        const [shown, next] = [await screens[i], await screens[i + 1]];
        assert.notEqual(next, shown, `${step.name}: the step changes the native screen`);
        if (step.browser !== undefined) {
          await step.browser(session.page);
        } else {
          for (const key of step.keys) {
            await hook(session.page, "key", key, true);
            await hook(session.page, "key", key, false);
          }
        }
        t.diagnostic(`${step.name}: ${await reach(session.page, step.name, next)} ms`);
      }
      assert.equal((await hook(session.page, "status")).failure, null);
      assert.deepEqual(session.errors, []);
      assert.deepEqual(session.offsite, [], "no request left 127.0.0.1");
    });
}
