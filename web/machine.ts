// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// The worker's run loop (design.md 10.3; engine 9.2, 10): runs the core in
// slices bounded by steps and by elapsed time, delivers the host's time
// and the queued input between calls of lm_run, posts the screen's
// changed rows (web/display.ts), applies the idle policy and reports
// stops, and moves the guest's mouse to the host pointer's place
// (web/pointer.ts). While a Sampler watches (web/inside.ts), it samples
// the micro-PC at each chunk's BUDGET stop and ends each slice with a tail
// call to the next macroinstruction boundary (docs/inside-view.md 3.2).
// It owns no platform API: the clock, the scheduler and the
// outgoing messages come from a RunHost, so the browser worker and the
// Node tests run the same loop.

import { KeyOffer, Status, mouseWords, type CoreExports } from "./core.ts";
import { ScreenRows } from "./display.ts";
import { PointerTracker, type SheetPoint } from "./pointer.ts";
import { SCREEN_WORDS, type FrameMessage } from "./protocol.ts";

/*
 * One input event from the page, already checked (web/protocol.ts): a
 * key, relative motion and the switches, or the host pointer's place on
 * the mouse sheet in whole pixels, which the loop moves the guest's arrow
 * to (web/pointer.ts).
 */
export type InputEvent =
  | { type: "key"; word: number }
  | { type: "mouse"; dx: number; dy: number; switches: number }
  | { type: "pointer"; x: number; y: number };

/*
 * Why the machine stopped running: it halted itself, a step or the host
 * failed, or it reached the step limit the page set (a finished budget).
 * After a stop the loop schedules nothing more.
 */
export type StopReport =
  | { kind: "halt"; upc: number; steps: bigint }
  | { kind: "error"; message: string; steps: bigint }
  | { kind: "budget"; steps: bigint };

/* What the page is told between slices. */
export interface RunStatus {
  steps: bigint;
  icount: bigint;
  vtime: bigint;
  stepsPerSecond: number;
  idle: boolean;
  /* 1 once T1's module is offered (web/t1.ts), else 0; and the steps retired in its compiled code. */
  tier: Tier;
  compiledSteps: bigint;
  /* The guest's arrow at the last current reading (web/pointer.ts), null before one. */
  arrow: SheetPoint | null;
}

/* The tier the machine runs: 0, T0 alone; 1, T1's compiled code with T0 for the words it declines. */
export type Tier = 0 | 1;

/* One finished slice, for an instrument (tools/web-loop.mjs): its steps and why it was or was not quiet. */
export interface SliceRecord {
  ran: bigint;
  tookInput: boolean;
  changed: boolean;
  idle: boolean;
}

/*
 * Engine 9.2's idle policy: after quietSlices consecutive slices with no
 * input taken and no change to the screen (its rows or its polarity),
 * run at most stepsPerSecond steps
 * per host second until input is taken or the screen changes. The core
 * models no device output the host can see (src/host/wasm.c attaches no
 * Chaosnet transmit or audio), so input and the screen are the whole
 * test. The thresholds are unmeasured (TODO.md), so the default is null:
 * no throttling.
 */
export interface IdlePolicy {
  quietSlices: number;
  stepsPerSecond: number;
}

export const NO_THROTTLING: IdlePolicy | null = null;

/* How a slice's tail call ended when it did not stop the machine: at a boundary, or past its steps. */
export type TailStatus = "boundary" | "budget";

/*
 * The Inside view's sampler (web/inside.ts InsideSampler). The loop asks
 * `watching` once a slice; only a watched slice calls chunkEnded and
 * tailEnded. sliceEnded is called after every slice that did not stop, with
 * the host time the slice took, which is the machine's running time.
 */
export interface Sampler {
  readonly watching: boolean;
  chunkEnded(): void;
  tailEnded(status: TailStatus): void;
  sliceEnded(ms: number): void;
}

