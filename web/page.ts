// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// The development page's logic (design.md 10.3), apart from the document
// it runs in: web/main.ts finds the elements, the canvas and the worker
// and hands them here, and Node tests hand fakes (tests/web/page-surface.test.mjs).
//
// The page is never blank: the status line says what it is doing from
// the first script on (web/index.html), and every failure, in the page
// or the worker, ends in Page.fail, which keeps the first failure on the
// status line and adds any later one as a notice. The storage line says whether the
// disk's changes are saved in the browser (design.md 10.2), and the page
// exports the disk, discards its saved changes and tells the worker when
// it is hidden, all through the worker. It takes the user's uploads and
// asks about the guest's downloads (web/transfers.ts), and types the Help
// panel's forms for the user (typeText). The test hook (Page.testHook) is
// a narrow interface a browser test drives the page through; web/main.ts
// exposes it only when the page's URL asks for it (testHookWanted).

import type { Input, Send } from "./input.ts";
import type { InputEvent, RunStatus, StopReport } from "./machine.ts";
import { CADET_KEYS } from "./keymap.ts";
import { AutoLogin, type LoginSettings } from "./login.ts";
import { checkFrame, checkPageMessage, RESET_TEXT, DISK_MAX_BYTES, type DiskChoice, type DiskMessage, type DownloadAnswer,
  type FileMessage, type PageMessage, type WorkerMessage } from "./protocol.ts";
import { Screen, type RowSpan } from "./screen.ts";
import { type PersistenceManager, requestPersistence } from "./storage.ts";
import { Transfers, type UserFile } from "./transfers.ts";
import { PacedTyping } from "./typing.ts";

/* The notices the page keeps; older ones are dropped, and the list's title says how many. */
export const NOTICES_KEPT = 50;

/* The suffix of a failure on the status line; web/index.html's early handler writes the same. */
export const RESTART_HINT = " (reload the page to start again)";

/* The name an exported disk image is offered under. */
export const EXPORT_NAME = "webcadr-disk.img";

/* What Reset asks before the worker discards the saved changes. */
export const RESET_QUESTION = "Discard the disk's changes saved in this browser? This cannot be undone; Export the " +
  "disk first to keep a copy. A running machine keeps its disk until the page reloads, but no longer saves it.";

const mebibytes = (bytes: number) => `${(bytes / 2 ** 20).toFixed(1)} MiB`;

/* The query parameter that exposes the test hook, and the global it is exposed as. */
export const TEST_HOOK_PARAMETER = "test-hook";
export const TEST_HOOK_GLOBAL = "webcadrTestHook";

/* The elements and services the page drives; web/main.ts passes the document's, tests pass fakes. */
export interface PageView {
  status: Pick<HTMLElement, "textContent" | "className" | "title">;
  notices: Pick<HTMLElement, "append" | "children" | "firstElementChild" | "title">;
  /* The buttons that start the machine: enabled while the page waits for a choice, disabled once one is made or it fails. */
  startButtons: Pick<HTMLButtonElement, "disabled">[];
  document: Pick<Document, "createElement">;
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
  /* The Help panel's Type it buttons: enabled only while the machine runs (Page.showPhase). */
  typeButtons: Pick<HTMLButtonElement, "disabled">[];
  /* Reads the login settings (web/login.ts) when the machine starts. */
  login: () => LoginSettings;
}

/* The worker as the page uses it. */
export type WorkerPort = Pick<Worker, "postMessage" | "onmessage" | "onmessageerror" | "onerror">;

/* Waiting: for the user to pick the images. Failed is final, derived from the page's first failure. */
type Progress = "loading" | "waiting" | "starting" | "running";
export type Phase = Progress | "failed";

/* The run light's class and words in each phase: one entry a phase, so a new phase needs its own. */
const OFF = { state: "off", words: "Run light off: the machine is not running" };
const LIGHT: Record<Phase, { state: string; words: string }> = {
  loading: OFF, waiting: OFF, starting: OFF,
  running: { state: "on", words: "Run light on: the machine is running" },
  failed: { state: "failed", words: "Run light red: the machine has stopped or the page failed" },
};

