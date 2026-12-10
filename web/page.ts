// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// The development page's logic (design.md 10.3), apart from the document
// it runs in: web/main.ts finds the elements, the canvas and the worker
// and hands them here, and Node tests hand fakes (tests/web/page-surface.test.mjs).
//
// The page is never blank: the status line says what it is doing from
// the first script on (web/index.html), and every failure, in the page
// or the worker, ends in Page.fail, which keeps the first failure on the
// status line and adds any later one as a notice. The page starts the
// machine as soon as it is wired, on the release disk, from the best saved
// state that applies (web/checkpoint.ts resume). A worker holds one
// machine for its life, so Reset, Cold boot and Boot image each end the
// machine with its worker and start the next in a new one (Page.restart).
// The storage line says whether the disk's changes are saved in the
// browser (design.md 10.2). Through the worker, the page exports the disk
// and says when the page is hidden. It owns the session's hold
// (Page.session, web/autosuspend.ts): Pause, Suspend when hidden and the
// checkpoint on hiding save through the worker, and while the machine is
// held the Pause button reads Continue, the run light and the status line
// say paused, and the user's key or click continues it. It takes the
// user's uploads and asks about the guest's downloads (web/transfers.ts),
// and types the Help and Demos panels' forms for the user (typeText).
// The test hook (Page.testHook) is a narrow interface a browser test
// drives the page through; web/main.ts exposes it only when the page's
// URL asks for it (testHookWanted).

import type { Input, Send } from "./input.ts";
import type { InputEvent, RunStatus, StopReport, Tier } from "./machine.ts";
import { SHEET_HEIGHT, SHEET_WIDTH, type SheetPoint } from "./pointer.ts";
import { SPEED_TITLE, SpeedMeter, speedText } from "./speed.ts";
import { sameWatch, watchFor, type InsideSink, type MachineState, type Shown } from "./inside-view.ts";
import { CADET_KEYS } from "./keymap.ts";
import { AutoLogin, type LoginSettings } from "./login.ts";
import { DEFAULT_WORLD } from "./worlds.ts";
import { Session } from "./autosuspend.ts";
import { checkFrame, checkInside, checkPageMessage, RESET_TEXT, DISK_MAX_BYTES, type DiskChoice, type DiskMessage, type DownloadAnswer,
  type FileMessage, type PageMessage, SCREEN_HEIGHT, type StartMessage, type Watch, type WorkerMessage } from "./protocol.ts";
import { Screen, type RowSpan } from "./screen.ts";
import { type PersistenceManager, requestPersistence } from "./storage.ts";
import { Transfers, type UserFile } from "./transfers.ts";
import { PacedTyping } from "./typing.ts";
import type { SharedRun } from "./share.ts";

/* The notices the page keeps; older ones are dropped, and the list's title says how many. */
export const NOTICES_KEPT = 50;

/* The suffix of a failure on the status line; web/index.html's early handler writes the same. */
export const RESTART_HINT = " (reload the page to start again)";

/* The name an exported disk image is offered under. */
export const EXPORT_NAME = "webcadr-disk.img";

/* What Reset asks before the page starts a fresh machine on the running disk, its saved session and changes discarded. */
export const RESET_QUESTION = "Discard your saved session and disk changes and start a fresh machine?";

/* What Reset asks in a shared link's session (web/share.ts), which has nothing saved to discard. */
export const SHARED_RESET_QUESTION = "Start a fresh machine? Like this shared link's session it saves nothing, and your " +
  "saved session stays as it is; the link's code does not run again.";

/* What Cold boot asks before the page boots the disk from power-on, its saved changes kept. */
export const COLD_BOOT_QUESTION = "Boot your disk from power-on? This takes about a minute; the screen starts white on " +
  "black, and once the Listener is up the page types (si:setup-cpt) and (print-herald), as the shipped checkpoint has.";

const mebibytes = (bytes: number) => `${(bytes / 2 ** 20).toFixed(1)} MiB`;

/* The query parameter that exposes the test hook, and the global it is exposed as. */
export const TEST_HOOK_PARAMETER = "test-hook";
export const TEST_HOOK_GLOBAL = "webcadrTestHook";

/* The elements and services the page drives; web/main.ts passes the document's, tests pass fakes. */
export interface PageView {
  status: Pick<HTMLElement, "textContent" | "className" | "title">;
  notices: Pick<HTMLElement, "append" | "children" | "firstElementChild" | "title">;
  /* Reset, Cold boot and Boot image: enabled once the page is wired, and still after a failure, from which they start again. */
  restartButtons: Pick<HTMLButtonElement, "disabled">[];
  /* A new worker running web/worker.ts, for each machine the page starts. */
  newWorker(): WorkerPort;
  /* Whether the worker offers T1's module to the machine: false on a page whose URL carries tier=0 (wantsT1). */
  offerT1: boolean;
  document: Pick<Document, "createElement" | "visibilityState">;
  /* Runs paint at the next animation frame. */
  requestFrame(paint: () => void): void;
  /* Paints the screen's rows from span.top up to span.bottom on the canvas. */
  draw(span: RowSpan): void;
  /* The storage line: whether the disk's changes are saved in this browser. */
  storage: Pick<HTMLElement, "textContent">;
  /* Enabled once the machine runs while no export is outstanding. */
  exportButton: Pick<HTMLButtonElement, "disabled">;
  /* The run light on the monitor's chin: its class and words follow the page's phase (Page.showPhase). */
  light: Pick<HTMLElement, "className" | "title" | "setAttribute">;
  /* The who-line's speed against a CADR (web/speed.ts): shown while the machine runs steps, else empty (Page.showSpeed). */
  speed: Pick<HTMLElement, "textContent" | "title">;
  /* The screen: its data-phase is the page's phase (Page.showPhase), which the style reads for its pointer. */
  screen: Pick<HTMLElement, "dataset">;
  /* Asks the user a yes-or-no question (window.confirm). */
  confirm(question: string): boolean;
  /* Asks the user about a finished download (web/transfers.ts); closing the question answers discard. */
  ask(question: string): Promise<DownloadAnswer>;
  /* Hands the bytes, the parts in order, to the browser's save, offered under name. */
  save(parts: (ArrayBuffer | Uint8Array<ArrayBuffer>)[], name: string): void;
  /* navigator.storage, absent where the browser has none. */
  persistence: PersistenceManager | undefined;
  /* The Help and Demos panels' Type it and Run buttons: enabled only while the machine runs (Page.showPhase). */
  typeButtons: Pick<HTMLButtonElement, "disabled">[];
  /* Reads the login settings (web/login.ts) when the machine starts. */
  login: () => LoginSettings;
  /* Pause, which reads Continue while paused (Page.showSession). */
  pauseButton: Pick<HTMLButtonElement, "textContent" | "disabled">;
  /* Seconds a hidden tab waits before the machine is held (0: at once), or null: Suspend when hidden is off. */
  suspendDelay(): number | null;
  /* The Inside view (web/inside-view.ts), fed the run statuses, the speed and the inside messages; absent, nothing is drawn. */
  inside?: InsideSink;
  /* Told each started machine's disk's world (web/worlds.ts), null for a disk that has none, so the page's texts can follow it. */
  world?: (world: string | null) => void;
}