/* The tail call's steps (docs/inside-view.md 3.2): provisional, I5. */
export const TAIL_STEPS = 4_096n;

/* The platform services the loop uses. */
export interface RunHost {
  /* Monotonic host time in milliseconds. */
  now(): number;
  /* Runs fn once after delayMs; 0 yields to the event loop and runs fn next (a MessageChannel in the worker). */
  schedule(delayMs: number, fn: () => void): void;
  status(status: RunStatus): void;
  /* The screen's changed rows, the frame's buffers the host's to give away (web/protocol.ts FrameMessage). */
  frame(frame: FrameMessage): void;
  /* Something the loop refused or dropped, said instead of done silently. */
  notice(text: string): void;
  stop(report: StopReport): void;
  sliceEnded?(slice: SliceRecord): void;
}

export interface RunOptions {
  /* The steps of one lm_run call: well under a 60 Hz tick at T0's speed (tools/lm/micro.c INTERACTIVE_SLICE). */
  chunkSteps: number;
  /* A slice ends at its first chunk boundary after this much host time, then the loop yields. */
  sliceMs: number;
  /*
   * The least host time between two frames posted, and between two
   * status reports. A frame also waits for the page's acknowledgement of
   * the last (web/display.ts).
   */
  frameMs: number;
  statusMs: number;
  /* The steps after which the run stops with a budget report; 0n for none. */
  stepLimit: bigint;
  /* The most input events waiting before motion is dropped with a notice; keys and switch changes have twice as many. */
  queueLimit: number;
  idle: IdlePolicy | null;
}

export const DEFAULT_OPTIONS: RunOptions = Object.freeze({
  chunkSteps: 50_000,
  sliceMs: 10,
  /*
   * Just under a 60 Hz display's 16.7 ms, so a timer that fires a little
   * late still posts once each display frame; a moving arrow is drawn at
   * most at the rate the page acknowledges frames.
   */
  frameMs: 16,
  statusMs: 500,
  stepLimit: 0n,
  queueLimit: 4096,
  idle: NO_THROTTLING,
});

/* The guest time, in microseconds, of one 60 Hz frame (include/lm/cadr.h LM_CADR_TICK_US). */
const TICK_US = 16_667n;

/*
 * The least guest time between a change of the mouse switches the board
 * took and the start of the chunk before the next change is offered: two
 * frames. The microcode samples the switches only when TRACK-MOUSE reads
 * 764104, at most once a frame, and a press and its release between two
 * readings are not seen (docs/device-contract.md 7.3). A tick fires at a
 * chunk boundary, and the chunk that follows runs the reading; measuring
 * to the start of the chunk already run, not to the boundary offering
 * the change, keeps a tick and a whole chunk between the two even when
 * the host stalls. A click whose press and release reach the loop
 * together, as a tap or a short trackpad click gives them, is so held
 * apart.
 */
export const SWITCH_SPACING_US = 2n * TICK_US;

/* The answer to offering input: nothing queued, an event taken, the keyboard busy, an event refused, no machine. */
type Offered = "none" | "taken" | "busy" | "refused" | "no machine";

/* What the chunks of one slice did: ran to the slice's end, or stopped. */
type Chunks = { stopped: false; ran: bigint; tookInput: boolean } | { stopped: true; report: StopReport };

/*
 * The run loop over one interactive core. start() runs the first slice;
 * input() queues an event and, when the loop sleeps under the idle
 * policy, wakes it. Each scheduled slice carries the generation it was
 * scheduled in, and a wake starts a new one, so a sleeping slice's
 * callback that fires late runs nothing; nor does any while the loop is
 * held, whenever the hold began.
 */