/* PointerEvent.buttons, which the hook's mouse takes: primary 1, secondary 2, auxiliary 4. */
const POINTER_BUTTONS_MAX = 7;

/* What the test hook reports; plain JSON, the run's counts as decimal strings. */
export interface HookStatus {
  phase: Phase;
  statusLine: string;
  failure: string | null;
  storage: string;
  frames: number;
  run: { steps: string; icount: string; vtime: string; idle: boolean } | null;
  notices: string[];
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
    typeof value.vtime === "bigint" && Number.isFinite(value.stepsPerSecond) && typeof value.idle === "boolean";
}

function isStopReport(value: unknown): value is StopReport {
  if (!isRecord(value) || typeof value.steps !== "bigint") return false;
  switch (value.kind) {
    case "halt": return Number.isInteger(value.upc) && (value.upc as number) >= 0;
    case "error": return typeof value.message === "string";
    case "budget": return true;
    default: return false;
  }
}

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
  private worker: WorkerPort | null = null;
  private progress: Progress = "loading";
  private failure: string | null = null;
  private readonly kept: string[] = [];
  private noticesDropped = 0;
  private lastRun: RunStatus | null = null;
  /* The started message's note (a resumed session), kept on the status line after the run state; "" when none. */
  private startNote = "";
  /* The rows applied and not yet painted, and the frame to acknowledge once they are; null when none waits. */
  private unpainted: { span: RowSpan | null; serial: number } | null = null;
  private frames = 0;
  /* The worker's last word on the saved disk, and the browser's answer to the request that it keep it. */
  private storage: { saved: boolean; text: string } | null = null;
  private persistence: string | null = null;
  private readonly transfers: Transfers;
  /* All the page's own typing, the login's and the Help panel's, in one queue (web/typing.ts). */
  private readonly typing: PacedTyping;
  private readonly login: AutoLogin;

  /* makeInput wires the page's input to send, which posts only while the machine runs. */
  constructor(view: PageView, makeInput: (send: Send) => Input) {
    this.view = view;
    this.showPhase();
    this.input = makeInput((event) => this.send(event));
    this.transfers = new Transfers({
      post: (message, transfer) => this.postFile(message, transfer),
      notice: (text) => this.notice(text),
      ask: (question) => this.view.ask(question),
      save: (parts, name) => this.view.save(parts, name),
    });
    this.typing = new PacedTyping((text) => this.input.type(text));
    this.login = new AutoLogin(view.login, this.typing, (text) => this.notice(text));
  }

  /*
   * Types text into the machine for the user (the Help panel's Type it),
   * after whatever the page is typing already (the login's form); while
   * the machine is not running it types nothing, as its buttons are then
   * disabled.
   */
  typeText(text: string): void {
    if (this.phase === "running")
      this.typing.add(text, { dropped: () => this.notice("the page stopped typing: a key was typed first") });
  }

  /*
   * The one failure function: whatever failed, in the page or the worker,
   * ends here. The first failure stays on the status line with how to go
   * on; a later one is added as a notice, so the cause is not overwritten.
   * Input stops reaching the worker and the page cannot start again.
   */
  fail(text: string): void {
    this.enableStart(false);
    if (this.failure !== null) return this.notice(`also failed: ${text}`);
    this.failure = text;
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
        if (!STARTS.has(message.from) || typeof message.peer !== "boolean" || typeof message.note !== "string")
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
        return this.login.started(message.from, message.peer);
      case "status": {
        if (!isRunStatus(message.status)) return this.fail("the worker sent a malformed status message");
        const s = (this.lastRun = message.status);
        /* A failed page posts no keys, so it types nothing. */
        if (this.failure === null) this.typing.status(s.icount);
        /* The run state on the line; the counters behind it, for the curious, on hover. */
        this.setStatus(this.withNote(s.idle ? "running, idle" : "running"), this.noteDetail() + `steps ${s.steps}, macroinstructions ${s.icount}, ` +
          `vtime ${s.vtime} us, ${Math.round(s.stepsPerSecond).toLocaleString()} steps/s, frames ${this.frames}`);
        return;
      }
      case "frame":
        return this.takeFrame(message);
      case "notice":
        if (typeof message.text !== "string") return this.fail("the worker sent a malformed notice message");
        return this.notice(message.text);
      case "storage":
        if (typeof message.saved !== "boolean" || typeof message.text !== "string")
          return this.fail("the worker sent a malformed storage message");
        return this.showStorage({ saved: message.saved, text: message.text });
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

  /* The page is wired: it waits for the user to choose a disk, unless it has already failed. */
  ready(): void {
    if (this.failure !== null) return;
    this.advance("waiting");
    this.setStatus("start with the release disk, or pick a disk image");
    this.enableStart(true);
  }

  /*
   * The user's Start with the release disk, which the worker fetches and
   * checks with the boot PROM. coldBoot starts it from power-on rather
   * than from a checkpoint (web/checkpoint.ts); so for each start.
   */
  startRelease(coldBoot = false): Promise<void> {
    return this.start(async () => ({ kind: "release" }), coldBoot);
  }

  /* The user's Start with a picked disk file, read here (bounded by its size first), or a prompt to pick one. */
  startPicked(file: Pick<File, "name" | "size" | "arrayBuffer"> | undefined, coldBoot = false): Promise<void> {
    if (file === undefined) {
      this.setStatus("pick a disk image first");
      return Promise.resolve();
    }
    return this.start(async () => ({ kind: "user", bytes: await fileBytes(file, DISK_MAX_BYTES) }), coldBoot);
  }

  /*
   * Hands the disk choice to the worker, which takes a user disk's buffer,
   * fetches and checks the assets and starts the machine; an asset it
   * cannot fetch or check comes back as a stop report, which fails the
   * page. Any failure to read or post the choice fails the page as not
   * started.
   */
  private async start(choose: () => Promise<DiskChoice>, coldBoot: boolean): Promise<void> {
    if (this.failure !== null) return;
    this.enableStart(false);
    this.advance("starting");
    this.setStatus("loading");
    try {
      const disk = await choose();
      this.post({ type: "start", disk, stepLimit: 0, coldBoot }, disk.kind === "user" ? [disk.bytes] : []);
    } catch (error) {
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

  /* The user's Reset saved disk, once confirmed: the worker discards the saved changes and says so on the storage line. */
  resetDisk(): void {
    if (this.view.confirm(RESET_QUESTION)) this.postDisk({ type: "reset" });
  }

  /* The user's files, dropped or picked, for the upload store: taken one at a time, in order. */
  upload(files: Iterable<UserFile>): Promise<void> {
    return this.transfers.upload(files);
  }

  /* The page is hidden and may be closed at any time: the worker saves the disk's changes at once rather than within a second. */
  hidden(): void {
    if (this.progress === "running") this.postDisk({ type: "hidden" });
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
   * The Help panel's Type it buttons work only while the machine runs.
   * The screen carries the phase as data-phase, and the style hides the
   * host pointer over it while the machine runs: the guest's mouse moves
   * by the pointer's motion, not to its place, so a shown host pointer
   * would drift from the Lisp Machine's own arrow.
   */
  private showPhase(): void {
    for (const button of this.view.typeButtons) button.disabled = this.phase !== "running";
    this.view.screen.dataset.phase = this.phase;
    const { state, words } = LIGHT[this.phase];
    this.view.light.className = state;
    this.view.light.title = words;
    this.view.light.setAttribute("aria-label", words);
  }

  /* Failed once the page has failed, whatever it was doing. */
  private get phase(): Phase {
    return this.failure === null ? this.progress : "failed";
  }

  /* Input reaches the worker only while its machine runs and the page has not failed. */
  private send(event: InputEvent): void {
    if (event.type === "key") this.typing.cancel();
    if (this.phase === "running") this.post(event);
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

  private enableStart(enabled: boolean): void {
    for (const button of this.view.startButtons) button.disabled = !enabled;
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
      run: run === null ? null :
        { steps: String(run.steps), icount: String(run.icount), vtime: String(run.vtime), idle: run.idle },
      notices: [...this.kept],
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
