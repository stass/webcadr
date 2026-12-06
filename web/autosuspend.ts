// SPDX-License-Identifier: MIT
// Copyright (C) 2026 Pooya Parsa <pooya@pi0.io>
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// The session's hold: Pause, Suspend when hidden, the checkpoint taken
// when the tab is hidden, and the question when the page closes, adapted
// from freebsd-unkernel's web/src/autosuspend.ts. Session is the one owner
// of whether the machine is held and why; web/page.ts owns a Session and
// does the saving through its worker, and web/main.ts passes it the
// browser's events (visibilitychange, beforeunload, the Pause button). It
// holds no DOM, so tests/web/autosuspend.test.mjs runs it with fake timers.
//
// Saving the session is a host checkpoint (web/checkpoint.ts holdAndTake,
// design.md 11.2): the worker holds the machine, so it runs no slices, and
// takes the checkpoint, which pairs the image with the disk overlay's
// write-behind pass, and the page hands its answer to Session.saved.
// Stored, the machine stays held until the page releases it; not stored,
// the worker releases it at once. Every save the page makes is one of
// these; what follows the save is the session's state:
//
//   idle                  the machine runs (or none runs)
//   saving, then: Hold    the save is under way; then it is held by Hold
//   saving, then: null    the save is under way; then the machine runs on
//   held, by: Hold        saved; the worker runs no slices until released
//
// Pause, Continue, hiding and showing the tab change `then` while a save is
// under way, so none of them waits for or fails against another's save.
//
// - Hidden: a machine worth keeping (below) on a saved disk is saved at
//   once. With Suspend when hidden off it then runs on; on, it is held
//   while the tab stays hidden. A phone or tablet freezes or discards a
//   background tab whenever it likes, so a timer there may never fire: on
//   phones and tablets the switch is on by default and the save holds at
//   once. On a desktop it is off by default (a machine left working in a
//   background tab is the user's work); turned on, the machine runs on
//   after the save at hiding and is saved again and held after
//   AUTO_SUSPEND_DELAY_S hidden. Shown again with the page alive, a
//   machine held because the tab was hidden goes on. The saved checkpoint
//   stays: the next one (every CHECKPOINT_MS while the machine runs, once
//   a written disk has stayed still for QUIET_MS, or at the next hide or
//   Pause) supersedes it, and a disk write the guest makes after it keeps
//   it from loading, by the overlay's generation. A page the
//   browser kills or discards while held loses nothing: the next load
//   resumes the checkpoint. The hold lasts as long as the tab stays hidden:
//   freeing the machine's memory would mean ending the worker and
//   repeating the whole start, so it is not done.
// - Worth keeping: a machine the user typed into or clicked since it
//   started, or one resumed from a host checkpoint. Only such a machine is
//   saved on hiding or asked about on closing; Pause saves any.
// - A save the core refuses is tried again while the tab stays hidden, at
//   most SAVE_TRIES tries in one hidden spell. After SAVE_FAILURES_MAX
//   saves the storage failed, hiding the tab saves nothing more in this
//   page load. A save that is not stored is one notice from the session
//   (the saved disk's own failure is the storage line's notice).
// - Pause (the Pause button): the same save, then held with the tab shown.
//   It stays paused until Continue (the same button, or the user's key or
//   click on the screen or the palette), whether the tab is hidden and
//   shown or not; the tab can be closed meanwhile without a question, and
//   the next load resumes it. Pause while a hide's save is under way, or
//   while held because the tab was hidden, makes that save or hold Pause's.
// - The question on close (beforeunload): asked while a machine worth
//   keeping runs or is being saved, never while it is held, its session
//   stored. Browsers show their own text, only after the user interacted
//   with the page, and mostly not on phones; nothing can be saved from
//   inside it. A user who stays may just want to go on, so nothing happens
//   by itself: web/main.ts offers Pause for LEAVE_OFFER_MS.

/* How long a desktop tab is hidden before it suspends (when turned on), in seconds. */
export const AUTO_SUSPEND_DELAY_S = 30;
/* A save the core refused is tried again this long after, while the tab stays hidden. */
export const SAVE_RETRY_MS = 1000;
/* Tries per hidden spell. */
export const SAVE_TRIES = 3;
/* Saves the storage failed after which hiding the tab saves nothing more in this page load. */
export const SAVE_FAILURES_MAX = 2;
/*
 * Timers wait while Chrome and Safari ask on leaving, so one this long after
 * the question runs once the user stayed. Firefox asks from its parent
 * process: web/main.ts also waits for the page to have the focus again.
 */