export class RunLoop {
  private readonly core: CoreExports;
  /* The tier the status reports: the worker sets 1 once it has offered T1's module to the core. */
  tier: Tier = 0;
  private readonly host: RunHost;
  private readonly options: RunOptions;
  private readonly sampler: Sampler | null;
  private readonly queue: InputEvent[] = [];
  private readonly tracker = new PointerTracker();
  private readonly startTime: number;
  private readonly startVtime: bigint;
  private generation = 0;
  private stopped = false;
  private sleeping = false;
  private held = false;
  private quietSlices = 0;
  /* The screen's rows the page has not had yet, and when the last frame was posted. */
  private readonly rows = new ScreenRows();
  private lastFrame = -Infinity;
  private frameArmed = false;
  private lastStatus: number;
  private stepsAtStatus: bigint;

  constructor(core: CoreExports, host: RunHost, options: RunOptions = DEFAULT_OPTIONS, sampler: Sampler | null = null) {
    const idle = options.idle;
    if (idle !== null && !(Number.isInteger(idle.quietSlices) && idle.quietSlices >= 1 &&
        Number.isFinite(idle.stepsPerSecond) && idle.stepsPerSecond >= 1))
      throw new RangeError("an idle policy needs at least one quiet slice and one step a second");
    if ((core.lm_framebuffer_words() >>> 0) < SCREEN_WORDS)
      throw new RangeError(`the core's TV memory holds fewer than the screen's ${SCREEN_WORDS} words`);
    this.core = core;
    this.host = host;
    this.options = options;
    this.sampler = sampler;
    this.startTime = host.now();
    this.startVtime = core.lm_vtime();
    this.noteFramebuffer();
    this.lastStatus = this.startTime;
    this.stepsAtStatus = core.lm_steps();
  }

  start(): void {
    this.scheduleSlice(0);
  }

  /*
   * Runs no slice until release(): the processor executes nothing while
   * the session is saved and held (web/checkpoint.ts holdAndTake). What
   * the worker hands the core outside slices, such as a file the user
   * uploads to the Chaosnet peer, may still change it meanwhile. The
   * scheduled slice is dropped as a wake drops a sleeping one; input still
   * queues, and is taken once released.
   */
  hold(): void {
    this.held = true;
    this.sleeping = false;
    this.generation++;
  }

  /* Ends a hold: the next slice runs at once. */
  release(): void {
    if (!this.held) return;
    this.held = false;
    if (!this.stopped) this.scheduleSlice(0);
  }

  input(event: InputEvent): void {
    if (this.stopped) {
      this.host.notice(`the machine has stopped: ${event.type} event dropped`);
      return;
    }
    /* A place replaces the place queued last: only where the pointer is now matters. */
    const tail = this.queue.length - 1;
    if (event.type === "pointer" && this.queue[tail]?.type === "pointer") this.queue[tail] = event;
    else {
      /*
       * Relative motion is dropped at the bound. Keys, switch changes
       * (which may be releases) and places get twice the bound, so one is
       * lost only after more presses and releases than anyone makes while
       * the keyboard is busy; consecutive places share one slot.
       */
      const motion = event.type === "mouse" && event.switches === this.queuedSwitches;
      const bound = motion ? this.options.queueLimit : 2 * this.options.queueLimit;
      if (this.queue.length >= bound) {
        this.host.notice(`the input queue holds ${this.queue.length} events: ${event.type} event dropped`);
        return;
      }
      if (event.type === "mouse") this.queuedSwitches = event.switches;
      this.queue.push(event);
    }
    if (this.sleeping) this.scheduleSlice(0);
  }

  /*
   * The page has painted frame serial: the credit returns, and rows that
   * waited for it are posted as postFrame has it, at once after a stop.
   * An acknowledgement of any other frame is refused with a notice and
   * changes nothing.
   */
  shown(serial: number): void {
    if (!this.rows.acknowledge(serial)) {
      this.host.notice(`frame ${serial} is not the frame awaiting acknowledgement: ignored`);
      return;
    }
    this.postFrame(this.stopped);
  }

  private scheduleSlice(delayMs: number): void {
    const generation = ++this.generation;
    this.sleeping = delayMs > 0;
    this.host.schedule(delayMs, () => {
      if (generation === this.generation && !this.stopped && !this.held) this.slice();
    });
  }

