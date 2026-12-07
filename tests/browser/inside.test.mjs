// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// The Monitor (the Inside view) in Chromium (docs/inside-view.md 5, 6, 9,
// 13). Layout: at 1600 by 900, 1920 by 1080 and 2560 by 1440 the rail
// stands right of the screen, the shift keys left of the screen and the
// command keys right of it, the rail overlapping neither, Expand (by its
// accessible name, from the keyboard) opens the view, and the screen's
// size is the same with the rail hidden, after which the screen has the
// focus, and a window resized across the threshold places it again
// without failing the page; at 1280 by 900 and at 375 by 667 there is no rail, Monitor (in
// the Menu sheet on the phone) opens the view over the console within the
// window, its tabs one row with their names, the screen's size unchanged,
// and Close gives the screen the focus. Running: the rail names a Lisp
// function within seconds of the start, inside messages arrive while it
// is shown and neither the rail, its instruments nor the screen moves as
// they do, the Microcode tab's map draws heat and its top routines are
// named from microcode 323's labels, the rail's map is whole or dropped
// whole, and once the rail is hidden no more messages arrive. The tab row
// moves with Home and Right through Microcode (Micro on a phone, its full
// name its accessible name), whose map lies within the view. With
// SCREENSHOTS set to a directory, the running page is saved there as
// monitor-*.png and the view as inside-*.png. The Lisp tab's listing
// follows a click on a function's row, or Enter on a focused row that
// keeps the focus as messages replace the rows, and, paused, draws the
// held line inverse.

import assert from "node:assert/strict";
import { join } from "node:path";
import { test } from "node:test";
import { hook, openPage, serve, skipReason, waitFor, whenRunning } from "./harness.mjs";

const WINDOWS = {
  "1600x900": { viewport: { width: 1600, height: 900 }, rail: true },
  "1920x1080": { viewport: { width: 1920, height: 1080 }, rail: true },
  "2560x1440": { viewport: { width: 2560, height: 1440 }, rail: true },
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
        assert.ok(shown.rail.left >= shown.screen.right, `the rail ${JSON.stringify(shown.rail)} stands right of the screen`);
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
      if (!options.isMobile) {
        /* With the rail or without, the shift keys stand left of the screen and the command keys between it and the rail. */
        assert.equal(shown.clusters.length, 2, "the clusters stand");
        const [shift, command] = shown.clusters;
        assert.ok(shift.left >= 0 && shift.right <= shown.screen.left,
          `the shift keys ${JSON.stringify(shift)} stand left of the screen, within the window`);
        assert.ok(command.left >= shown.screen.right && command.right <= (shown.rail?.left ?? width),
          `the command keys ${JSON.stringify(command)} stand right of the screen, ${rail ? "left of the rail" : "within the window"}`);
      }
      if (rail) {
        /* Expand, reached from the keyboard by its name, opens the view as the command bar's Monitor does. */
        const expand = page.getByRole("link", { name: "Expand the monitor" });
        assert.ok(await expand.evaluate((link) => link.tabIndex >= 0), "Expand is in the tab order");
        await expand.focus();
        await page.keyboard.press("Enter");
        await waitFor("Expand to open the view with the focus on its tab", async () =>
          (await page.evaluate(() => location.hash === "#inside" && document.getElementById("inside").checkVisibility() &&
            document.activeElement?.getAttribute("aria-selected") === "true")) || undefined, { timeout: 5_000 });
        await page.keyboard.press("Escape");
        assert.equal(await page.evaluate(() => location.hash), "", "Escape closes the view Expand opened");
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
      assert.deepEqual(view.tabs.map((tab) => tab.name), ["Lisp", "Microcode", "Registers", "Memory", "Speed"]);
      assert.equal(new Set(view.tabs.map((tab) => tab.top)).size, 1, "the tabs stand in one row");
      await waitFor("the focus on the selected tab", async () =>
        (await page.evaluate(() => document.activeElement?.getAttribute("aria-selected") === "true")) || undefined,
        { timeout: 5_000 });
      assert.match(view.panel, /^inside-tab-/);
      await page.keyboard.press("Home");
      await page.keyboard.press("ArrowRight");
      const micro = await page.evaluate(() => {
        const tab = document.activeElement;
        const box = document.getElementById("inside").getBoundingClientRect();
        const map = document.getElementById("micro-map").getBoundingClientRect();
        return { name: tab.textContent, label: tab.getAttribute("aria-label"), selected: tab.getAttribute("aria-selected"),
          shown: getComputedStyle(tab, "::after").content, map: map.toJSON(), box: box.toJSON(),
          scrollWidth: document.documentElement.scrollWidth };
      });
      assert.deepEqual([micro.name, micro.label, micro.selected], ["Microcode", "Microcode", "true"], "Right moves the selection");
      assert.equal(micro.shown, options.isMobile ? '"Micro"' : "none", "a phone shows the short label");
      assert.ok(micro.map.width >= 128 && micro.map.left >= micro.box.left && micro.map.right <= micro.box.right,
        `the map ${JSON.stringify(micro.map)} stands within the view ${JSON.stringify(micro.box)}`);
      assert.ok(micro.scrollWidth <= width, "the Microcode tab does not widen the page");
      await page.keyboard.press("ArrowRight");
      const regs = await page.evaluate(() => [document.activeElement.textContent, document.activeElement.getAttribute("aria-label"),
        document.activeElement.getAttribute("aria-selected"), getComputedStyle(document.activeElement, "::after").content]);
      assert.deepEqual(regs, ["Registers", "Registers", "true", options.isMobile ? '"Regs"' : "none"], "Right moves the selection on");
      await page.keyboard.press("ArrowRight");
      await page.keyboard.press("ArrowRight");
      assert.deepEqual(await page.evaluate(() => [document.activeElement.textContent,
        document.activeElement.getAttribute("aria-selected")]), ["Speed", "true"], "Right moves the selection past Memory");
      const row = await page.evaluate(() => {
        const tabs = [...document.querySelectorAll('#inside [role="tab"]')].map((tab) => tab.getBoundingClientRect());
        return { tops: new Set(tabs.map((b) => Math.round(b.top))).size, right: Math.max(...tabs.map((b) => b.right)) };
      });
      assert.equal(row.tops, 1, "the five tabs stand in one row");
      assert.ok(row.right <= width, `the tab row ends at ${row.right} in a ${width}px window`);
      assert.ok(sameSize((await measure(page)).screen, shown.screen), "the screen keeps its size under the view");
      await page.keyboard.press("Escape");
      const closed = await measure(page);
      assert.equal(await page.locator("#inside").isVisible(), false, "Escape closes the view");
      assert.equal(closed.focus, "screen", "closing gives the screen the focus");
      assert.ok(sameSize(closed.screen, shown.screen), "the screen keeps its size after the view");
    });
}

