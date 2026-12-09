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
//
// A cold boot of a release disk (with the peer attached) ends as the
// world's shipped checkpoint does (design.md 11.2; docs/worlds.md 3.6).
// On System 100, once the boot has reached the Listener the page types
// (si:setup-cpt) and Return, which turns on the frame interrupt, so the
// mouse tracks, and makes the screen black on white, then a form that
// clears the screen and prints the boot banner, so the Listener shows only
// the banner, and then the login form. System 304's boot does all that
// itself, so the page types the login form alone (COLD_BOOTS). A key the
// user types first drops what is not yet typed, as it drops the login.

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
 * Listener checkpoint or a cold boot, where nobody is logged in, and only
 * with the peer, which LOGIN asks for the init file.
 */
export const shouldLogIn = (from: string, peer: boolean, release: boolean) =>
  (from === "listener" || (from === "power-on" && release)) && peer;

/*
 * Whether the page sets up a cold boot's Listener (the world's setup in
 * COLD_BOOTS): only on a release disk whose world the table has (release),
 * whose boot the world's shipped checkpoint's build ran, and
 * only with the peer, which answers the boot's request for the date.
 * Without it the boot asks the user for the date; on a disk the user
 * picked the page cannot know what reads. Either way it types nothing.
 */
export const shouldSetUp = (from: string, peer: boolean, release: boolean) => from === "power-on" && peer && release;

/*
 * What the page types after a cold boot, in order. Each wait counts from
 * the status at which the text before it was typed, the first from the
 * machine's first status.
 *
 * The page has no signal that the Listener reads, so it waits the
 * boundaries the checkpoint's build waits
 * (tests/fixtures/100/listener-checkpoint.events): (si:setup-cpt) at
 * 161,000,000, where the reference's recorded session typed it; the
 * banner form 19,000,000 later, once that value is printed. The form
 * clears the Listener's window, prints the boot banner and returns no
 * value, so the screen holds the banner and nothing of what was typed.
 *
 * The waits are provisional on the page: the build runs on deterministic
 * time, the page on the host's clock, so a boot that waits on guest time
 * spends a host-dependent number of boundaries. A cold boot on the page
 * (docs/compatibility.md) shows whether the Listener reads by 161,000,000;
 * a boot slower than the wait only leaves the keys queued in the
 * Listener's input, so the safe direction is a longer wait.
 */
export const COLD_BOOT_SETUP: readonly { text: string; wait: bigint }[] = [
  { text: "(si:setup-cpt)\n", wait: 161_000_000n },
  { text: "(progn (send terminal-io ':clear-screen) (print-herald) (values))\n", wait: 19_000_000n },
];

/*
 * The form's first piece goes at the first status FIRST_AFTER boundaries
 * after the machine's first status; further pieces are paced as all the
 * page's typing is (web/typing.ts SPACING).
 */
export const FIRST_AFTER = 1_000_000n;

/*
 * What the page types after a cold boot of each world's release disk
 * (docs/worlds.md 3.6): the setup before the login, and the login's wait,
 * counted from the status at which the setup's last text was typed, or
 * from the machine's first status when there is no setup. A world the
 * table lacks gets no typing after a cold boot.
 *
 * System 304's login wait is provisional: it is the boundary at which the
 * Listener of the world's checkpoint build, booted without the peer, is
 * idle (docs/worlds.md 3.6), and a boot with the peer asks no date, so it
 * reads no later. A cold boot of System 304 on the page shows whether the
 * Listener reads earlier; a later wait only types later, so it stays
 * until that boot says otherwise.
 */
export type ColdBoot = { setup: readonly { text: string; wait: bigint }[]; loginWait: bigint };
export const COLD_BOOTS: Readonly<Record<string, ColdBoot>> = {
  "100": { setup: COLD_BOOT_SETUP, loginWait: FIRST_AFTER },
  "304": { setup: [], loginWait: 100_000_000n },
};

/* The world's cold boot typing, or undefined for no world, or one the table lacks. */
const coldBootOf = (world: string | null): ColdBoot | undefined =>
  world !== null && Object.hasOwn(COLD_BOOTS, world) ? COLD_BOOTS[world] : undefined;

/*
 * The typing at the start of one machine's life. started queues a cold
 * boot's setup (the world's in COLD_BOOTS) when shouldSetUp allows, then reads the
 * settings and queues the login form on the page's typing (web/typing.ts)
 * when they and shouldLogIn allow, and only when nothing has armed it
 * before (the worker sends started once, so this only makes a stray
 * second one harmless). Once a text is typed it tells the user; if a key
 * the user types drops it first, it says so.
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

  /*
   * The machine started from from, with or without the peer, on the
   * release disk of world, or on a disk that is no release disk (null).
   */
  started(from: string, peer: boolean, world: string | null): void {
    if (this.armed) return;
    this.armed = true;
    const boot = coldBootOf(world);
    const release = boot !== undefined;
    if (boot !== undefined && shouldSetUp(from, peer, release)) this.setUp(boot.setup);
    if (!shouldLogIn(from, peer, release)) return;
    const { userName, autoLogin } = this.settings();
    if (!autoLogin) return;
    const form = loginForm(userName);
    this.typing.add(form, {
      wait: from === "power-on" && boot !== undefined ? boot.loginWait : FIRST_AFTER,
      typed: () => this.notice(`logged in as ${userName}: the page typed ${form} ` +
        "into the Listener (the user name is set in Settings)"),
      dropped: () => this.notice("the page did not log in: a key was typed first; (login 'name) logs in"),
    });
  }

  /* Queues a world's setup (System 100's is COLD_BOOT_SETUP); a key that drops any of it before the last text is typed is told once. */
  private setUp(setup: ColdBoot["setup"]): void {
    let told = false;
    const dropped = () => {
      if (told) return;
      told = true;
      this.notice("the page did not finish setting up the cold-booted Listener: a key was typed first; " +
        "(si:setup-cpt) turns the mouse on");
    };
    const last = setup.length - 1;
    setup.forEach(({ text, wait }, i) => this.typing.add(text, {
      wait,
      dropped,
      typed: i === last ? () => this.notice("the page typed (si:setup-cpt) and (print-herald) " +
        "into the cold-booted Listener, as the shipped checkpoint's build does") : undefined,
    }));
  }
}
