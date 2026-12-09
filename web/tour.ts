// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// The Help panel's content (web/help.ts): the tour of docs/things-to-try.md,
// which stays its source of truth and holds where each behaviour comes
// from. This is the same tour, shortened for the page: each item's title
// as the doc has it, what to type or press, and what you see.
// tests/web/help.test.mjs checks it against the doc: every item title in
// order, every typed form in the doc, and the Keys table row for row.
// The Show-offs section comes from web/demos.ts, which the Demos panel
// shares.
//
// The tour is written for the release disks of every world the page
// offers (docs/worlds.md 3.6). Paths are logical, SYS: DEMO; and the
// like, which each world's site translates to its own tree. An item that
// says something true of one world only names the worlds it is written
// for, and a world shows only its own items (tourFor); where the worlds
// differ, each has its own item under the same title.

import { type Demo, DEMOS } from "./demos.ts";

/* Text typed into the machine; enter adds a RETURN after it, only where the doc's item has one. */
export interface Typed { type: string; enter?: true }
/* A key or chord pressed, named as the page's keycaps and the doc name it. */
export interface Pressed { key: string }
/* A passage of an item: plain words, text to type, or a key to press. */
export type Part = string | Typed | Pressed;

export interface TourItem {
  title: string;
  /* What to type or press. */
  steps: Part[];
  /* What you see. */
  see: Part[];
  /* The worlds (by manifest name) whose disks the item is written for; absent, every world's. */
  worlds?: readonly string[];
}

export interface TourSection { title: string; items: TourItem[] }

/* One row of the doc's Keys table: the key, its keycap on the page, the PC key that presses it (if any), and what it does. */
export interface KeyRow { key: string; keycap: string; pc: string; does: string }

/* The characters the page types for typed: its text, then a RETURN when its item has one. */
export const typedText = (typed: Typed) => typed.type + (typed.enter === true ? "\n" : "");

const t = (type: string): Typed => ({ type });
const tr = (type: string): Typed => ({ type, enter: true });
const k = (key: string): Pressed => ({ key });

/* A show-off as a tour item: type its form, do what follows; what you see, then how to stop it. */
const showOff = (demo: Demo): TourItem => ({
  title: demo.title,
  worlds: demo.worlds,
  steps: ["Type ", t(demo.form), ...demo.then ?? [], "."],
  see: demo.stop === undefined ? [demo.shows] : [demo.shows, " ", ...demo.stop],
});

export const KEYS_INTRO = "The page maps your keyboard by position: Enter is RETURN, Backspace is RUBOUT, Tab is TAB, " +
  "Control is CONTROL, Alt (Option) is META and Command (the Windows key) is SUPER. Every other Space Cadet key " +
  "is a keycap beside the screen, or in the Keys pop-up on a narrow window. The function keys F1 to F11 press " +
  "the keys the table gives a PC key, and F10 BREAK and F11 CALL (on a Mac with Fn). A chord such as CONTROL-META-ABORT " +
  "holds the modifiers while pressing the last key.";

export const KEYS_NOTES = [
  "The Listener reads a form as soon as its last parenthesis closes: no RETURN is needed.",
  "Inside a Lisp string / is the escape character, so a path typed in the Listener doubles each slash; " +
    "in Zmacs's own prompts a path has single slashes. A logical path such as SYS: DEMO; QIX LISP has no slashes.",
];

/* The doc's Keys table, row for row. */
export const KEYS: readonly KeyRow[] = [
  { key: "SYSTEM", keycap: "system", pc: "F1", does: "followed by a letter, selects a program" },
  { key: "TERMINAL", keycap: "terminal", pc: "F3", does: "followed by a letter, a console operation" },
  { key: "HELP", keycap: "Help", pc: "F4", does: "help for whatever you are talking to" },
  { key: "ABORT", keycap: "Abort", pc: "F5", does: "stop what you are doing, back to command level" },
  { key: "RESUME", keycap: "resume", pc: "F6", does: "continue from a break or an error" },
  { key: "END", keycap: "End", pc: "F7", does: "finish input (in Zmacs prompts and mail-like editors)" },
  { key: "LINE", keycap: "Line", pc: "F8", does: "new line and indent (Zmacs)" },
  { key: "CLEAR INPUT", keycap: "Clear Input", pc: "F9", does: "erase what you have typed" },
  { key: "NETWORK", keycap: "network", pc: "F2", does: "Supdup and Telnet commands (no network beyond OZ here)" },
  { key: "HYPER", keycap: "Left Hyper", pc: "", does: "a fourth modifier, on the keycaps only" },
];