  private get idle(): boolean {
    return this.options.idle !== null && this.quietSlices >= this.options.idle.quietSlices;
  }

  /*
   * One slice: the chunks, then the slice's screen and quiet count, the
   * reports, and the next slice: at once, or, idle with nothing taken,
   * after a sleep that keeps the policy's rate.
   */
  private slice(): void {
    this.sleeping = false;
    const begin = this.host.now();
    const idle = this.idle;
    const chunks = this.runChunks(begin, idle);
    if (chunks.stopped) return this.halt(chunks.report);
    const changed = this.noteFramebuffer();
    this.quietSlices = chunks.tookInput || changed ? 0 : this.quietSlices + 1;
    this.sampler?.sliceEnded(this.host.now() - begin);
    this.host.sliceEnded?.({ ran: chunks.ran, tookInput: chunks.tookInput, changed, idle });
    const sleep = idle && !chunks.tookInput && !changed;
    this.postFrame(false);
    this.postStatus(false);
    this.scheduleSlice(sleep ? this.sleepAfter(chunks.ran, begin) : 0);
  }

  /*
   * Runs chunks of lm_run, each after the step limit's check, the host's
   * time and the queued input deliver() offers, until the slice's time is up (or,
   * idle, one chunk), or the machine stops. A watched slice samples at each
   * chunk's BUDGET stop and ends with the tail call.
   */
  private runChunks(begin: number, idle: boolean): Chunks {
    const sampler = this.sampler?.watching ? this.sampler : null;
    let tookInput = false;
    let ran = 0n;
    try {
      do {
        const steps = this.core.lm_steps();
        const chunk = this.stepsFor(steps, BigInt(this.options.chunkSteps));
        if (chunk === 0n) return { stopped: true, report: { kind: "budget", steps } };
        const vtime = this.startVtime + BigInt(Math.floor((this.host.now() - this.startTime) * 1000));
        if (!this.core.lm_advance_time(vtime))
          return { stopped: true, report: this.error("the core is not under interactive time") };
        const delivered = this.deliver();
        if (delivered === "no machine") return { stopped: true, report: this.error("the core took no key: no interactive machine") };
        tookInput ||= delivered === "taken";
        tookInput = this.track() || tookInput;
        this.chunkStartedAt = this.core.lm_vtime();
        const status = this.core.lm_run(chunk, 0n);
        ran += this.core.lm_steps() - steps;
        if (status !== Status.BUDGET) return { stopped: true, report: this.stopOf(status) };
        sampler?.chunkEnded();
      } while (!idle && this.host.now() - begin < this.options.sliceMs);
      if (sampler !== null) {
        const tail = this.tail(sampler);
        if (typeof tail !== "bigint") return { stopped: true, report: tail };
        ran += tail;
      }
    } catch (error) {
      return { stopped: true, report: this.error(`the core failed: ${String(error)}`) };
    }
    return { stopped: false, ran, tookInput };
  }

  /* The steps of the next call that wants `want`: cut at the step limit; 0n at the limit. */
  private stepsFor(steps: bigint, want: bigint): bigint {
    if (this.options.stepLimit === 0n) return want;
    const left = this.options.stepLimit - steps;
    return left <= 0n ? 0n : left < want ? left : want;
  }

  /*
   * The slice's tail call (docs/inside-view.md 3.2): run to the next
   * macroinstruction boundary or for TAIL_STEPS steps, within the step
   * limit (skipped, and no sample, at the limit). A boundary or a BUDGET
   * stop goes to the sampler; any other status stops the machine as a
   * chunk's does. The steps it ran, or the stop's report.
   */
  private tail(sampler: Sampler): bigint | StopReport {
    const steps = this.core.lm_steps();
    const tail = this.stepsFor(steps, TAIL_STEPS);
    if (tail === 0n) return 0n;
    const status = this.core.lm_run(tail, this.core.lm_icount() + 1n);
    if (status === Status.BOUNDARY) sampler.tailEnded("boundary");
    else if (status === Status.BUDGET) sampler.tailEnded("budget");
    else return this.stopOf(status);
    return this.core.lm_steps() - steps;
  }

