// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// The keyboard map (design.md 10.2): the Space Cadet keys the page can
// press, each with the keyboard word that presses it, and the default
// map from a browser key (KeyboardEvent.code, the key's position, never
// the character it types) to a Space Cadet key.
//
// The words are evidence, never guesses. Each recorded word is the
// reference's own: tests/fixtures/100/cadet-keys.events is the event log
// the reference wrote while replaying `type` of the characters
// "abcdefghijklmnopqrstuvwxyz():-'Y 0123456789" and `key return`
// (tests/integration/peer_session.rb), one press word and one release
// word for each key, the capital inside Shift's; tests/web/input.test.mjs
// checks every word here against it. A key no recording has pressed has
// the word null: the page names it, the palette shows it disabled, and
// pressing it delivers nothing and says so. A reference recording of the
// key (a `key NAME` script replayed and recorded as cadet-keys.events
// was), or a profile key table, gives its word.

/*
 * The release word is the press word with bit 8 set: so for every key
 * cadet-keys.events records (press 076200123, release 076200523 for A).
 */
export const RELEASE_BIT = 0o400;

/* The Space Cadet keys by legend: the press word, or null while unrecorded. */
export const CADET_KEYS: ReadonlyMap<string, number | null> = new Map([
  ["A", 0o76200123], ["B", 0o76200114], ["C", 0o76200164], ["D", 0o76200163],
  ["E", 0o76200162], ["F", 0o76200013], ["G", 0o76200113], ["H", 0o76200053],
  ["I", 0o76200032], ["J", 0o76200153], ["K", 0o76200033], ["L", 0o76200073],
  ["M", 0o76200154], ["N", 0o76200054], ["O", 0o76200072], ["P", 0o76200172],
  ["Q", 0o76200122], ["R", 0o76200012], ["S", 0o76200063], ["T", 0o76200112],
  ["U", 0o76200152], ["V", 0o76200014], ["W", 0o76200062], ["X", 0o76200064],
  ["Y", 0o76200052], ["Z", 0o76200124],
  ["0", 0o76200171], ["1", 0o76200121], ["2", 0o76200061], ["3", 0o76200161],
  ["4", 0o76200011], ["5", 0o76200111], ["6", 0o76200051], ["7", 0o76200151],
  ["8", 0o76200031], ["9", 0o76200071],
  ["(", 0o76200132], [")", 0o76200137], [":", 0o76200021], ["-", 0o76200131],
  ["'", 0o76200133], ["Space", 0o76200134], ["Return", 0o76200136],
  /* The Shift the reference's `type` holds for a capital; which of the two Shift keys it is, is not recorded. */
  ["Shift", 0o76200024],
  /* Unrecorded: the keys a PC keyboard lacks, and the modifiers. */
  ["Rubout", null], ["Tab", null], ["Abort", null], ["Resume", null],
  ["Suspend", null], ["Network", null], ["Help", null], ["Clear Input", null],
  ["Control", null], ["Meta", null], ["Super", null], ["Hyper", null],
  ["Top", null], ["Greek", null],
]);

/*
 * The Space Cadet keys the on-screen palette offers: those with no PC key
 * of their own, the modifiers, and the punctuation the Space Cadet types
 * without Shift where a PC keyboard needs it (the default map puts the
 * parentheses on the brackets, and the colon nowhere).
 */
export const PALETTE_KEYS: readonly string[] = Object.freeze([
  "Rubout", "Abort", "Resume", "Suspend", "Network", "Help", "Clear Input",
  "Control", "Meta", "Super", "Hyper", "Top", "Greek",
  "(", ")", ":",
]);

/* The modifier keys among the browser's codes: macOS reports their releases while Command is down (web/input.ts). */
export const MODIFIER_CODES: ReadonlySet<string> = new Set([
  "ShiftLeft", "ShiftRight", "ControlLeft", "ControlRight", "AltLeft", "AltRight",
  "MetaLeft", "MetaRight", "CapsLock",
]);

const letters = [..."ABCDEFGHIJKLMNOPQRSTUVWXYZ"].map((l): [string, string] => [`Key${l}`, l]);
const digits = [..."0123456789"].map((d): [string, string] => [`Digit${d}`, d]);

/*
 * The default map, by position: letters, digits, Space, Enter as Return,
 * the keys whose legend the Space Cadet shares, the brackets as the
 * parentheses (which the Space Cadet types without Shift), Backspace as
 * Rubout, Alt (Option) as Meta and Command as Super. A key the map does
 * not name goes to the browser untouched.
 */
export const DEFAULT_KEY_MAP: ReadonlyMap<string, string> = new Map([
  ...letters, ...digits,
  ["Space", "Space"], ["Enter", "Return"], ["NumpadEnter", "Return"],
  ["Minus", "-"], ["Quote", "'"], ["BracketLeft", "("], ["BracketRight", ")"],
  ["ShiftLeft", "Shift"], ["ShiftRight", "Shift"],
  ["Backspace", "Rubout"], ["Tab", "Tab"],
  ["ControlLeft", "Control"], ["ControlRight", "Control"],
  ["AltLeft", "Meta"], ["AltRight", "Meta"],
  ["MetaLeft", "Super"], ["MetaRight", "Super"],
]);
