// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// Shared-code links. A link to the page whose fragment is
// #run=CODE&system=NAME carries Lisp code: CODE is the code as
// encodeURIComponent writes it, so a short form stays readable in the
// address ((+%201%202)), and NAME, which may be left out, is a world's name
// (web/worlds.ts). The page reads the fragment once as it loads, takes it
// off the address and shows the code, as text only, in a dialog; it runs
// the code only when the user presses Run, in a session that leaves the
// user's saved one alone (web/main.ts, web/page.ts Page.runShared). A
// fragment is never sent to a server, and the page sends it nowhere.
//
// The code reaches the Listener one of two ways (sharedRun). A short code
// that is one list form on one line is typed, as the Demos' Run types a form
// (web/typing.ts), and the Listener prints its value. Any other code is
// uploaded to the file server as SHARED_FILE and the page types LOAD_FORM,
// which reads any number of forms but prints none of their values. Either way the
// guest gets the code as Space Cadet keys or as a text file the file
// server translates (docs/chaosnet-peer.md 5.5), so it may hold only the
// characters a Space Cadet key types (web/cadet-keys.ts CADET_TYPING),
// spaces, tabs and newlines; codeProblem names any other. Only a one-line
// form is typed, so a tab or newline always reaches the guest through the
// file server's translation, never as a typed key.

import { CADET_TYPING } from "./cadet-keys.ts";
import { findWorld } from "./worlds.ts";

/* The longest code typed rather than loaded: a few lines, typed in under a minute at the page's pace. */
export const TYPED_MAX = 300;
/* The longest code a link may carry; a longer one is refused before it is shown. */
export const CODE_MAX = 64 * 1024;
/* A link longer than this is warned about: some mail and chat programs cut long links. */
export const LINK_WARN = 8000;
/* The upload that carries a loaded code, and the form that loads it (its / doubled: the Listener reads / as an escape). */
export const SHARED_FILE = "shared.lisp";
export const LOAD_FORM = `(load "OZ: //upload//${SHARED_FILE}")`;

/* How the page gets a code into the Listener: typed, or uploaded as name and loaded by typing text. */
export type SharedRun =
  | { kind: "type"; text: string }
  | { kind: "load"; name: string; bytes: Uint8Array<ArrayBuffer>; text: string };

/* A page address's fragment: no shared link, one the page refuses (with its code when it could be read), or one to offer. */
export type Fragment =
  | { kind: "none" }
  | { kind: "refused"; reason: string; code: string | null }
  | { kind: "run"; code: string; system: string | null; run: SharedRun };

/* Every character a code may hold. */
const TYPABLE: ReadonlySet<string> = new Set([...CADET_TYPING.keys(), " ", "\n", "\t"]);

/* A character as a refusal names it: itself where it prints, and always its code point. */
const characterName = (char: string) => {
  const point = `U+${char.codePointAt(0)!.toString(16).toUpperCase().padStart(4, "0")}`;
  return /\p{L}|\p{N}|\p{P}|\p{S}/u.test(char) ? `${char} (${point})` : point;
};
/* At most this many characters are named in a refusal. */
const NAMED_MAX = 12;

/* Line ends as the page types them and the file server reads them: CR LF and CR alone become LF. */
export const normalized = (code: string) => code.replace(/\r\n?/g, "\n");

/* Why the page will not run code (normalized), or null. */
export function codeProblem(code: string): string | null {
  if (code.trim() === "") return "there is no code";
  if (code.length > CODE_MAX) return `the code is longer than ${CODE_MAX.toLocaleString("en-US")} characters`;
  const strange = [...new Set([...code].filter((char) => !TYPABLE.has(char)))];
  if (strange.length === 0) return null;
  const named = strange.slice(0, NAMED_MAX).map(characterName).join(", ");
  return `the code holds characters the Lisp Machine's keyboard cannot type: ${named}` +
    (strange.length > NAMED_MAX ? `, and ${strange.length - NAMED_MAX} more` : "");
}

/*
 * Characters that, outside a string, change how the reader groups text in
 * ways singleListForm does not follow: a comment, a |symbol|, the #
 * syntaxes and the escapes; and a tab or newline anywhere, whose typed
 * keys the page does not rely on (a backslash in a string is left to the
 * loader as well).
 */