  /* The host time an idle slice of `ran` steps, begun at begin, waits so the rate stays within the policy. */
  private sleepAfter(ran: bigint, begin: number): number {
    const now = this.host.now();
    const due = (Number(ran) * 1000) / this.options.idle!.stepsPerSecond - (now - begin);
    return Math.max(1, due);
  }

  /*
   * Offers the queue's leading motion (mouse events that keep the
   * switches as they are, which the board always takes, and pointer
   * places, which become the tracker's target), and then at most one
   * other event: a key or a switch change. Keys are so a chunk apart at
   * least. A switch change waits until changeDue() and until the tracker
   * has brought the arrow to the place queued before it, and the events
   * behind it wait with it, in order: a click lands where the pointer
   * clicked. A fast pointer's motion never backs up behind the chunks.
   * Answers "taken" when any event was taken, else the last offer's
   * answer ("none" while a change waits).
   */
  private deliver(): Offered {
    let took = false;
    for (let head = this.queue[0]; this.isMotion(head); head = this.queue[0])
      took = this.deliverOne() === "taken" || took;
    /* After the leading motion, a mouse event at the head changes the switches. */
    const waits = this.queue[0]?.type === "mouse" && (!this.changeDue() || this.tracker.busy(this.host.now()));
    const answer = waits ? "none" : this.deliverOne();
    return answer === "no machine" ? answer : took ? "taken" : answer;
  }

  /*
   * The switches of the last mouse event the board took, and of the last
   * one queued; the guest time the board took the last switch change at,
   * null before the first.
   */
  private switches = 0;
  private queuedSwitches = 0;
  private switchedAt: bigint | null = null;
  /* The guest time the last chunk run started at. */
  private chunkStartedAt = 0n;
  private isMotion(event: InputEvent | undefined): boolean {
    return event?.type === "pointer" || (event?.type === "mouse" && event.switches === this.switches);
  }

  /*
   * One step of the pointer loop at a chunk boundary, after the queue's
   * events: the tracker reads the mouse words and the correction it
   * answers is offered with the switches the board holds. Whether the
   * board took one.
   */
  private track(): boolean {
    const correction = this.tracker.observe(mouseWords(this.core), this.host.now());
    if (correction === null) return false;
    if (!this.core.lm_mouse(correction.dx, correction.dy, this.switches)) {
      this.host.notice(`the mouse refused the correction ${correction.dx} ${correction.dy}`);
      return false;
    }
    return true;
  }

  /* A switch change is due once the last chunk run started SWITCH_SPACING_US after the last change, or before any. */
  private changeDue(): boolean {
    return this.switchedAt === null || this.chunkStartedAt - this.switchedAt >= SWITCH_SPACING_US;
  }

  /*
   * Offers the queue's first event to the core, in arrival order and
   * never coalesced here (input() merges consecutive places): a key the keyboard is busy with stays first and
   * holds back the events behind it. A refused event is dropped with a
   * notice.
   */
  private deliverOne(): Offered {
    const event = this.queue[0];
    if (event === undefined) return "none";
    if (event.type === "pointer") {
      this.queue.shift();
      this.tracker.target(event.x, event.y, this.host.now());
      return "none";
    }
    if (event.type === "mouse") {
      this.queue.shift();
      if (this.core.lm_mouse(event.dx, event.dy, event.switches)) {
        if (event.switches !== this.switches) this.switchedAt = this.core.lm_vtime();
        this.switches = event.switches;
        return "taken";
      }
      this.host.notice(`the mouse refused the event ${event.dx} ${event.dy} ${event.switches}`);
      return "refused";
    }
    const answer = this.core.lm_offer_key(event.word);
    switch (answer) {
      case KeyOffer.BUSY:
        return "busy";
      case KeyOffer.TAKEN:
        this.queue.shift();
        return "taken";
      case KeyOffer.REFUSED:
        this.queue.shift();
        this.host.notice(`the keyboard refused the word ${event.word.toString(8)}`);
        return "refused";
      default: /* KeyOffer.NO_MACHINE, or a value the export does not give */
        return "no machine";
    }
  }