for (const name of ["1600x900", "1920x1080", "2560x1440"]) {
  const { rail: _, ...options } = WINDOWS[name];
  test(`chromium at ${name}: the rail names a running function within seconds, and hidden it stops the sampling`,
    { skip: skipReason("chromium"), timeout: 180_000 }, async (t) => {
      const { page, close } = await opened(options);
      t.after(close);
      /* The rail, each instrument and the screen as they stand before the first reading: empty, which no reading may change. */
      const geometry = () => page.evaluate(() => JSON.stringify(["rail", "screen", "rig"].map((id) => document.getElementById(id))
        .concat([...document.querySelectorAll("#rail > *")])
        .map((element) => { const { left, top, width, height } = element.getBoundingClientRect(); return [left, top, width, height]; })));
      const still = await geometry();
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
      /* The rail, each instrument and the screen hold still while messages redraw them. */
      assert.equal(await geometry(), still, "nothing has moved since before the first reading");
      const [, screen] = JSON.parse(still);
      t.diagnostic(`the screen is ${screen[2].toFixed(1)} by ${screen[3].toFixed(1)} CSS px at ${name}`);
      for (let n = 0, seen = during.messages; n < 6; n++) {
        seen = await waitFor("another inside message", async () => {
          const messages = (await hook(page, "status")).inside.messages;
          return messages > seen ? messages : undefined;
        }, { timeout: 5_000 });
        await page.evaluate(() => new Promise(requestAnimationFrame));
        assert.equal(await geometry(), still, `nothing moves after message ${seen}`);
      }
      /* Let the sparkline and the figure fill before the picture. */
      await waitFor("the speed figure", async () => ((await page.textContent("#rail-figure")).startsWith("--") ? undefined : true),
        { timeout: 15_000 });
      await waitFor("a segment of the sparkline", async () =>
        ((await page.getAttribute("#rail-spark .line", "d")) ?? "").includes("L") ? true : undefined, { timeout: 15_000 });
      if (process.env.SCREENSHOTS !== undefined) {
        await page.screenshot({ path: join(process.env.SCREENSHOTS, `monitor-${name}.png`) });
        for (const tab of ["lisp", "speed"]) {
          await page.click(`#rail button[data-tab="${tab}"]`);
          await page.waitForTimeout(1_000);
          await page.screenshot({ path: join(process.env.SCREENSHOTS, `inside-view-${tab}-${name}.png`) });
          await page.keyboard.press("Escape");
        }
      }

      /*
       * The rail's map is whole within the rail, or dropped whole when the rail is too short for it; measured before
       * anything is clicked, since a click scrolls its target into view, and the rail must not have scrolled.
       */
      const railMap = await page.evaluate(() => {
        const element = document.getElementById("rail");
        const rail = element.getBoundingClientRect();
        const instrument = document.querySelector('#rail button[data-tab="microcode"]').getBoundingClientRect();
        return { rail: rail.toJSON(), instrument: instrument.toJSON(), scrolled: element.scrollTop + element.scrollLeft,
          top: document.getElementById("rail-micro-top").textContent };
      });
      assert.equal(railMap.scrolled, 0, "the rail is not scrolled");
      const whole = railMap.instrument.top >= railMap.rail.top && railMap.instrument.bottom <= railMap.rail.bottom &&
        railMap.instrument.right <= railMap.rail.right;
      assert.ok(whole || railMap.instrument.left >= railMap.rail.right, `the rail's map ${JSON.stringify(railMap)} is cut`);
      if (whole) assert.notEqual(railMap.top, "", "the rail's map names its heaviest routine");

      /* The Microcode tab: the map draws heat and the top routines are named from the labels. */
      await page.evaluate(() => { location.hash = "#inside"; });
      await page.click("#inside-tab-microcode");
      const drawn = await waitFor("the map's heat and named routines", async () => {
        const state = await page.evaluate(() => {
          const canvas = document.getElementById("micro-map");
          const pixels = canvas.getContext("2d").getImageData(0, 0, canvas.width, canvas.height).data;
          let heated = 0;
          for (let n = 0; n < pixels.length; n += 4) if (pixels[n] !== 0xf6 || pixels[n + 1] !== 0xf4) heated++;
          const names = [...document.querySelectorAll("#micro-routines td.name")].map((td) => td.textContent);
          return { heated, names, label: canvas.getAttribute("aria-label"), note: document.getElementById("micro-names").textContent };
        });
        return state.heated > 0 && state.names.length >= 3 && !/^\d{5}/.test(state.names[0]) ? state : undefined;
      }, { timeout: 15_000 });
      assert.ok(drawn.names.slice(0, 3).every((name) => /^[\x21-\x7e]+$/.test(name)), JSON.stringify(drawn));
      assert.match(drawn.label, /heaviest /);
      assert.match(drawn.note, /microcode 323/);

      /*
       * The words T1 leaves to the emulator (docs/inside-view.md 7.2): once T1's module is offered and its compiled words
       * are checked, the caption counts the compiled words, the list names the rest, and the map outlines them.
       */
      const [count, list] = await waitFor("the compiled words", () => page.evaluate(() => {
        const note = document.getElementById("micro-tier-note");
        const names = document.getElementById("micro-tier-list");
        return note.hidden || names.hidden ? undefined : [note.textContent, names.textContent];
      }), { timeout: 60_000 });
      const compiled = Number(/^T1 compiles (\d+) of 16384 words\.$/.exec(count)?.[1]);
      const declined = Number(/^Run by the emulator: (\d+) words?: /.exec(list)?.[1]);
      assert.ok(compiled > 0 && declined > 0, `${count} / ${list}`);
      assert.equal(compiled + declined, 16384, "the compiled and the declined words are the whole control store");
      const outlined = await page.evaluate(() => {
        const map = document.getElementById("micro-map").getBoundingClientRect();
        return Array.from(document.querySelectorAll("#micro-marks span"), (mark) => {
          const box = mark.getBoundingClientRect();
          return { inside: box.left >= map.left - 1 && box.right <= map.right + 1 && box.top >= map.top - 1 && box.bottom <= map.bottom + 1,
            width: box.width, outline: getComputedStyle(mark).outlineWidth };
        });
      });
      assert.equal(outlined.length, Math.min(declined, 32), "the map outlines each listed word");
      assert.ok(outlined.every((m) => m.inside && m.width > 0 && m.outline === "1px"), JSON.stringify(outlined));
      assert.match(await page.getAttribute("#micro-map", "aria-label"), new RegExp(`the ${declined} words the emulator runs are outlined`));
      await page.hover("#micro-map", { position: { x: 120, y: 60 } });
      assert.match(await page.textContent("#micro-readout"), /^[0-7]{5} .*(compiled by T1|run by the emulator)$/);
      if (process.env.SCREENSHOTS !== undefined && name === "1920x1080") {
        await page.waitForTimeout(1_000);
        await page.screenshot({ path: join(process.env.SCREENSHOTS, `inside-micro-declined-${name}.png`) });
      }
      if (process.env.SCREENSHOTS !== undefined) {
        await page.hover("#micro-map", { position: { x: 120, y: 60 } });
        await page.waitForTimeout(1_000);
        await page.screenshot({ path: join(process.env.SCREENSHOTS, `inside-micro-${name}.png`) });
        await page.locator("#micro-routines button").first().click();
        await page.waitForTimeout(500);
        await page.screenshot({ path: join(process.env.SCREENSHOTS, `inside-micro-selected-${name}.png`) });
        if (name === "1920x1080") {
          /* 1280 by 900: no rail, and the narrowest window here where the routines still sit beside the map. */
          await page.setViewportSize({ width: 1280, height: 900 });
          await page.waitForTimeout(1_000);
          await page.screenshot({ path: join(process.env.SCREENSHOTS, "inside-micro-1280x900.png") });
          await page.setViewportSize(options.viewport);
        }
      }
      await page.keyboard.press("Escape");

      await page.click("#rail-hide");
      /* A message already posted may still arrive; then none for two of the watch's intervals and more. */
      await page.waitForTimeout(500);
      const hidden = (await hook(page, "status")).inside;
      await page.waitForTimeout(1_500);
      assert.equal((await hook(page, "status")).inside.messages, hidden.messages, "no message arrives once nothing is shown");
    });
}