/* The worker as the page uses it. */
export type WorkerPort = Pick<Worker, "postMessage" | "onmessage" | "onmessageerror" | "onerror" | "terminate">;

/* Loading: the page is not yet wired. Failed is derived from the page's first failure, until a restart. */
type Progress = "loading" | "starting" | "running";
export type Phase = Progress | "failed";

/* The run light's class and words in each phase: one entry a phase, so a new phase needs its own. */
const OFF = { state: "off", words: "Run light off: the machine is not running" };
const LIGHT: Record<Phase, { state: string; words: string }> = {
  loading: OFF, starting: OFF,
  running: { state: "on", words: "Run light on: the machine is running" },
  failed: { state: "failed", words: "Run light red: the machine has stopped or the page failed" },
};
/* The run light while a running machine is held (Page.session): its session is saved and it runs no steps. */
const PAUSED = { state: "paused", words: "Run light amber: the machine is paused, its session saved" };

/* PointerEvent.buttons, which the hook's mouse takes: primary 1, secondary 2, auxiliary 4. */
const POINTER_BUTTONS_MAX = 7;

/* What the test hook reports; plain JSON, the run's counts as decimal strings. */
export interface HookStatus {
  phase: Phase;
  statusLine: string;
  failure: string | null;
  storage: string;
  frames: number;
  /* The tier the machine runs (web/machine.ts Tier): 0 until the worker reports T1's module offered. */
  tier: Tier;
  run: { steps: string; icount: string; vtime: string; idle: boolean; compiledSteps: string;
    arrow: SheetPoint | null } | null;
  /* The who-line's speed against a CADR (web/speed.ts), null while it shows none. */
  speed: number | null;
  /* The Inside view: the latest inside message's sample count, and the messages taken (docs/inside-view.md 13). */
  inside: { samples: number; messages: number };
  notices: string[];
  /* The running disk's world (web/worlds.ts), as the worker's started message names it; null before then or for none. */
  world: string | null;
}

/*
 * The test hook: what a browser test reads and does through the page.
 * Keys and the mouse go through the page's own Keyboard and Mouse, so the
 * worker sees them exactly as it sees the user's (and only while the
 * machine runs); each key the hook holds is its own source, released by
 * key(name, false) or by anything that releases every key (focus loss).
 */
export interface TestHook {
  status(): HookStatus;
  /* SHA-256, hex, of Screen.pbm(): equal to the digest of what `lm boot --screen` writes for the same screen. */
  screenDigest(): Promise<string>;
  /*
   * SHA-256, hex, of Screen.rowPixels(top, bottom): the rows from top up
   * to bottom, so a test can leave out the who-line's clock.
   */
  rowsDigest(top: number, bottom: number): Promise<string>;
  heldWords(): number[];
  heldSwitches(): number;
  /*
   * Presses (down) or releases the Space Cadet key name. Like the user's
   * keys, a press reaches the worker only while the machine runs.
   */
  key(name: string, down: boolean): void;
  /*
   * A pointer event: whole or fractional motion in CSS pixels, which the
   * page's Mouse divides by the scale the screen is shown at, and
   * PointerEvent.buttons (0 to 7).
   */
  mouse(dx: number, dy: number, buttons: number): void;
}

/* The query parameter whose value 0 makes the worker offer no T1 module (web/t1.ts). */
export const TIER_PARAMETER = "tier";

/* Whether the page's query string lets the worker offer T1's module: every page but one carrying tier=0. */
export const wantsT1 = (search: string) => new URLSearchParams(search).get(TIER_PARAMETER) !== "0";

/* Whether the page's query string asks for the test hook. */
export const testHookWanted = (search: string) => new URLSearchParams(search).has(TEST_HOOK_PARAMETER);

/* The bytes of a picked file of at most max bytes, refused by its size before it is read. */
export function fileBytes(file: Pick<File, "name" | "size" | "arrayBuffer">, max: number): Promise<ArrayBuffer> {
  if (file.size > max) return Promise.reject(new Error(`${file.name}: larger than ${max} bytes`));
  return file.arrayBuffer();
}

/*
 * The checks of what the page keeps or shows from a worker message, each
 * field's type, so a malformed message fails the page rather than reach
 * the status line or the hook (a frame has web/protocol.ts checkFrame).
 */
const isRecord = (value: unknown): value is Record<string, unknown> => typeof value === "object" && value !== null;