  private error(message: string): StopReport {
    return { kind: "error", message, steps: this.core.lm_steps() };
  }

  private stopOf(status: number): StopReport {
    const steps = this.core.lm_steps();
    const upc = this.core.lm_stop_upc() >>> 0;
    if (status === Status.HALT) return { kind: "halt", upc, steps };
    const name = status === Status.UNIMPLEMENTED ? "UNIMPLEMENTED" : status === Status.FAULT ? "FAULT" : `status ${status}`;
    const word = this.core.lm_stop_word().toString(8);
    return this.error(`${name}, cause ${this.core.lm_stop_cause()}, at micro-PC ${upc.toString(8)}, word ${word}`);
  }

  /*
   * Ends the loop: the screen as the stop left it (now, or when the page
   * acknowledges the frame it has not yet), a last status, then the report.
   */
  private halt(report: StopReport): void {
    this.stopped = true;
    this.queue.length = 0;
    try {
      this.noteFramebuffer();
      this.postFrame(true);
      this.postStatus(true);
    } finally {
      this.host.stop(report);
    }
  }

  /* The core's TV memory, a view made afresh since a memory grow detaches the old buffer. */
  private framebuffer(): Uint32Array {
    return new Uint32Array(this.core.memory.buffer, this.core.lm_framebuffer() >>> 0,
      this.core.lm_framebuffer_words() >>> 0);
  }

  /* Whether the screen changed since it was last noted; its changed rows wait for the page. */
  private noteFramebuffer(): boolean {
    return this.rows.note(this.framebuffer(), this.core.lm_tv_mode() >>> 0);
  }

  /*
   * Posts the changed rows when the page holds no frame unacknowledged:
   * at once when forced or when frameMs has passed since the last frame,
   * else from a callback armed for when it has, which runs whether the
   * loop runs slices or sleeps. Called after each slice, at the stop and
   * on every acknowledgement, so rows are never left waiting on a slice.
   */
  private postFrame(force: boolean): void {
    if (!this.rows.pending || !this.rows.credit) return;
    const wait = force ? 0 : this.lastFrame + this.options.frameMs - this.host.now();
    if (wait > 0) return this.armFrame(wait);
    this.host.frame(this.rows.take()!);
    this.lastFrame = this.host.now();
  }

  /* Arms postFrame's callback after wait ms, once: an armed callback serves every later request. */
  private armFrame(wait: number): void {
    if (this.frameArmed) return;
    this.frameArmed = true;
    this.host.schedule(wait, () => {
      this.frameArmed = false;
      if (!this.stopped) this.postFrame(false);
    });
  }

  /* Posts the status when statusMs has passed since the last, or at once when forced. */
  private postStatus(force: boolean): void {
    const now = this.host.now();
    if (!force && now - this.lastStatus < this.options.statusMs) return;
    const steps = this.core.lm_steps();
    const elapsed = now - this.lastStatus;
    this.host.status({
      steps,
      icount: this.core.lm_icount(),
      vtime: this.core.lm_vtime(),
      stepsPerSecond: elapsed > 0 ? (Number(steps - this.stepsAtStatus) * 1000) / elapsed : 0,
      idle: this.idle,
      tier: this.tier,
      compiledSteps: this.core.lm_t1_compiled_steps(),
      arrow: this.tracker.arrow,
    });
    this.lastStatus = now;
    this.stepsAtStatus = steps;
  }
}