export const TOUR: readonly TourSection[] = [
  { title: "Show-offs", items: DEMOS.map(showOff) },
  {
    title: "First steps",
    items: [
      { title: "Do some arithmetic", steps: ["Type ", t("(+ 1 2)"), "."],
        see: ["The Listener prints 3. Numbers have no size limit: try ", t("(expt 2 100)"), "."] },
      { title: "Define a function and call it",
        steps: ["Type ", t("(defun fact (n) (if (< n 2) 1 (* n (fact (1- n)))))"), ", then ", t("(fact 50)"), "."],
        see: ["FACT, then the 65-digit factorial of 50."] },
      { title: "Compile it and look inside", steps: ["Type ", t("(compile 'fact)"), ", then ", t("(describe 'fact)"), "."],
        see: ["FACT is now a compiled function object (an FEF): its arguments and the definition it was compiled from."] },
      { title: "Print a number in words and in Roman numerals", steps: ["Type ", t("(format t \"~R is ~@R\" 1986 1986)"), "."],
        see: ["one thousand nine hundred eighty-six is MCMLXXXVI"] },
      { title: "Search for names", steps: ["Type ", t("(apropos \"disk-label\")"), "."],
        see: ["Every symbol whose name contains DISK-LABEL, with what it is and its arguments."] },
      { title: "Ask for help", steps: ["Press ", k("Help"), " at the Listener."],
        see: ["Which window you are typing to, and where to go next: CONTROL-HELP, SYSTEM HELP and TERMINAL HELP."] },
      { title: "Make an error and leave the debugger",
        steps: ["Type ", t("(car 5)"), " and answer ", k("Y"), "; press ", k("CONTROL-B"), ", then ", k("Abort"), "."],
        see: ["A wrong-type trap, then the debugger's commands for it (", k("resume"), " supplies another argument), a " +
          "backtrace, and the Listener again. Answering N aborts at once."] },
      { title: "What time is it?", steps: ["Type ", t("(time:print-current-time)"), "."],
        see: ["The date and time; the same clock runs in the who-line, the black bar at the bottom of the screen."] },
      { title: "Look at the disk", steps: ["Type ", t("(print-disk-label)"), "."], worlds: ["100"],
        see: ["The pack's label: a Trident T-300, its microcode partitions, the paging area, eight world loads " +
          "(Exp 100.0 runs from LOD2) and the FILE partition."] },
      { title: "Look at the disk", steps: ["Type ", t("(print-disk-label)"), "."], worlds: ["304"],
        see: ["The pack's label: a Trident T-300, its microcode partitions, the paging area and seven world loads " +
          "(Exp 304.0 runs from LOD2). This disk has no FILE partition."] },
      { title: "How much memory?", steps: ["Type ", t("(room)"), "."],
        see: ["Physical memory (2048K), free space and the storage areas in use."] },
    ],
  },
  {
    title: "Windows and programs",
    items: [
      { title: "The SYSTEM key", steps: ["Press ", k("system"), ", then ", k("Help"), "."], worlds: ["100"],
        see: ["The programs, one letter each. Editor, Lisp, Peek and Font Edit work here; Converse, Supdup and " +
          "Telnet need a network beyond OZ, and the Inspector stops with an error. ", k("Space"), " puts it away."] },
      { title: "The SYSTEM key", steps: ["Press ", k("system"), ", then ", k("Help"), "."], worlds: ["304"],
        see: ["The programs, one letter each: Editor, Inspector, Lisp and Peek. ", k("Space"), " puts it away."] },
      { title: "A second Lisp Listener", steps: ["Press ", k("system"), ", then ", k("CONTROL-L"), "."],
        see: ["A new, empty Lisp Listener 2. ", k("system"), " then ", k("L"), " selects a Lisp Listener again."] },
      { title: "The TERMINAL key", steps: ["Press ", k("terminal"), ", then ", k("Help"), "."],
        see: ["The console operations: TERMINAL CLEAR SCREEN redraws every window, TERMINAL S switches windows, " +
          "TERMINAL G shows the garbage collector. ", k("Space"), " puts it away."] },
      { title: "Peek at the running system",
        steps: ["Press ", k("system"), ", then ", k("P"), "; then ", k("Space"), " and ", k("P"), "."],
        see: ["A live table of every process, its state, priority and how recently it ran. Peek opens on its " +
          "help, which takes no clicks: press ", k("Space"), " first, and then a click on a mode at the top " +
          "selects it. ", k("Q"), " quits."] },
      { title: "Open the System menu",
        steps: ["Click the right button twice, quickly. After a cold boot, type ", t("(si:setup-cpt)"), " once first."],
        see: ["The System menu: Windows, This window and Programs. After a cold boot the mouse does nothing at an " +
          "idle Listener until (si:setup-cpt) runs; the shipped start has already run it."] },
    ],
  },
  {
    title: "The editor",
    items: [
      { title: "Open a source file of the system", steps: ["Type ", t("(ed \"SYS: DEMO; QIX LISP\")"), "."],
        see: ["Zmacs, the Lisp Machine's Emacs, with the Qix demo's source read from OZ."] },
      { title: "Find a file from inside Zmacs",
        steps: ["In Zmacs (", k("system"), " then ", k("E"), ") press ", k("CONTROL-X CONTROL-F"), " and type ",
          tr("SYS: DEMO; WORM LISP"), " then ", k("RETURN"), "."],
        see: ["The Worm demo's source in a new buffer."] },
      { title: "Jump to a definition's source",
        steps: ["In Zmacs press ", k("META-."), " (Alt-period), type ", tr("print-disk-label"), " and ", k("RETURN"), "."],
        see: ["Zmacs reads the file that defined PRINT-DISK-LABEL from OZ and puts the cursor on its defun; this works for any " +
          "function of the system."] },
      { title: "Ask Zmacs for help", steps: ["In Zmacs press ", k("Help"), ", then ", k("Help"), " again."],
        see: ["The Documentation command's options: C describes a key, D a command, A lists commands by name, " +
          "U undoes, W finds a command's keys."] },
      { title: "Write a function in the editor and use it in Lisp",
        steps: ["In Zmacs type ", t("(defun hi () (quote hello))"), " and press ", k("CONTROL-SHIFT-E"), "; then ",
          k("system"), " ", k("L"), " and type ", t("(hi)"), "."],
        see: ["Zmacs evaluates the definition, and the Listener prints HELLO."] },
    ],
  },
  {
    title: "Files",
    items: [
      { title: "Save a file to your computer",
        steps: ["Type ", t("(with-open-file (s \"OZ: //download//hello.text\" ':direction ':output) (print 'hello s))"), "."],
        see: ["The Listener prints HELLO, and the page hands you hello.text as a download."] },
      { title: "Read a file you uploaded",
        steps: ["Upload a file with the page's Upload command, then type ", t("(ed \"OZ: //upload//notes.text\")"),
          " or ", t("(load \"OZ: //upload//mine.lisp\")"), " with your file's name."],
        see: ["Zmacs shows your file, or LOAD loads the Lisp in it."] },
      { title: "List a directory",
        steps: ["Type ", t("(listf \"SYS: DEMO; *\")"), ", or in Zmacs press ", k("CONTROL-X D"), " and give ",
          t("SYS: DEMO; *"), "."],
        see: ["The files of the demo directory, or Dired, a directory editor. Zmacs's file-name prompts also " +
          "complete a partly typed name on OZ."] },
      { title: "Share a program",
        steps: ["Click Share in the command bar, write Lisp code, pick the system and click Copy link."],
        see: ["Whoever opens the link sees the code and runs it with Run, in a fresh session that leaves their saved " +
          "one alone. A short one-line form is typed, and the Listener prints its value; longer code is loaded from a " +
          "file, which prints none of its values, so print what you want seen."] },
    ],
  },
];

/* The tour as the world's disk follows it: its own items, in order. */
export const tourFor = (world: string): TourSection[] => TOUR.map((section) =>
  ({ title: section.title, items: section.items.filter((item) => item.worlds?.includes(world) ?? true) }));