function isRunStatus(value: unknown): value is RunStatus {
  return isRecord(value) && typeof value.steps === "bigint" && typeof value.icount === "bigint" &&
    typeof value.vtime === "bigint" && Number.isFinite(value.stepsPerSecond) && typeof value.idle === "boolean" &&
    (value.tier === 0 || value.tier === 1) && typeof value.compiledSteps === "bigint" &&
    (value.arrow === null || isSheetPoint(value.arrow));
}

const isSheetPoint = (value: unknown): value is SheetPoint => isRecord(value) &&
  Number.isInteger(value.x) && Number.isInteger(value.y) && (value.x as number) >= 0 &&
  (value.x as number) < SHEET_WIDTH && (value.y as number) >= 0 && (value.y as number) < SHEET_HEIGHT;

function isStopReport(value: unknown): value is StopReport {
  if (!isRecord(value) || typeof value.steps !== "bigint") return false;
  switch (value.kind) {
    case "halt": return Number.isInteger(value.upc) && (value.upc as number) >= 0;
    case "error": return typeof value.message === "string";
    case "budget": return true;
    default: return false;
  }
}

/* A world's release disk, which the worker fetches and checks with the boot PROM. */
const release = (world: string) => async (): Promise<DiskChoice> => ({ kind: "release", world });

/* What a start asks of the worker beside its disk (web/protocol.ts StartMessage). */
type StartOptions = Pick<StartMessage, "coldBoot" | "discard" | "unsaved">;
/* The start the page makes by itself: the disk's saved session resumed when one applies, nothing discarded. */
const RESUME: StartOptions = { coldBoot: false, discard: false, unsaved: false };

/* Where a machine can start from (web/checkpoint.ts StartPoint). */
const STARTS: ReadonlySet<unknown> = new Set(["checkpoint", "listener", "power-on"]);

/* An export's answer: the disk's bytes, or none and why. */
function isDiskImage(value: Record<string, unknown>): boolean {
  return value.image instanceof ArrayBuffer || (value.image === null && typeof value.reason === "string");
}

/* What an error or rejection carries, as a line of text. */
const describe = (value: unknown) => (value instanceof Error ? `${value.name}: ${value.message}` : String(value));

export class Page {
  readonly screen = new Screen();
  private readonly view: PageView;
  private readonly input: Input;
  /* The running machine's worker; restart replaces it. */
  private worker: WorkerPort | null = null;
  /* The running machine's disk, read again for Cold boot; every start sets it. */
  private disk: () => Promise<DiskChoice> = release(DEFAULT_WORLD.name);
  /*
   * The running machine's session leaves the saved one alone (a shared
   * link's, web/share.ts): Reset and Cold boot then start unsaved too, and
   * only a World choice or a picked disk returns to saving.
   */
  private unsaved = false;
  /* The running machine's disk is a release disk: only there does the page log in or set up a cold boot. */
  private onRelease = false;
  /* The running machine's disk's world, from its started message; null until then, or for a disk with none. */
  private world: string | null = null;
  /* A World choice's start, waiting for the running session's save to be answered (bootWorld). */
  private leaving: (() => Promise<void>) | null = null;
  private progress: Progress = "loading";
  private failure: string | null = null;
  private readonly kept: string[] = [];
  private noticesDropped = 0;
  private lastRun: RunStatus | null = null;
  private readonly speed = new SpeedMeter();
  /* The started message's note (a resumed session), kept on the status line after the run state; "" when none. */
  private startNote = "";
  /* The rows applied and not yet painted, and the frame to acknowledge once they are; null when none waits. */
  private unpainted: { span: RowSpan | null; serial: number } | null = null;
  private frames = 0;
  /*
   * The Inside view's messages taken from this machine's worker: the latest
   * one's sample count and how many; and whether one was dropped, which the
   * page says once (docs/inside-view.md 11).
   */
  private inside = { samples: 0, messages: 0 };
  private insideDropped = false;
  /* What of the Inside view web/main.ts says is shown (showInside), and the watch last sent to this machine's worker. */
  private insideShown: Shown = { rail: false, view: null, slow: false };
  /* The FEF the latest inside message's sample stands in, null when none: a held machine's listing lists it. */
  private heldIn: number | null = null;
  private watched: Watch | null = null;
  /* The worker's last word on the saved disk, and the browser's answer to the request that it keep it. */
  private storage: { saved: boolean; text: string } | null = null;
  private persistence: string | null = null;
  /* The started message's word: the running machine's session can be saved (it runs on a saved disk). */
  private checkpoints = false;
  /* The mouse switches last posted, so motion is told from a press or release. */
  private switches = 0;
  /*
   * Whether the machine is held and why (web/autosuspend.ts): main.ts
   * passes it the tab's visibility, the Pause button and beforeunload; the
   * page tells it each machine's start and end and the user's input.
   */
  readonly session: Session;
  /*
   * The transfers, the page's typing and its login belong to one machine,
   * and beginMachine makes them anew for each, the transfers posting only
   * to their own machine's worker: what the page had queued for one
   * machine never reaches the next.
   */
  private transfers!: Transfers;
  /* All the page's own typing, the login's and the Help and Demos panels', in one queue (web/typing.ts). */
  private typing!: PacedTyping;
  private login!: AutoLogin;

  /* makeInput wires the page's input to send, which posts only while the machine runs. */
  constructor(view: PageView, makeInput: (send: Send) => Input) {
    this.view = view;
    this.session = new Session({
      save: () => this.postDisk({ type: "suspend" }),
      release: () => this.postDisk({ type: "continue" }),
      running: () => this.phase === "running",
      saves: () => this.phase === "running" && this.checkpoints && this.storage?.saved === true,
      hidden: () => this.view.document.visibilityState === "hidden",
      delayS: () => this.view.suspendDelay(),
      notice: (text) => this.notice(text),
      changed: () => this.showSession(),
      setTimeout: (fn, ms) => setTimeout(fn, ms),
      clearTimeout: (timer) => clearTimeout(timer as ReturnType<typeof setTimeout>),
    });
    this.showSession();
    this.input = makeInput((event) => this.send(event));
    this.beginMachine();
  }