export const LEAVE_STAYED_MS = 500;
/* After the user stayed, the notice that offers Pause shows this long. */
export const LEAVE_OFFER_MS = 9000;

/* A touch device (a coarse pointer) or a mobile user agent. */
export function isMobile(coarsePointer: boolean, userAgent: string): boolean {
  return coarsePointer || /Android|iPhone|iPad|Mobi/i.test(userAgent);
}

/* The Settings switch as stored ("true" or "false" once the user set it): the choice, or null (the device's default). */
export function autoSuspendChoice(stored: string | null): boolean | null {
  return stored === "true" ? true : stored === "false" ? false : null;
}

/* Whether the switch is on: the user's choice, else on for phones and tablets. */
export function autoSuspendOn(choice: boolean | null, mobile: boolean): boolean {
  return choice ?? mobile;
}

/* Seconds hidden before it suspends (0: at once), or null: off. */
export function autoSuspendDelay(choice: boolean | null, mobile: boolean): number | null {
  if (!autoSuspendOn(choice, mobile)) return null;
  return mobile ? 0 : AUTO_SUSPEND_DELAY_S;
}

/* Who holds the machine: Pause, or the hidden tab (Suspend when hidden). */
export type Hold = "pause" | "hidden";

/* The session's one state (the table at the top of this file). */
export type SessionState =
  | { kind: "idle" }
  | { kind: "saving"; then: Hold | null }
  | { kind: "held"; by: Hold };

/* A save's answer (web/checkpoint.ts CheckpointResult): stored, or not, and whether the core refused it (else the storage failed). */
export type SaveResult = { saved: true } | { saved: false; refused: boolean; reason: string };

/* What Session needs from the page; timers are passed in so tests run them by hand. */
export interface SessionHost {
  /*
   * Asks the worker to save the session, holding the machine meanwhile;
   * its answer comes to Session.saved. Stored, the machine stays held
   * until release(); not stored, it already runs on.
   */
  save(): void;
  /* Ends the worker's hold: the machine goes on from the saved state. */
  release(): void;
  /* A machine runs. */
  running(): boolean;
  /* A machine runs whose session can be saved (its disk's changes are saved in this browser). */
  saves(): boolean;
  /* The tab is hidden. */
  hidden(): boolean;
  /* Seconds hidden before the machine is held (0: at once), or null: Suspend when hidden is off; read at each hide. */
  delayS(): number | null;
  /* A line for the page's notices. */
  notice(text: string): void;
  /* The state changed, for the Pause button, the run light and the status line. */
  changed(): void;
  setTimeout(fn: () => void, ms: number): unknown;
  clearTimeout(timer: unknown): void;
}

const IDLE: SessionState = { kind: "idle" };

export class Session {
  #state: SessionState = IDLE;
  readonly #h: SessionHost;
  /* Worth keeping: resumed, or the user's key or click since the machine started. */
  #worth = false;
  /* The one timer: the delay before a hidden tab holds, or a refused save's retry. */
  #timer: unknown = null;
  /* Refused tries in this hidden spell. */
  #tries = 0;
  /* Saves the storage failed in this page load. */
  #failures = 0;

  constructor(host: SessionHost) {
    this.#h = host;
  }

  get state(): SessionState {
    return this.#state;
  }

  /* Paused by hand: the Pause button reads Continue. */
  get paused(): boolean {
    return this.#state.kind === "held" && this.#state.by === "pause";
  }

  /* Pause would do something: a machine whose session can be saved, not already paused or being paused. */
  get canPause(): boolean {
    const s = this.#state;
    return this.#h.saves() && !(s.kind === "held" ? s.by === "pause" : s.kind === "saving" && s.then === "pause");
  }

  /* Ask before the page goes away (beforeunload): a machine worth keeping runs and is not held. */
  get asksOnLeaving(): boolean {
    return this.#h.running() && this.#worth && this.#state.kind !== "held";
  }