const UNFOLLOWED: ReadonlySet<string> = new Set([";", "|", "#", "\\", "/", "\t", "\n"]);

/*
 * Whether text is one list form, which the Listener reads at its closing
 * parenthesis, so typing it needs no Return: it starts with "(" and its
 * parentheses first balance at its last character. The scan follows
 * strings, in which / quotes the next character (the Listener reads / as an
 * escape, so the page types a path's / twice), and nothing else of the
 * reader's syntax: text holding any UNFOLLOWED character outside a string
 * is not taken as one form, and is loaded instead, which reads any text.
 */
export function singleListForm(text: string): boolean {
  if (!text.startsWith("(")) return false;
  let depth = 0;
  let inString = false;
  for (let i = 0; i < text.length; i++) {
    const char = text[i];
    if (inString) {
      if (char === "\\" || char === "\t" || char === "\n") return false;
      if (char === "/") i++;
      else if (char === "\"") inString = false;
    } else if (UNFOLLOWED.has(char)) {
      return false;
    } else if (char === "\"") {
      inString = true;
    } else if (char === "(") {
      depth++;
    } else if (char === ")" && --depth === 0) {
      return i === text.length - 1;
    }
  }
  return false;
}

/* How code (normalized, with no codeProblem) gets into the Listener: typed when short and one list form, else loaded. */
export function sharedRun(code: string): SharedRun {
  const text = code.trim();
  if (text.length <= TYPED_MAX && singleListForm(text)) return { kind: "type", text };
  return { kind: "load", name: SHARED_FILE, bytes: new TextEncoder().encode(`${text}\n`), text: LOAD_FORM };
}

/*
 * A fragment longer than this is refused unread: a code the page accepts
 * is ASCII (codeProblem), each character at most 3 escaped, so its run
 * part, with a system part beside it, is shorter.
 */
const FRAGMENT_MAX = CODE_MAX * 3 + 64;

/*
 * Reads a page address's fragment (location.hash, with or without its #).
 * Its parts are separated by &, each a key=value: run, the code, and
 * system, a world's name; others are ignored. A fragment with no run part
 * is no shared link (a panel's #help, say).
 */
export function readFragment(hash: string): Fragment {
  const fragment = hash.startsWith("#") ? hash.slice(1) : hash;
  const parts = fragment.split("&").map((part) => {
    const at = part.indexOf("=");
    return at < 0 ? { key: part, value: "" } : { key: part.slice(0, at), value: part.slice(at + 1) };
  });
  const runs = parts.filter((part) => part.key === "run");
  if (runs.length === 0) return { kind: "none" };
  const refused = (reason: string, code: string | null = null): Fragment => ({ kind: "refused", reason, code });
  if (runs.length > 1) return refused("the link carries more than one code");
  if (fragment.length > FRAGMENT_MAX) return refused("the link is too long");
  const systems = parts.filter((part) => part.key === "system");
  if (systems.length > 1) return refused("the link names more than one system");
  const raw = decoded(runs[0].value);
  if (raw === null) return refused("the link's code is not well-formed: it is cut short or mangled");
  const system = systems.length === 0 ? null : decoded(systems[0].value);
  const code = normalized(raw);
  if (system === null && systems.length > 0) return refused("the link's system is not well-formed", code);
  const problem = codeProblem(code);
  if (problem !== null) return refused(problem, code.length > CODE_MAX ? null : code);
  if (system !== null && findWorld(system) === undefined)
    return refused(`the link names a system this page does not have (${JSON.stringify(system.slice(0, 16))})`, code);
  return { kind: "run", code, system, run: sharedRun(code) };
}

/* A percent-encoded part decoded, or null when it is not well-formed (a cut %, an escaped lone surrogate). */
function decoded(part: string): string | null {
  try {
    return decodeURIComponent(part);
  } catch (error) {
    if (error instanceof URIError) return null;
    throw error;
  }
}

/* The link that runs code (with no codeProblem) on system from the page at base, an address with no fragment. */
export const shareLink = (base: string, code: string, system: string) =>
  `${base}#run=${encodeURIComponent(normalized(code))}&system=${encodeURIComponent(system)}`;