  /* The page's state of one machine's life, as before its start; this.worker is that machine's worker. */
  private beginMachine(): void {
    const worker = this.worker;
    this.transfers = new Transfers({
      /* A file read for an ended machine is dropped, not posted to the next (its upload stays unanswered). */
      post: (message, transfer) => {
        if (this.worker === worker) this.postFile(message, transfer);
      },
      notice: (text) => this.notice(text),
      ask: (question) => this.view.ask(question),
      save: (parts, name) => this.view.save(parts, name),
    });
    this.typing = new PacedTyping((text) => this.input.type(text));
    this.login = new AutoLogin(this.view.login, this.typing, (text) => this.notice(text));
    this.lastRun = null;
    this.startNote = "";
    this.unpainted = null;
    this.frames = 0;
    this.inside = { samples: 0, messages: 0 };
    this.insideDropped = false;
    /* A worker starts with a null watch (docs/inside-view.md 4.1). */
    this.watched = null;
    this.heldIn = null;
    this.view.inside?.machine();
    this.storage = null;
    this.checkpoints = false;
    this.switches = 0;
  }

  /*
   * Types text into the machine for the user (the Help and Demos panels' Type it and Run),
   * after whatever the page is typing already (the login's form); while
   * the machine is not running it types nothing, as its buttons are then
   * disabled.
   */
  typeText(text: string): void {
    if (this.phase !== "running") return;
    this.session.touched();
    this.session.continue();
    this.typing.add(text, { dropped: () => this.notice("the page stopped typing: a key was typed first") });
  }

  /*
   * The one failure function: whatever failed, in the page or the worker,
   * ends here. The first failure stays on the status line with how to go
   * on; a later one is added as a notice, so the cause is not overwritten.
   * Input stops reaching the worker until a restart starts another machine.
   */
  fail(text: string): void {
    if (this.failure !== null) return this.notice(`also failed: ${text}`);
    this.failure = text;
    this.endMachine();
    this.view.status.textContent = text + RESTART_HINT;
    this.view.status.title = "";
    this.view.status.className = "failed";
    this.showPhase();
  }

  notice(text: string): void {
    const item = this.view.document.createElement("li");
    item.textContent = text;
    this.view.notices.append(item);
    this.kept.push(text);
    if (this.kept.length > NOTICES_KEPT) {
      this.kept.shift();
      this.view.notices.firstElementChild?.remove();
      this.noticesDropped++;
    }
    this.view.notices.title = this.noticesDropped > 0 ? `${this.noticesDropped} older notices dropped` : "";
  }

  /* Every page error and unhandled rejection on global fails the page. */
  watch(global: Pick<Window, "addEventListener">): void {
    global.addEventListener("error", (event) => this.fail(`page error: ${event.message || "an error with no message"}`));
    global.addEventListener("unhandledrejection", (event) => this.fail(`page error: ${describe(event.reason)}`));
  }

  /* Takes the worker's messages and failures; the page posts to it from here on. */
  connect(worker: WorkerPort): void {
    this.worker = worker;
    worker.onmessage = (event: MessageEvent) => this.take(event.data);
    worker.onmessageerror = () => this.fail("a message from the worker could not be read");
    /* A worker whose script did not load reports no message. */
    worker.onerror = (event: ErrorEvent) => {
      /* Handled here: not reported again at the page's window, which would fail the page twice. */
      event.preventDefault();
      this.fail(`the worker failed: ${event.message || "its script did not load or stopped with no message"}`);
    };
  }