/*
 * The Registers and Memory tabs on the running shipped machine: both boards
 * fill, the collector reads off with Type it offered and enabled, the regions
 * are drawn, the rail's lamp reads "GC off", and nothing widens the page.
 */
for (const name of ["1280x900", "1920x1080", "375x667"]) {
  const { rail, ...options } = WINDOWS[name];
  const { width } = options.viewport;
  test(`chromium at ${name}: the Registers, Memory and Lisp tabs draw the running machine`,
    { skip: skipReason("chromium"), timeout: 180_000 }, async (t) => {
      const { page, close } = await opened(options);
      t.after(close);
      await whenRunning(page);
      await page.evaluate(() => { location.hash = "#inside"; });
      await page.click("#inside-tab-registers");
      const boards = await waitFor("both boards", async () => {
        const state = await page.evaluate(() => ({
          macro: [...document.querySelectorAll("#regs-macro .register .name")].map((e) => e.textContent),
          processor: [...document.querySelectorAll("#regs-processor .register .value")].map((e) => e.textContent),
          stack: document.querySelectorAll("#regs-stack li").length,
          scrollWidth: document.documentElement.scrollWidth,
        }));
        return state.macro.length === 8 && state.processor.length === 9 ? state : undefined;
      }, { timeout: 15_000 });
      assert.equal(boards.macro[0], "LC");
      assert.ok(boards.processor.every((v) => /^[0-7]+$/.test(v)), `values are octal: ${boards.processor}`);
      assert.equal(boards.stack, 32);
      assert.ok(boards.scrollWidth <= width, "the Registers tab does not widen the page");
      if (process.env.SCREENSHOTS !== undefined) {
        await page.waitForTimeout(1_500);
        await page.screenshot({ path: join(process.env.SCREENSHOTS, `inside-regs-${name}.png`) });
      }

      await page.click("#inside-tab-memory");
      const memory = await waitFor("the collector's line and the regions", async () => {
        const state = await page.evaluate(() => ({
          state: document.getElementById("gc-state").textContent,
          offered: document.getElementById("gc-offer").offsetParent !== null,
          enabled: !document.getElementById("gc-type").disabled,
          regions: document.querySelectorAll("#memory-regions .region").length,
          spaces: [...document.querySelectorAll("#memory-spaces tr")].map((tr) => tr.textContent),
          rail: document.getElementById("rail-gc-text").textContent,
          scrollWidth: document.documentElement.scrollWidth,
          areas: [...document.querySelectorAll("#memory-regions .area-name")].map((e) => e.textContent),
          legend: [...document.querySelectorAll("#memory-page-legend li")].map((li) => li.textContent),
          map: [document.getElementById("memory-page-map").width, document.getElementById("memory-page-map").height],
        }));
        return state.state === "GC off" && state.regions > 0 && state.legend.length > 0 ? state : undefined;
      }, { timeout: 15_000 });
      assert.ok(memory.offered && memory.enabled, "Type it is offered while the collector is off");
      assert.ok(memory.regions > 100, `${memory.regions} regions drawn`);
      /* The checkpoint's area names are not resident: the release band's table names them (the note, 4a). */
      assert.ok(memory.areas.includes("WORKING-STORAGE-AREA") && memory.areas.includes("RESIDENT-SYMBOL-AREA"), JSON.stringify(memory.areas));
      assert.ok(memory.areas.every((a) => /^[\x20-\x7e]{1,64}$/.test(a)), JSON.stringify(memory.areas));
      /* The legend counts every frame of the checkpoint's 8,192 once, dirty ones apart; the map has a cell for each. */
      const frames = memory.legend.filter((t) => /^[a-z ]+ [\d,]+$/.test(t) && !t.startsWith("dirty"))
        .reduce((sum, t) => sum + Number(t.replace(/^.* /, "").replaceAll(",", "")), 0);
      assert.equal(frames, 8192, JSON.stringify(memory.legend));
      assert.ok(memory.legend.some((t) => /^normal \d/.test(t)) && memory.legend.some((t) => /^flushable \d/.test(t)), JSON.stringify(memory.legend));
      assert.deepEqual(memory.map, [256, 128]);
      assert.ok(memory.spaces.some((s) => s.startsWith("static")), JSON.stringify(memory.spaces));
      assert.equal(memory.rail, rail ? "GC off" : memory.rail);
      assert.ok(memory.scrollWidth <= width, "the Memory tab does not widen the page");
      if (process.env.SCREENSHOTS !== undefined) {
        await page.waitForTimeout(3_000);
        await page.screenshot({ path: join(process.env.SCREENSHOTS, `inside-memory-${name}.png`) });
        await page.evaluate(() => document.getElementById("inside").scrollTo(0, 10_000));
        await page.waitForTimeout(300);
        await page.screenshot({ path: join(process.env.SCREENSHOTS, `inside-memory-graphs-${name}.png`) });
      }

      /* The table and the listing fit the panel's width, side by side or one under the other, with no sideways scroll. */
      await page.click("#inside-tab-lisp");
      const lisp = await waitFor("the listing's lines", async () => {
        const state = await page.evaluate(() => {
          const panel = document.getElementById("inside");
          return { lines: document.querySelectorAll("#inside-listing-rows tr").length,
            scrollWidth: document.documentElement.scrollWidth, panel: [panel.scrollWidth, panel.clientWidth] };
        });
        return state.lines > 0 ? state : undefined;
      }, { timeout: 15_000 });
      assert.ok(lisp.scrollWidth <= width && lisp.panel[0] <= lisp.panel[1], `the Lisp tab scrolls sideways: ${JSON.stringify(lisp)}`);
    });
}