  /* A machine started: worth keeping if it resumed a saved session; in a hidden tab it is considered at once. */
  started(resumed: boolean): void {
    this.#reset();
    this.#worth = resumed;
    if (this.#h.hidden()) this.hidden();
  }

  /* The machine ended (its worker answers no more): nothing is saving or held. */
  ended(): void {
    this.#reset();
    this.#worth = false;
  }

  /* The user's own key or click reached the machine: it is worth keeping. */
  touched(): void {
    this.#worth = true;
  }

  /*
   * The tab was hidden: a machine worth keeping is saved, and held as
   * Suspend when hidden says. A save under way that would let the machine
   * run on serves as the hide's save.
   */
  hidden(): void {
    this.#tries = 0;
    const s = this.#state;
    if (!this.#saveOnHide() || !(s.kind === "idle" || (s.kind === "saving" && s.then === null))) return;
    const delayS = this.#h.delayS();
    if (delayS === 0) return this.#start("hidden");
    if (s.kind === "idle") this.#start(null);
    if (delayS !== null) this.#arm(delayS * 1000, "hidden");
  }

  /* The tab is shown again: what the hidden tab would hold goes on, and its timer is dropped. */
  shown(): void {
    this.#cancelTimer();
    const s = this.#state;
    if (s.kind === "saving" && s.then === "hidden") this.#set({ kind: "saving", then: null });
    else if (s.kind === "held" && s.by === "hidden") this.#release();
  }

  /* Pause: save and hold, or make the save or hold under way Pause's. */
  pause(): void {
    if (!this.canPause) return;
    const s = this.#state;
    if (s.kind === "idle") this.#start("pause");
    else if (s.kind === "saving") this.#set({ kind: "saving", then: "pause" });
    else this.#set({ kind: "held", by: "pause" });
  }

  /* Continue (the button, or the user's key or click): a held machine goes on, and one being saved runs on after. */
  continue(): void {
    const s = this.#state;
    if (s.kind === "saving" && s.then !== null) this.#set({ kind: "saving", then: null });
    else if (s.kind === "held") this.#release();
  }

  /* Saving on a hide: a machine worth keeping on a saved disk, while storage failures allow. */
  #saveOnHide(): boolean {
    return this.#h.saves() && this.#worth && this.#failures < SAVE_FAILURES_MAX;
  }

  /* A save under way, or one asked for now, ends held by then (null: running on). */
  #start(then: Hold | null): void {
    if (this.#state.kind === "saving") return this.#set({ kind: "saving", then });
    this.#set({ kind: "saving", then });
    this.#h.save();
  }

  /* The worker's answer to the save under way (the page calls this only while saving). */
  saved(result: SaveResult): void {
    if (this.#state.kind !== "saving") throw new Error("a save's answer with no save under way");
    const { then } = this.#state;
    if (result.saved) {
      if (then === null) this.#release();
      else this.#set({ kind: "held", by: then });
      return;
    }
    /* Not stored: the worker runs the machine on. */
    this.#set(IDLE);
    if (result.refused && then !== "pause" && this.#h.hidden() && ++this.#tries < SAVE_TRIES) {
      /* The core may take it a moment later; a save already due (the delay's) needs no retry. */
      if (this.#timer === null) this.#arm(SAVE_RETRY_MS, then);
      return;
    }
    if (!result.refused) this.#failures++;
    const off = !result.refused && this.#failures === SAVE_FAILURES_MAX
      ? `; after ${SAVE_FAILURES_MAX} failed saves, hiding the tab saves nothing more until the page is loaded again` : "";
    this.#h.notice(`${then === "pause" ? "Not paused" : "The session is not saved"}: ${result.reason}${off}`);
  }

  /*
   * A save due after ms, while the tab stays hidden (shown() drops it). If
   * a save that would run on is under way then, it is held by then instead.
   */
  #arm(ms: number, then: Hold | null): void {
    this.#timer = this.#h.setTimeout(() => {
      this.#timer = null;
      const s = this.#state;
      if (s.kind === "idle" && this.#saveOnHide()) this.#start(then);
      else if (s.kind === "saving" && s.then === null) this.#set({ kind: "saving", then });
    }, ms);
  }

  #release(): void {
    this.#h.release();
    this.#set(IDLE);
  }

  #reset(): void {
    this.#cancelTimer();
    this.#tries = 0;
    this.#set(IDLE);
  }

  #set(state: SessionState): void {
    this.#state = state;
    this.#h.changed();
  }

  #cancelTimer(): void {
    if (this.#timer !== null) this.#h.clearTimeout(this.#timer);
    this.#timer = null;
  }
}