  /* Takes one message from the worker. */
  take(data: unknown): void {
    if (typeof data !== "object" || data === null) return this.fail("the worker sent a message that is not an object");
    const message = data as WorkerMessage;
    switch (message.type) {
      case "started":
        if (!STARTS.has(message.from) || typeof message.peer !== "boolean" || typeof message.note !== "string" ||
          typeof message.checkpoints !== "boolean" || (message.world !== null && typeof message.world !== "string"))
          return this.fail("the worker sent a malformed started message");
        /*
         * A key or button held before the machine ran was never pressed in
         * it.
         */
        this.input.releaseAll();
        this.advance("running");
        this.startNote = message.note;
        this.setStatus(this.withNote("running"), this.noteDetail());
        this.view.exportButton.disabled = false;
        this.checkpoints = message.checkpoints;
        this.session.started(message.from === "checkpoint");
        this.world = message.world;
        this.view.world?.(message.world);
        return this.login.started(message.from, message.peer, this.onRelease ? message.world : null);
      case "status": {
        if (!isRunStatus(message.status)) return this.fail("the worker sent a malformed status message");
        const s = (this.lastRun = message.status);
        /* A failed page posts no keys, so it types nothing. */
        if (this.failure === null) this.typing.status(s.icount);
        /* The run state on the line; the counters behind it, for the curious, on hover. */
        this.setStatus(this.runText(), this.noteDetail() + `steps ${s.steps}, macroinstructions ${s.icount}, ` +
          `vtime ${s.vtime} us, ${Math.round(s.stepsPerSecond).toLocaleString()} steps/s, frames ${this.frames}, ` +
          (s.tier === 1 ? `compiled microcode on (${s.compiledSteps} steps)` : "emulator alone"));
        if (this.runningSteps) {
          const at = performance.now();
          this.speed.sample(at, s.steps);
          this.view.inside?.status(s, at);
        }
        return this.showSpeed();
      }
      case "frame":
        return this.takeFrame(message);
      case "notice":
        if (typeof message.text !== "string") return this.fail("the worker sent a malformed notice message");
        return this.notice(message.text);
      case "storage":
        if (typeof message.saved !== "boolean" || typeof message.text !== "string")
          return this.fail("the worker sent a malformed storage message");
        this.showStorage({ saved: message.saved, text: message.text });
        return this.showSession();
      case "suspended":
        return this.suspended(message);
      case "disk-image":
        if (!isDiskImage(message)) return this.fail("the worker sent a malformed disk-image message");
        this.view.exportButton.disabled = false;
        if (message.image === null) return this.notice(`export refused: ${message.reason}`);
        try {
          this.view.save([message.image], EXPORT_NAME);
        } catch (error) {
          /* Not a page failure: in a session whose disk is in memory only, export is the way to keep it. */
          return this.notice(`export failed: the browser did not take the disk image (${describe(error)})`);
        }
        return this.notice(`the disk image, ${message.image.byteLength.toLocaleString()} bytes ` +
          `(${mebibytes(message.image.byteLength)}), is offered for saving as ${EXPORT_NAME}`);
      case "uploaded":
        if (typeof message.name !== "string" || (message.refused !== null && typeof message.refused !== "string"))
          return this.fail("the worker sent a malformed uploaded message");
        return this.transfers.uploadAnswered(message.refused);
      case "download":
        if (!Number.isInteger(message.id) || typeof message.name !== "string" || typeof message.size !== "number")
          return this.fail("the worker sent a malformed download message");
        return this.transfers.downloadFinished(message.id, message.name, message.size);
      case "download-file":
        return this.transfers.downloadBytes(message.id, message.parts);
      case "inside": {
        /* Checked before any of it is kept; the page keeps only its count for the test hook. */
        const refused = checkInside(message);
        if (refused === null) {
          this.inside = { samples: message.samples, messages: this.inside.messages + 1 };
          this.view.inside?.message(message);
          /* A held machine's listing follows the function its latest sample stands in (web/inside-view.ts watchFor). */
          this.heldIn = message.now?.kind === "fef-pointer" ? message.now.address : null;
          this.sendWatch();
        } else if (!this.insideDropped) {
          this.insideDropped = true;
          this.notice(`a Monitor message is dropped: ${refused}`);
        }
        return;
      }
      case "stop": {
        if (!isStopReport(message.report)) return this.fail("the worker sent a malformed stop message");
        const r = message.report;
        const what = r.kind === "halt" ? `halted at micro-PC ${r.upc.toString(8)}` :
          r.kind === "error" ? r.message : "the step limit is reached";
        return this.fail(`stopped after ${r.steps} steps: ${what}`);
      }
      default:
        return this.fail(`the worker sent an unknown message ${String((message as { type?: unknown }).type)}`);
    }
  }

  /*
   * The page is wired: it starts the machine on world's release disk at once,
   * from the disk's saved session when one pairs with the saved disk, else
   * from the shipped Listener checkpoint, else from power-on
   * (web/checkpoint.ts resume; the worker's notice says which). Started
   * unsaved, for a shared link, it starts as on a disk with nothing saved,
   * from the shipped Listener checkpoint, and saves nothing. A page that
   * has already failed starts nothing.
   */
  ready(world: string, { unsaved = false }: { unsaved?: boolean } = {}): void {
    if (this.failure !== null) return;
    for (const button of this.view.restartButtons) button.disabled = false;
    void this.restart(release(world), { ...RESUME, unsaved });
  }

  /*
   * The user's World choice: a machine on that world's release disk,
   * started as the page starts by itself, from its saved session when one
   * applies. Nothing is asked: the running session is saved first, as
   * Pause saves it, when it can be, so choosing its world again resumes it
   * (docs/worlds.md 3.6, 4); the new machine starts once the save is
   * answered, whether it was kept or refused. A page not yet wired starts
   * nothing; ready starts the chosen world.
   */
  bootWorld(world: string): Promise<void> {
    if (this.progress === "loading") return Promise.resolve();
    const start = () => this.restart(release(world), RESUME);
    if (!this.session.canPause) return start();
    this.leaving = start;
    this.session.pause();
    return Promise.resolve();
  }

  /*
   * The user's Reset, once confirmed: a fresh machine on the running
   * machine's disk, its saved session and changes discarded first. The
   * release disk then starts from the shipped Listener checkpoint; a picked
   * disk, which has none, from power-on. So Reset also clears a picked
   * disk's saved overlay that the worker refused. In a shared link's
   * session it discards nothing: the fresh machine is unsaved too.
   */
  reset(): Promise<void> {
    const unsaved = this.unsaved;
    if (!this.view.confirm(unsaved ? SHARED_RESET_QUESTION : RESET_QUESTION)) return Promise.resolve();
    return this.restart(this.disk, { coldBoot: false, discard: !unsaved, unsaved });
  }

  /* The user's Cold boot, once confirmed: the running machine's disk booted from power-on, its saved changes kept. */
  coldBoot(): Promise<void> {
    if (!this.view.confirm(COLD_BOOT_QUESTION)) return Promise.resolve();
    return this.restart(this.disk, { coldBoot: true, discard: false, unsaved: this.unsaved });
  }

  /*
   * The user's Boot image: a machine on the picked disk file, read here
   * (bounded by its size first) and again for a later Cold boot, resumed
   * from its own saved session when one applies; or a notice to pick one.
   */
  bootPicked(file: Pick<File, "name" | "size" | "arrayBuffer"> | undefined): Promise<void> {
    if (file === undefined) {
      this.notice("Boot image: choose a disk image first");
      return Promise.resolve();
    }
    return this.restart(async () => ({ kind: "user", bytes: await fileBytes(file, DISK_MAX_BYTES) }), RESUME);
  }