/*
 * The Lisp tab's listing on the running shipped machine (docs/inside-view.md
 * 7.1): it lists the heaviest FEF; a click on another FEF's row pins the
 * listing to it; the pin's button releases it; a focused row keeps the
 * focus across messages and Enter pins it; and a machine paused while
 * the tab is open lists the function it is held in with the line it stands
 * at drawn inverse. A pause whose last slice was not sampled has no such
 * line, so the test continues and pauses again, a few times at most.
 */
test("chromium at 1920x1080: a click or Enter on a function lists it, and a paused machine's line is drawn inverse",
  { skip: skipReason("chromium"), timeout: 240_000 }, async (t) => {
    const { rail: _, ...options } = WINDOWS["1920x1080"];
    const { page, close } = await opened(options);
    t.after(close);
    await whenRunning(page);
    await page.evaluate(() => { location.hash = "#inside"; });
    await page.click("#inside-tab-lisp");
    const listing = () => page.evaluate(() => ({
      title: document.getElementById("inside-listing-title").textContent,
      pinned: !document.getElementById("inside-listing-pin").hidden,
      lines: [...document.querySelectorAll("#inside-listing-rows tr")].map((tr) => tr.querySelector(".line").textContent),
      at: [...document.querySelectorAll("#inside-listing-rows tr.at")].map((tr) => ({
        text: tr.querySelector(".line").textContent, current: tr.getAttribute("aria-current"),
        colour: getComputedStyle(tr.querySelector(".line")).color,
        background: getComputedStyle(tr.querySelector(".line")).backgroundColor })),
      scrollWidth: document.documentElement.scrollWidth,
    }));
    const first = await waitFor("a listing", async () => {
      const state = await listing();
      return state.lines.length > 0 ? state : undefined;
    }, { timeout: 30_000 });
    assert.match(first.title, /^Listing of /);
    assert.ok(first.lines.every((line) => /^[0-7]+ {2}\S/.test(line)), JSON.stringify(first.lines.slice(0, 5)));
    assert.ok(first.scrollWidth <= 1920, "the listing does not widen the page");

    /* A FEF's row other than the one listed: a click pins the listing to it. */
    const row = await waitFor("a second FEF's row", async () => page.evaluate((title) => {
      const rows = [...document.querySelectorAll("#inside-functions tr[data-address]")]
        .filter((tr) => tr.querySelector(".kind").textContent === "fef-pointer" && tr.dataset.name !== undefined);
      const other = rows.find((tr) => title !== `Listing of ${tr.dataset.name}`);
      return other === undefined ? undefined : { address: other.dataset.address, name: other.dataset.name };
    }, first.title), { timeout: 30_000 });
    await page.click(`#inside-functions tr[data-address="${row.address}"]`);
    const pinned = await waitFor("the pinned listing", async () => {
      const state = await listing();
      return state.pinned && state.title === `Listing of ${row.name}` && state.lines.length > 0 ? state : undefined;
    }, { timeout: 10_000 });
    assert.ok(pinned.lines.length > 0);
    await page.click("#inside-listing-pin");
    assert.equal((await listing()).pinned, false, "the pin's button releases it");

    /*
     * A focused row keeps the focus while messages replace the rows, and
     * Enter pins the listing to its function. The row is the heaviest FEF
     * not listed, so it stays in the table over the second this takes.
     */
    const focused = await waitFor("a FEF's row to focus", async () => page.evaluate((title) => {
      const other = [...document.querySelectorAll("#inside-functions tr[data-address]")]
        .find((tr) => tr.dataset.name !== undefined && title !== `Listing of ${tr.dataset.name}`);
      if (other === undefined) return undefined;
      other.focus();
      window.replacedRows = 0;
      new MutationObserver(() => { window.replacedRows++; })
        .observe(document.getElementById("inside-functions"), { childList: true });
      return { address: other.dataset.address, name: other.dataset.name };
    }, (await listing()).title), { timeout: 30_000 });
    await waitFor("several messages to replace the rows", async () =>
      page.evaluate(() => window.replacedRows >= 4 ? true : undefined), { timeout: 10_000 });
    const holder = await page.evaluate(() => {
      const active = document.activeElement;
      return active?.parentElement?.id === "inside-functions" ? active.dataset.address : null;
    });
    assert.equal(holder, focused.address, "the focus stays on the function's row");
    await page.keyboard.press("Enter");
    await waitFor("Enter to pin the listing", async () => {
      const state = await listing();
      return state.pinned && state.title === `Listing of ${focused.name}` ? true : undefined;
    }, { timeout: 10_000 });
    await page.click("#inside-listing-pin");

    let held;
    for (let attempt = 0; attempt < 5 && held === undefined; attempt++) {
      await page.evaluate(() => document.getElementById("pause").click());
      await waitFor("Pause to read Continue", async () =>
        (await page.textContent("#pause")) === "Continue" ? true : undefined, { timeout: 120_000 });
      held = await waitFor("the held line", async () => {
        const state = await listing();
        return state.at.length === 1 ? state : undefined;
      }, { timeout: 5_000 }).catch(() => undefined);
      if (held === undefined) {
        await page.evaluate(() => document.getElementById("pause").click());
        await waitFor("Continue to read Pause", async () =>
          (await page.textContent("#pause")) === "Pause" ? true : undefined, { timeout: 30_000 });
        await page.waitForTimeout(1_000);
      }
    }
    assert.ok(held !== undefined, "a paused machine's listing marks the line it stands at");
    const [line] = held.at;
    assert.equal(line.current, "true");
    assert.notEqual(line.colour, line.background, "the held line is drawn inverse");
    assert.ok(held.lines.includes(line.text));
    if (process.env.SCREENSHOTS !== undefined)
      await page.screenshot({ path: join(process.env.SCREENSHOTS, "inside-listing-1920x1080.png") });
  });
