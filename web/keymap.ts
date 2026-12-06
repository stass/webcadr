// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// The keyboard map (design.md 10.2): the Space Cadet keys the page can
// press, each with the keyboard word that presses it, and the default
// map from a browser key (KeyboardEvent.code, the key's position, never
// the character it types) to a Space Cadet key.
//
// The words are evidence, never guesses: CADET_KEYS is generated from the
// keyboard table profiles/100/strata/keyboard.dl (web/cadet-keys.ts),
// which gives every key of the Space Cadet its legend and words with
// citations, and
// tests/web/input.test.mjs checks every word against the reference's
// recording of every key (tests/fixtures/100/cadet-all-keys.events). A
// key is named here by its legend as the table writes it.

import { CADET_KEYS, CADET_SHIFTING, CADET_TYPING } from "./cadet-keys.ts";

export { CADET_KEYS, CADET_SHIFTING, CADET_TYPING };

/*
 * The locking keys among the shifting keys: on the Space Cadet each stays
 * down from one press to the next, so a tap on one's keycap by touch
 * presses it and the next tap releases it (web/input.ts Latches).
 */
export const LOCK_KEYS: ReadonlySet<string> = new Set(["Caps Lock", "Mode lock", "Alt Lock"]);

/*
 * The characters a soft keyboard types that no Space Cadet key types,
 * each as the one the user meant: the curly quotes iOS's smart
 * punctuation puts in place of the straight ones.
 */
export const TYPOGRAPHIC: ReadonlyMap<string, string> = new Map([
  ["\u2018", "'"], ["\u2019", "'"], ["\u201c", "\""], ["\u201d", "\""],
]);

/*
 * The release word is the press word with bit 8 set (keyboard.dl's word
 * rule). The page sends a key's own release word whenever it comes up, as
 * the reference's keyboard adapter does, never the all-keys-up word the
 * keyboard sends when the last ordinary key comes up (keyboard.dl's
 * release rule); the guest takes either. A shifting key's release word
 * clears its own hand's bit, so the two keys of a pair stay apart.
 */
export const RELEASE_BIT = 0o400;

/*
 * The Space Cadet keys the on-screen palette offers: the modifiers whose
 * chords a browser may keep for itself (Control, Meta, Super), and every
 * key the default map does not reach but the right-hand Top, Greek and
 * Hyper, so that each other Space Cadet key can be pressed one way or
 * the other. Only the left hand's Control, Meta,
 * Super, Hyper, Top and Greek are offered: one of each is enough for a
 * chord, so the right-hand Top, Greek and Hyper are not on the palette
 * (nor on the default map, so no key reaches them). Rubout is
 * here as well as on Backspace, which some keyboards label Delete. A
 * button holds its key only while it is held, so a lock key (Caps Lock,
 * Mode lock, Alt Lock) locks only for that long.
 */
export const PALETTE_KEYS: readonly string[] = Object.freeze([
  "rubout", "Abort", "resume", "Break", "network", "Help", "Clear Input", "Call", "system", "terminal",
  "status", "Line", "End", "Alt Mode", "macro", "clear screen", "Delete", "Overstrike", "Quote",
  "hold output", "Stop Output",
  "Left control", "Left Meta", "Left super", "Left Hyper", "Left Top", "Left Greek",
  "Open parenthesis", "Close parenthesis", "plus-minus", "{", "}",
  "Caps Lock", "Mode lock", "Alt Lock", "Repeat",
  "Roman I", "Roman II", "Roman III", "Roman IV", "Hand Left", "Hand Right", "Up Thumb", "Down Thumb",
]);

/*
 * The browser keys whose releases macOS reports while Command is down:
 * every modifier but Command itself (web/input.ts).
 */
export const REPORTED_UNDER_COMMAND: ReadonlySet<string> = new Set([
  "ShiftLeft", "ShiftRight", "ControlLeft", "ControlRight", "AltLeft", "AltRight", "CapsLock",
]);

/*
 * The function keys F1 to F11, each on a Space Cadet key a PC keyboard
 * lacks; each keycap shows its function key (web/key-clusters.ts). F12
 * is left to the browser, for its developer tools.
 */
export const FUNCTION_KEYS: readonly (readonly [string, string])[] = Object.freeze([
  ["F1", "system"], ["F2", "network"], ["F3", "terminal"], ["F4", "Help"], ["F5", "Abort"], ["F6", "resume"],
  ["F7", "End"], ["F8", "Line"], ["F9", "Clear Input"], ["F10", "Break"], ["F11", "Call"],
]);

/* The letter keys whose legend also names the Greek letter they type with Greek. */
const GREEK_LEGENDS: Readonly<Record<string, string>> = { D: "D/delta", G: "G/gamma", L: "L/lambda" };
const DIGIT_LEGENDS = ["Zero", "One", "Two", "Three", "Four", "Five", "Six", "Seven", "Eight", "Nine"];

const letters = [..."ABCDEFGHIJKLMNOPQRSTUVWXYZ"].map((l): [string, string] => [`Key${l}`, GREEK_LEGENDS[l] ?? l]);
const digits = DIGIT_LEGENDS.map((legend, d): [string, string] => [`Digit${d}`, legend]);

/*
 * The default map, by position. The letters, the digits and the
 * punctuation keys whose two characters (unshifted and with Shift, on a
 * US layout) are the Space Cadet key's (keyboard.dl's cadet_key_char);
 * Space; Enter and the keypad's Enter as Return; Tab; Backspace as
 * Rubout; and each modifier to its own hand's key: Shift as Shift,
 * Control as Control, Alt (Option) as Meta and Command (the Windows key)
 * as Super; and FUNCTION_KEYS. The brackets are not mapped: the Space
 * Cadet has no bracket keys (it types them with Shift on its parenthesis
 * keys, which are on the palette). A key the map does not name goes to
 * the browser untouched.
 */
export const DEFAULT_KEY_MAP: ReadonlyMap<string, string> = new Map([
  ...letters, ...digits, ...FUNCTION_KEYS,
  ["Minus", "Minus"], ["Equal", "Equals"], ["Backquote", "back quote"], ["Backslash", "Backslash"],
  ["Semicolon", "Semicolon"], ["Quote", "Apostrophe/center-dot"], ["Comma", "comma"], ["Period", "period"],
  ["Slash", "Question/Integral"],
  ["Space", "Space"], ["Enter", "Return"], ["NumpadEnter", "Return"], ["Tab", "tab"], ["Backspace", "rubout"],
  ["ShiftLeft", "Left Shift"], ["ShiftRight", "Right Shift"],
  ["ControlLeft", "Left control"], ["ControlRight", "Right control"],
  ["AltLeft", "Left Meta"], ["AltRight", "Right Meta"],
  ["MetaLeft", "Left super"], ["MetaRight", "Right Super"],
]);