  /*
   * Ends the machine, if one runs, and starts another from choose in a new
   * worker. Terminating the old worker ends its run, drops its messages and
   * releases its storage lock; disk writes it had not yet saved are lost,
   * as when the tab closes. The screen goes dark as at power-on, the
   * page's state of the old machine goes, and so does a failure: a restart
   * is the way on from a stopped machine.
   */
  private restart(choose: () => Promise<DiskChoice>, options: StartOptions): Promise<void> {
    /* A start that waited on the old machine's save is superseded by this one. */
    this.leaving = null;
    const old = this.worker;
    if (old !== null) {
      old.onmessage = old.onmessageerror = old.onerror = null;
      old.terminate();
      this.worker = null;
      /* A failed page has told the view already, and a page not yet wired has had no machine. */
      if (this.failure === null && this.progress !== "loading") this.endMachine();
    }
    this.failure = null;
    this.view.status.className = "";
    this.view.exportButton.disabled = true;
    this.view.storage.textContent = "Disk: not opened yet";
    this.connect(this.view.newWorker());
    this.beginMachine();
    /* Before the first machine the screen is already as at power-on. */
    if (old !== null) {
      this.screen.clear();
      this.view.draw({ top: 0, bottom: SCREEN_HEIGHT });
    }
    this.disk = choose;
    this.unsaved = options.unsaved;
    return this.start(choose, options);
  }

  /*
   * Hands the disk choice to the worker, which takes a user disk's buffer,
   * fetches and checks the assets and starts the machine; an asset it
   * cannot fetch or check comes back as a stop report, which fails the
   * page. Any failure to read or post the choice fails the page as not
   * started. A restart while the disk is read abandons this start: it
   * posts nothing and reports nothing.
   */
  private async start(choose: () => Promise<DiskChoice>, options: StartOptions): Promise<void> {
    const worker = this.worker;
    this.advance("starting");
    this.setStatus("loading");
    try {
      const disk = await choose();
      if (this.worker !== worker) return;
      this.onRelease = disk.kind === "release";
      this.world = null;
      /* Every world's release disk's MCR1 is microcode 323, whose routine names the page ships (web/micro-labels.ts). */
      this.view.inside?.microload(disk.kind === "release");
      this.post({ type: "start", disk, stepLimit: 0, offerT1: this.view.offerT1, ...options }, disk.kind === "user" ? [disk.bytes] : []);
    } catch (error) {
      if (this.worker !== worker) return;
      return this.fail(`not started: ${describe(error)}`);
    }
    this.setStatus("loading the assets and starting");
  }

  /*
   * The user's Export disk: the worker answers with a disk-image message.
   * One export at a time, since each holds a copy of the whole disk until
   * the browser has saved it. It stays available after a failure, since
   * the worker still holds the disk.
   */
  exportDisk(): void {
    this.view.exportButton.disabled = true;
    this.postDisk({ type: "export" });
  }

  /*
   * Runs a shared link's code the user agreed to run (web/share.ts): types
   * it, or uploads its file and, once the worker has taken that upload,
   * types the form that loads it. Nothing is typed when the machine is not
   * running or the upload is refused (Transfers says why, a file of that
   * name uploaded already among the reasons); an upload whose machine ended
   * first is never answered, so nothing reaches the next machine.
   */
  runShared(run: SharedRun): Promise<boolean> {
    return this.uploadAndType(run.kind === "load" ? [{ name: run.name, bytes: run.bytes }] : [], run.text,
      "the shared code");
  }

  /*
   * Uploads files to the upload store, as the Upload command does, and once
   * the worker has taken every one, types text; answers whether it typed.
   * Otherwise nothing is typed, and a notice naming what says why.
   */
  async uploadAndType(files: readonly { name: string; bytes: Uint8Array<ArrayBuffer> }[], text: string,
    what: string): Promise<boolean> {
    const notRun = (why: string) => {
      this.notice(`${what} was not run: ${why}`);
      return false;
    };
    if (this.phase !== "running") return notRun("the machine is not running");
    const refused = this.transfers.batchRefusal(files.map(({ name, bytes }) => ({ name, size: bytes.byteLength })));
    if (refused !== null) return notRun(refused);
    const taken = await this.transfers.upload(files.map(({ name, bytes }) => ({ name, size: bytes.byteLength,
      arrayBuffer: async () => bytes.slice().buffer })));
    if (!taken.every(Boolean))
      return notRun(files.length === 1 ? "its file was not uploaded" : "its files were not all uploaded");
    this.typeText(text);
    return true;
  }

  /* Whether this machine's upload store holds a file of that name, ignoring case. */
  uploadedAlready(name: string): boolean {
    return this.transfers.has(name);
  }

  /* The user's files, dropped or picked, for the upload store: taken one at a time, in order. */
  upload(files: Iterable<UserFile>): Promise<boolean[]> {
    return this.transfers.upload(files);
  }

  /* The page is hidden and may be closed at any time: the worker saves the disk's changes at once rather than within a second. */
  hidden(): void {
    if (this.progress === "running") this.postDisk({ type: "hidden" });
  }

  /*
   * The worker's answer to the session's suspend message (web/autosuspend.ts
   * Session.saved). A malformed one fails the page, as does one nothing
   * asked for while the page is working; a failed page has ended its
   * machine, so an answer still coming then is ignored.
   */
  private suspended(message: Record<string, unknown>): void {
    if (this.session.state.kind !== "saving") {
      if (this.failure === null) this.fail("the worker sent a suspended message nothing asked for");
      return;
    }
    const { saved, refused, reason } = message;
    if (saved === true) return this.session.saved({ saved });
    if (saved !== false || typeof refused !== "boolean" || typeof reason !== "string")
      return this.fail("the worker sent a malformed suspended message");
    this.session.saved({ saved, refused, reason });
  }

