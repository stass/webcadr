// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// The show-offs: the demos the page offers, in one table read by both the
// Help panel's tour (web/tour.ts makes its Show-offs section from it) and
// the Demos panel (web/help.ts renderDemos, whose Run button types a demo's
// form). The entries are docs/things-to-try.md's Show-offs items, in its
// order and with its titles; tests/web/help.test.mjs checks them against
// the doc. A demo's stop is given only where the doc records one.

import type { Part } from "./tour.ts";

export interface Demo {
  /* The doc's item title. */
  title: string;
  /* What Run types: a whole form, which the Listener reads at its closing parenthesis, so no RETURN. */
  form: string;
  /* What to do after typing the form (a key to press, a setup step), said after it; it ends without a full stop. */
  then?: Part[];
  /* What you see. */
  shows: string;
  /* How to stop it, where the doc records one. */
  stop?: Part[];
  /* The worlds (by manifest name) whose disks the demo is written for; absent, every world's (web/tour.ts). */
  worlds?: readonly string[];
}

export const DEMOS: readonly Demo[] = [
  { title: "Draw on the screen", form: "(send terminal-io ':draw-circle 500 600 150)",
    shows: "A circle on the Listener, drawn by the window system's graphics." },
  { title: "Qix", form: "(hacks:qix)", worlds: ["100"],
    shows: "A bundle of lines sweeps and bounces across the Listener, drawn with XOR.", stop: ["Any key stops it."] },
  /* System 304's world does not have the demos loaded: the form loads them first, which takes a few seconds. */
  { title: "Qix", form: "(progn (load \"SYS: DEMO; HAKDEF\") (load \"SYS: DEMO; QIX\") (hacks:qix))", worlds: ["304"],
    shows: "After a few seconds of loading, a bundle of lines sweeps and bounces across the Listener, drawn with XOR.",
    stop: ["Any key stops it."] },
  /* System 304 lacks ODDP, which the demo calls: once loaded, it stops in the debugger. */
  { title: "Munching squares", form: "(hacks:munch)", worlds: ["100"],
    shows: "The Munching Squares window draws the classic XOR pattern, with a large numeral and switch glyphs." },
  /* On System 304, once loaded, the worm's window stays blank. */
  { title: "The worm", form: "(hacks:worm)", then: [", then press ", { key: "P" }], worlds: ["100"],
    shows: "Gosper and Holloway's fractal, and worms crawling over it.",
    stop: ["Any key stops them; ", { key: "Abort" }, " leaves."] },
  /* On System 304, with HAKDEF loaded, the menu holds only Quit. */
  { title: "The demo menu", form: "(hacks:demo)", then: [" (after a cold boot, ", { type: "(si:setup-cpt)" }, " first)"],
    worlds: ["100"],
    shows: "A menu of every demo (Qix, Worm, Life, Escher, Rotate and more): point at one and click the left " +
      "button. Not every demo runs: some stop the machine at an operation the emulator does not implement." },
];

/* The demos the world's disk runs, in order. */
export const demosFor = (world: string): Demo[] => DEMOS.filter((demo) => demo.worlds?.includes(world) ?? true);

/* Parts as plain text: a typed form as its text, a key as its name. */
export const partsText = (parts: readonly Part[]) =>
  parts.map((part) => typeof part === "string" ? part : "key" in part ? part.key : part.type).join("");

/* The notice the page shows once Run typed demo: how to stop it, or nothing where the doc records no way. */
export const runNotice = (demo: Demo) => demo.stop === undefined ? undefined : `${demo.title}: ${partsText(demo.stop)}`;
