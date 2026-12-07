// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// The Space Cadet key palette laid out as two clusters of keycaps, in
// keyboard rows of four (web/style.css draws the rows): on the left the
// shift keys, the Roman numeral keys and two braces; on the right the
// command keys, the parentheses and the plus-minus sign. Where the
// Monitor's rail stands left of the screen, both clusters stand right of
// it, the shift keys first. Each cluster is whole rows of four, with no
// gaps. web/input.ts makes one button a
// key, named by its text; arrangeKeys moves each into its cluster with a
// short legend for its cap, keeping its full name as its accessible name.
// The names are web/keymap.ts PALETTE_KEYS'; a key neither cluster names
// joins the command keys, so none is lost. A key a PC function key
// presses (web/keymap.ts FUNCTION_KEYS) names it in a corner of its cap.

import { FUNCTION_KEYS } from "./keymap.ts";

/* The left cluster, row by row. */
export const SHIFT_KEYS: readonly string[] = Object.freeze([
  "Roman I", "Roman II", "Roman III", "Roman IV",
  "Caps Lock", "Mode lock", "Alt Lock", "Repeat",
  "Left Top", "Left Greek", "Left control", "Left Meta",
  "Left super", "Left Hyper", "{", "}",
  "Hand Left", "Up Thumb", "Down Thumb", "Hand Right",
]);

/* The right cluster, row by row; Rubout ends the last row. */
export const COMMAND_KEYS: readonly string[] = Object.freeze([
  "Abort", "Break", "resume", "Call",
  "Help", "network", "system", "terminal",
  "status", "macro", "Quote", "Overstrike",
  "Clear Input", "clear screen", "hold output", "Stop Output",
  "Alt Mode", "Delete", "Line", "End",
  "Open parenthesis", "Close parenthesis", "plus-minus", "rubout",
]);

/* Each key a function key presses, with that key's name. */
const FUNCTION_KEY_OF: ReadonlyMap<string, string> = new Map(FUNCTION_KEYS.map(([code, name]) => [name, code]));

const LEGENDS: Readonly<Record<string, string>> = Object.freeze({
  "Open parenthesis": "(",
  "Close parenthesis": ")",
  "plus-minus": "\u00b1",
  /* A Roman numeral key's cap carries the numeral alone. */
  "Roman I": "I",
  "Roman II": "II",
  "Roman III": "III",
  "Roman IV": "IV",
  /* With a soft hyphen, for a cap too narrow for the word. */
  Overstrike: "Over\u00adstrike",
});

/*
 * A key's cap: its symbol or numeral, or its name without the side, which
 * the cap's place shows, one word to a line (web/style.css keeps the line breaks),
 * so no word runs to the cap's edges.
 */
export const legend = (name: string): string =>
  LEGENDS[name] ?? name.replace(/^(Left|Right) /, "").replaceAll(" ", "\n");

/*
 * The keys that act on the machine rather than type or edit text: a
 * tap on one closes the Keys pop-up (web/main.ts), which covers the
 * screen, so the user sees the machine answer. A tap on any other key (a
 * parenthesis, Rubout, Quote, a hand or a thumb) leaves it open, so
 * several can be typed in a row.
 */
export const ACTING_KEYS: ReadonlySet<string> = new Set([
  "Abort", "Break", "resume", "Call", "Help", "network", "system", "terminal", "status", "macro",
  "Clear Input", "clear screen", "hold output", "Stop Output", "End", "Line",
]);

/*
 * A latched key's short name on Keys, by its name without the side in
 * lower case (the key names' case varies): a shift key's prefix, a
 * numeral, a lock's first word, Rpt for Repeat. A short name ending in
 * a hyphen is a prefix (latchedLabel runs the prefixes together).
 */
const LATCHED_SHORT: Readonly<Record<string, string>> = Object.freeze({
  control: "C-", meta: "M-", super: "S-", hyper: "H-", top: "T-", greek: "G-",
  "roman i": "I", "roman ii": "II", "roman iii": "III", "roman iv": "IV",
  "caps lock": "Caps", "mode lock": "Mode", "alt lock": "Alt", repeat: "Rpt",
});

/*
 * The keys latched by a tap, as Keys names them while the pop-up is
 * closed, short enough for a phone's Keys button: the shift keys' prefixes
 * run together, as in C-M-, then the numerals and locks, each after a
 * space, in the order latched. A key without a short name shows its name
 * without its side.
 */
export const latchedLabel = (names: readonly string[]): string => {
  const shorts = names.map((name) => {
    const bare = name.replace(/^(Left|Right) /, "");
    return LATCHED_SHORT[bare.toLowerCase()] ?? bare;
  });
  const prefixes = shorts.filter((short) => short.endsWith("-")).join("");
  return [prefixes, ...shorts.filter((short) => !short.endsWith("-"))].filter((part) => part !== "").join(" ");
};

/* What arrangeKeys needs of a palette button and of a cluster. */
export interface KeyButton {
  textContent: string | null;
  title: string;
  dataset: Record<string, string | undefined>;
  setAttribute(name: string, value: string): void;
}

export interface KeyCluster<B> {
  append(button: B): void;
}

/* Moves each palette button into its cluster, in the clusters' order, and gives it its cap. */
export function arrangeKeys<B extends KeyButton>(buttons: Iterable<B>, shift: KeyCluster<B>, command: KeyCluster<B>): void {
  const byName = new Map([...buttons].map((button) => [button.textContent ?? "", button]));
  const place = (cluster: KeyCluster<B>, name: string) => {
    const button = byName.get(name);
    if (button === undefined) return;
    byName.delete(name);
    button.setAttribute("aria-label", name);
    button.title = name;
    const cap = legend(name);
    button.textContent = cap;
    /* A one-character cap that is not a letter is a symbol, set larger. */
    if (cap.length === 1 && !/[A-Za-z]/.test(cap)) button.dataset.symbol = "";
    const fkey = FUNCTION_KEY_OF.get(name);
    if (fkey !== undefined) button.dataset.fkey = fkey;
    cluster.append(button);
  };
  for (const name of SHIFT_KEYS) place(shift, name);
  for (const name of COMMAND_KEYS) place(command, name);
  for (const name of [...byName.keys()]) place(command, name);
}