  /* The machine has ended: the session holds nothing, and its worker answers no more. */
  private endMachine(): void {
    this.session.ended();
  }

  /* The test hook over this page; web/main.ts exposes it when testHookWanted. */
  testHook(): TestHook {
    return {
      status: () => this.hookStatus(),
      screenDigest: () => this.digest(this.screen.pbm()),
      rowsDigest: async (top, bottom) => this.digest(this.screen.rowPixels(top, bottom)),
      heldWords: () => this.input.keyboard.heldWords(),
      heldSwitches: () => this.input.mouse.heldSwitches(),
      key: (name, down) => {
        if (typeof name !== "string" || !CADET_KEYS.has(name)) throw new RangeError(`no Space Cadet key is named ${String(name)}`);
        if (typeof down !== "boolean") throw new TypeError("key(name, down): down is not a boolean");
        if (down) this.input.keyboard.press(`hook:${name}`, name);
        else this.input.keyboard.release(`hook:${name}`);
      },
      mouse: (dx, dy, buttons) => {
        if (!Number.isFinite(dx) || !Number.isFinite(dy)) throw new RangeError("mouse(dx, dy, buttons): the motion is not finite");
        if (!Number.isInteger(buttons) || buttons < 0 || buttons > POINTER_BUTTONS_MAX)
          throw new RangeError(`mouse(dx, dy, buttons): buttons is not 0 to ${POINTER_BUTTONS_MAX}`);
        this.input.mouse.pointer({ movementX: dx, movementY: dy, buttons });
      },
    };
  }

  /* A file message; a page with no worker refuses it with a notice, and an upload is then answered as refused. */
  private postFile(message: FileMessage, transfer: Transferable[] = []): void {
    if (this.worker !== null) return this.worker.postMessage(message, transfer);
    this.notice(`${message.type} refused: the page has no worker`);
    if (message.type === "upload") this.transfers.uploadAnswered("the page has no worker");
  }

  /* A disk message; a page with no worker (it failed before one started) refuses it with a notice. */
  private postDisk(message: DiskMessage): void {
    if (this.worker === null) return this.notice(`${message.type} refused: the page has no worker`);
    this.post(message);
  }

  /*
   * Shows whether the disk's changes are saved; a state that loses them is
   * also a notice, so the log keeps it. The first time they are saved, the
   * page asks the browser to keep its storage and shows the answer beside
   * the state.
   */
  private showStorage(state: { saved: boolean; text: string }): void {
    this.storage = state;
    if (!state.saved) this.notice(`disk: ${state.text}`);
    if (state.saved && this.persistence === null) {
      this.persistence = "asking the browser to keep it";
      void requestPersistence(this.view.persistence).then((answer) => {
        this.persistence = answer.text;
        this.renderStorage();
      });
    }
    this.renderStorage();
  }

  private renderStorage(): void {
    if (this.storage === null) return;
    const kept = this.storage.saved && this.persistence !== null ? `; ${this.persistence}` : "";
    this.view.storage.textContent = `Disk: ${this.storage.text}${kept}`;
  }

  /* The one way progress moves, so the run light, the Type it buttons and the screen always show the phase. */
  private advance(progress: Progress): void {
    this.progress = progress;
    this.showPhase();
  }

  /*
   * The run light: lit while the machine runs, red once the page has
   * failed (a stop is a failure), dark before then. Its words are its
   * accessible name and tooltip; the status line stays the live region.
   * The Help and Demos panels' buttons work only while the machine runs.
   * The screen carries the phase as data-phase, and the style hides the
   * host pointer over it while the machine runs: the guest's mouse moves
   * by the pointer's motion, not to its place, so a shown host pointer
   * would drift from the Lisp Machine's own arrow.
   */
  private showPhase(): void {
    for (const button of this.view.typeButtons) button.disabled = this.phase !== "running";
    this.view.screen.dataset.phase = this.phase;
    const { state, words } = this.phase === "running" && this.session.state.kind === "held" ? PAUSED : LIGHT[this.phase];
    this.view.light.className = state;
    this.view.light.title = words;
    this.view.light.setAttribute("aria-label", words);
    this.showSpeed();
    this.sendWatch();
  }

  /*
   * What of the Inside view is shown, from web/main.ts whenever the rail,
   * the view's tab, the document's visibility or the motion preference
   * changes; the page adds the machine's state and sends the watch.
   */
  showInside(shown: Shown): void {
    this.insideShown = shown;
    this.sendWatch();
  }

  /*
   * The watch (web/inside-view.ts watchFor), sent to this machine's worker
   * when it changes; a failed page's worker is told to watch nothing.
   */
  private sendWatch(): void {
    if (this.worker === null) return;
    const machine: MachineState = this.phase !== "running" ? "none" : this.session.state.kind === "idle" ? "running" : "held";
    const watch = watchFor(this.insideShown, this.view.document.visibilityState !== "hidden", machine,
      { pinned: this.view.inside?.pinned ?? null, held: this.heldIn });
    if (sameWatch(watch, this.watched)) return;
    this.watched = watch;
    this.post({ type: "watch", watch });
    this.view.inside?.watch(watch);
  }

  /* Whether the machine is running steps: running, neither held nor held for a save. */
  private get runningSteps(): boolean {
    return this.phase === "running" && this.session.state.kind === "idle";
  }
  /*
   * The who-line's speed against a CADR, while the machine runs steps and
   * once the meter has a figure; else empty, and the meter starts again,
   * so a figure never spans a pause, a stop or an earlier machine.
   */
  private showSpeed(): void {
    if (!this.runningSteps) {
      this.speed.reset();
      this.view.inside?.gap();
    }
    const ratio = this.speed.ratio;
    this.view.inside?.speed(ratio);
    this.view.speed.textContent = ratio === null ? "" : speedText(ratio);
    this.view.speed.title = ratio === null ? "" :
      `${SPEED_TITLE} Compiled microcode is ${this.lastRun?.tier === 1 ? "on" : "off: the emulator runs alone"}.`;
  }

