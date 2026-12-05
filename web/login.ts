// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// The page's automatic login. System 100 has no login host until someone
// logs in, so opening a file before then asks the user to log in (LOAD;
// docs/chaosnet-peer.md section 1) or traps in pathname defaulting (ED, as
// the specification role observed). The shipped Listener checkpoint is built
// without the peer, so nobody is logged in there; once the machine runs
// from it with the Chaosnet peer attached, the page types (login 'name)
// into the Listener once (web/typing.ts), and the guest's LOGIN asks the
// peer for the user's init file, whose absence it accepts. The user name and whether to
// log in at all are page settings (Settings), kept in the browser's
// localStorage and read when the machine starts. A key the user types
// before the form is typed cancels it, so the page never types into a
// line the user has begun or a window the user has switched to.

import { PacedTyping } from "./typing.ts";

/* The user name the page logs in as when none is set. */
export const USER_NAME_DEFAULT = "LISPM";
/* The localStorage keys of the settings. */
export const USER_NAME_KEY = "webcadr.user-name";
export const AUTO_LOGIN_KEY = "webcadr.auto-login";

/*
 * A user name the page types: a letter, then letters, digits or hyphens,
 * 20 characters in all at most. It starts with a letter so the Lisp reader
 * reads it as a symbol, never as a number ('123 or '-1).
 */
export const validUserName = (name: string) => /^[A-Za-z][A-Za-z0-9-]{0,19}$/.test(name);

/* The settings as the page reads them when it loads. */
export interface LoginSettings {
  userName: string; /* valid, in capitals */
  autoLogin: boolean;
}

/* The part of the browser's Storage the settings use; undefined when the browser gives the page none. */
export type SettingsStore = Pick<Storage, "getItem" | "setItem"> | undefined;

/*
 * The stored settings: a stored name that is not valid, or none, or a
 * store that cannot be read (a browser that refuses the page storage),
 * gives the default; logging in is on unless it was turned off.
 */
export function readLoginSettings(store: SettingsStore): LoginSettings {
  const read = (key: string) => {
    try {
      return store?.getItem(key) ?? null;
    } catch {
      return null;
    }
  };
  const name = read(USER_NAME_KEY);
  return {
    userName: (name !== null && validUserName(name) ? name : USER_NAME_DEFAULT).toUpperCase(),
    autoLogin: read(AUTO_LOGIN_KEY) !== "off",
  };
}

/*
 * Keeps a setting for the next start; throws RangeError for a name that
 * is not valid, and whatever the store throws when it refuses to keep it.
 */
export function writeLoginSetting(store: SettingsStore, setting: { userName: string } | { autoLogin: boolean }): void {
  if (store === undefined) throw new Error("the browser gives this page no storage");
  if ("userName" in setting) {
    if (!validUserName(setting.userName))
      throw new RangeError("a user name is a letter, then letters, digits or hyphens, 20 characters at most");
    store.setItem(USER_NAME_KEY, setting.userName.toUpperCase());
  } else {
    store.setItem(AUTO_LOGIN_KEY, setting.autoLogin ? "on" : "off");
  }
}

/* The form the page types: the reader takes it when the parenthesis closes, so no Return follows. */
export function loginForm(userName: string): string {
  if (!validUserName(userName)) throw new RangeError(`the user name ${JSON.stringify(userName)} is not valid`);
  return `(login '${userName.toLowerCase()})`;
}

/*
 * Where the machine started (web/checkpoint.ts StartPoint) and whether the
 * Chaosnet peer is attached: the page logs in only from the shipped
 * Listener checkpoint, where nobody is logged in, and only with the peer,
 * which LOGIN asks for the init file.
 */
export const shouldLogIn = (from: string, peer: boolean) => from === "listener" && peer;

/*
 * The form's first piece goes at the first status FIRST_AFTER boundaries
 * after the machine's first status; further pieces are paced as all the
 * page's typing is (web/typing.ts SPACING).
 */
export const FIRST_AFTER = 1_000_000n;

/*
 * The login of one machine's life. started reads the settings and queues
 * the form on the page's typing (web/typing.ts) when they and shouldLogIn
 * allow and nothing has armed it before (the worker sends started once,
 * so this only makes a stray second one harmless). Once the form is typed
 * it tells the user; if a key the user types drops it first, it says so.
 */
export class AutoLogin {
  private readonly settings: () => LoginSettings;
  private readonly typing: PacedTyping;
  private readonly notice: (text: string) => void;
  private armed = false;

  constructor(settings: () => LoginSettings, typing: PacedTyping, notice: (text: string) => void) {
    this.settings = settings;
    this.typing = typing;
    this.notice = notice;
  }

  /* The machine started from from, with or without the peer. */
  started(from: string, peer: boolean): void {
    if (this.armed || !shouldLogIn(from, peer)) return;
    this.armed = true;
    const { userName, autoLogin } = this.settings();
    if (!autoLogin) return;
    const form = loginForm(userName);
    this.typing.add(form, {
      wait: FIRST_AFTER,
      typed: () => this.notice(`logged in as ${userName}: the page typed ${form} ` +
        "into the Listener (the user name is set in Settings)"),
      dropped: () => this.notice("the page did not log in: a key was typed first; (login 'name) logs in"),
    });
  }
}