  /*
   * The session's state on the page: the Pause button reads Continue while
   * paused, and Continue then works whatever the storage says; else Pause
   * is enabled while it would save. A held machine's run light and status
   * line say paused.
   */
  private showSession(): void {
    const leaving = this.leaving;
    if (leaving !== null && this.session.state.kind !== "saving") {
      void leaving();
      return;
    }
    const paused = this.session.paused;
    this.view.pauseButton.textContent = paused ? "Continue" : "Pause";
    this.view.pauseButton.disabled = !paused && !this.session.canPause;
    this.showPhase();
    if (this.phase === "running") this.setStatus(this.runText(), this.view.status.title);
  }

  /* The status line's run state: paused while held, else whether the machine is idle; with the started note. */
  private runText(): string {
    const held = this.session.state.kind === "held";
    return this.withNote(held ? "paused" : this.lastRun?.idle === true ? "running, idle" : "running");
  }

  /* Failed once the page has failed, whatever it was doing. */
  private get phase(): Phase {
    return this.failure === null ? this.progress : "failed";
  }

  /*
   * Input reaches the worker only while its machine runs and the page has
   * not failed. The user's key or mouse button makes the machine worth
   * keeping and continues a held one (web/autosuspend.ts); the page's own
   * typing does neither. Relative motion alone (the switches as last
   * posted) does not continue it, and is not posted while the session
   * saves or holds, where the worker would only queue it; a press or
   * release always is. A pointer's place continues nothing but is always
   * posted: the worker keeps only the latest queued place, and a click
   * after a pause must find the place it was made at.
   */
  private send(event: InputEvent): void {
    if (event.type === "key") this.typing.cancel();
    if (this.phase !== "running") return;
    if (event.type === "pointer") {
      /* Posted below without continuing the session. */
    } else if (event.type === "mouse" && event.switches === this.switches) {
      if (this.session.state.kind !== "idle") return;
    } else if (!this.typing.own) {
      this.session.touched();
      this.session.continue();
    }
    if (event.type === "mouse") this.switches = event.switches;
    this.post(event);
  }

  /* Posts to the worker; a failed page starts no machine, even one whose images were read before it failed. */
  private post(message: PageMessage, transfer: Transferable[] = []): void {
    if (this.worker === null) throw new Error("the page has no worker");
    if (message.type === "start" && this.failure !== null) return;
    /* The worker would refuse it with only a notice, leaving the page waiting: the page refuses it first, and fails. */
    const checked = checkPageMessage(message);
    if (!checked.ok) throw new Error(`the worker would refuse it: ${checked.reason}`);
    this.worker.postMessage(message, transfer);
  }

  /* A run state followed by the started message's note, when there is one. */
  private withNote(state: string): string {
    return this.startNote === "" ? state : `${state}; resumed ${this.startNote}`;
  }

  /* The tooltip's first line for a resumed session: what Reset does to it. */
  private noteDetail(): string {
    return this.startNote === "" ? "" : `${RESET_TEXT}.\n`;
  }

  /* Shows text on the status line and detail as its tooltip, unless a failure holds the line. */
  private setStatus(text: string, detail = ""): void {
    if (this.failure !== null) return;
    this.view.status.textContent = text;
    this.view.status.title = detail;
  }

  /*
   * Takes a frame from the worker: checked, applied to the screen, then
   * painted at the next animation frame, which acknowledges it so the
   * worker may post the next (one frame of credit). A frame that fails its
   * check fails the page and is not acknowledged, so no more arrive. A
   * stop does not: the frames that follow it carry the screen the stop left.
   */
  private takeFrame(data: WorkerMessage): void {
    const checked = checkFrame(data, this.screen.next);
    if (!checked.ok) return this.fail(`the worker sent a bad frame: ${checked.reason}`);
    if (this.unpainted !== null)
      return this.fail(`the worker sent frame ${checked.frame.serial} before frame ${this.unpainted.serial} was shown`);
    this.unpainted = { span: this.screen.apply(checked.frame), serial: checked.frame.serial };
    this.view.requestFrame(() => this.paint());
  }

  /* Paints the rows the last frame changed and acknowledges it. */
  private paint(): void {
    if (this.unpainted === null) return;
    const { span, serial } = this.unpainted;
    this.unpainted = null;
    if (span !== null) this.view.draw(span);
    this.frames++;
    this.post({ type: "shown", serial });
  }

  private hookStatus(): HookStatus {
    const run = this.lastRun;
    return {
      phase: this.phase,
      statusLine: this.view.status.textContent ?? "",
      failure: this.failure,
      storage: this.view.storage.textContent ?? "",
      frames: this.frames,
      tier: run?.tier ?? 0,
      run: run === null ? null : { steps: String(run.steps), icount: String(run.icount), vtime: String(run.vtime),
        idle: run.idle, compiledSteps: String(run.compiledSteps), arrow: run.arrow },
      speed: this.speed.ratio,
      inside: { ...this.inside },
      notices: [...this.kept],
      world: this.world,
    };
  }

  /* SHA-256, hex, of bytes. */
  private async digest(bytes: Uint8Array<ArrayBuffer>): Promise<string> {
    /* Absent outside a secure context (https, or localhost). */
    const subtle: SubtleCrypto | undefined = globalThis.crypto?.subtle;
    if (subtle === undefined) throw new Error("the screen digest needs SHA-256, which this page has only in a secure context");
    const digest = new Uint8Array(await subtle.digest("SHA-256", bytes));
    return Array.from(digest, (b) => b.toString(16).padStart(2, "0")).join("");
  }
}
