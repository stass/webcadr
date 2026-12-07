// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// The Inside view on the page (docs/inside-view.md 5 to 9): the rail, a
// front panel beside the monitor on a window with spare room for it, and
// the view, a pop-up window over the console with its tabs. The page draws
// and the worker counts: everything here is drawn from the worker's inside
// messages, the run statuses and the who-line's figure (web/speed.ts), and
// nothing here reads the machine. web/page.ts feeds it (InsideSink) and
// sends the watch; web/main.ts lays it out and says what is shown. The
// parts with no DOM (the watch, the shares, the labels, the graphs' paths)
// are exported for the unit tests.

import { MemoryView } from "./inside-memory.ts";
import { type MicroLoads, MicroView } from "./inside-micro.ts";
import { RegistersView } from "./inside-regs.ts";
import type { FunctionRow } from "./inside-profile.ts";
import { GC_WORK, Timeline, type TimelinePoint } from "./inside-timeline.ts";
import type { RunStatus } from "./machine.ts";
import { ListingView } from "./inside-listing.ts";
import type { InsideMessage, InsideTab, Watch } from "./protocol.ts";
import { CADR_STEPS_PER_SECOND, speedText } from "./speed.ts";

/* The view's tabs that are built, in the design's order (docs/inside-view.md 7). */
export const VIEW_TABS: readonly InsideTab[] = ["lisp", "microcode", "registers", "memory", "speed"];
export const storedTab = (value: string | null): InsideTab =>
  VIEW_TABS.find((tab) => tab === value) ?? "lisp";

/* The tab a key moves the selection to (docs/inside-view.md 9): Left and Right, wrapping; Home and End; else null. */
export function tabAfter(tab: InsideTab, key: string): InsideTab | null {
  const at = Math.max(VIEW_TABS.indexOf(tab), 0);
  const next = { ArrowLeft: at - 1, ArrowRight: at + 1, Home: 0, End: VIEW_TABS.length - 1 }[key];
  return next === undefined ? null : VIEW_TABS[(next + VIEW_TABS.length) % VIEW_TABS.length]!;
}

/* What of the view is on screen, as web/main.ts says: the rail, the open tab (null while the view is closed), the motion preference. */
export interface Shown {
  rail: boolean;
  view: InsideTab | null;
  slow: boolean;
}

/*
 * What the Lisp tab may list: the function the listing is pinned to
 * (web/inside-listing.ts), and the function a held machine stands in, from
 * the latest message; null when there is none.
 */
export interface Listed {
  pinned?: number | null;
  held?: number | null;
}

/* The machine as the watch reads it: none (not started, or the page failed), held, or running steps. */
export type MachineState = "none" | "held" | "running";

/*
 * The watch (docs/inside-view.md 4.1): null when the document is hidden or
 * there is no machine; the open tab while the view is open, held or not,
 * so a view opened on a paused machine is filled; the rail while it is
 * shown and the machine runs steps, since a held machine's rail has
 * nothing new to show; else null. The Lisp tab selects the pinned function,
 * else on a held machine the function it is held in, so the paused listing
 * is the one the machine stands in.
 */
export function watchFor(shown: Shown, visible: boolean, machine: MachineState, { pinned = null, held = null }: Listed = {}): Watch | null {
  if (!visible || machine === "none") return null;
  if (shown.view !== null) {
    const selected = shown.view === "lisp" ? pinned ?? (machine === "held" ? held : null) : null;
    return { tab: shown.view, selected, slow: shown.slow };
  }
  return shown.rail && machine === "running" ? { tab: null, selected: null, slow: shown.slow } : null;
}

export const sameWatch = (a: Watch | null, b: Watch | null): boolean =>
  a === b || (a !== null && b !== null && a.tab === b.tab && a.selected === b.selected && a.slow === b.slow);

/* A share of total as the view writes it: whole percents from 10%, one decimal under. */
export function shareText(weight: number, total: number): string {
  if (!(total > 0)) return "-";
  const percent = (100 * weight) / total;
  return percent >= 9.95 ? `${Math.round(percent)}%` : percent >= 0.05 ? `${percent.toFixed(1)}%` : "<0.1%";
}

/* A function's label: its name, or, when no name was read, its kind and octal address as an unreadable object prints. */
export const functionLabel = (row: FunctionRow): string => row.name ?? `#<${row.kind} ${row.address.toString(8)}>`;

/* A rate per second in millions or thousands, as text. */
export function rateText(perSecond: number): string {
  if (perSecond >= 1e6) return `${(perSecond / 1e6).toFixed(1)} M/s`;
  if (perSecond >= 1e3) return `${(perSecond / 1e3).toFixed(1)} K/s`;
  return `${Math.round(perSecond)}/s`;
}

/* One row of the Lisp tab's table: the missed weight is its own row, "(microcode)". */
export interface ShareRow {
  /* The function's address and name, null for the missed row; a row with an address can pin the listing. */
  address: number | null;
  name: string | null;
  label: string;
  kind: string;
  share: string;
  /* The bar's length, 0 to 1 of the heaviest row's. */
  bar: number;
  weight: number;
}

export function shareRows(message: Pick<InsideMessage, "functions" | "missed" | "weight">): ShareRow[] {
  const rows = message.functions.map((row) => ({
    address: row.address as number | null, name: row.name, label: functionLabel(row), kind: row.kind, weight: row.weight,
  }));
  if (message.missed > 0) rows.push({ address: null, name: null, label: "(microcode)", kind: "between instructions", weight: message.missed });
  rows.sort((a, b) => b.weight - a.weight);
  const heaviest = rows[0]?.weight ?? 0;
  return rows.map((row) => ({ ...row, share: shareText(row.weight, message.weight),
    bar: heaviest > 0 ? row.weight / heaviest : 0 }));
}

/*
 * An SVG path of a series over [from, to] in a box width by height, the
 * value top at the box's top: a segment is drawn only to a joined point,
 * so a hold or a hidden time is a break, never a line across it.
 */
export function graphPath(points: readonly TimelinePoint[], from: number, to: number, top: number,
  width: number, height: number): string {
  const x = (at: number) => (((at - from) / Math.max(to - from, 1)) * width).toFixed(1);
  const y = (rate: number) => (height - (Math.min(Math.max(rate, 0), top) / top) * height).toFixed(1);
  let path = "";
  let drawn = false;
  for (const point of points) {
    if (point.at < from || point.at > to) {
      drawn = false;
      continue;
    }
    path += `${drawn && point.joined ? "L" : "M"}${x(point.at)} ${y(point.rate)}`;
    drawn = true;
  }
  return path;
}

/*
 * A graph's left edge: `span` before `now` once the machine has run that
 * long, and when it began until then, so a young graph fills its width from
 * the left and then slides. All graphs share `began`, so they share an axis.
 */
export function graphFrom(began: number | null, now: number, span: number): number {
  return Math.max(now - span, Math.min(began ?? now, now));
}

/* A graph's top: a tenth above the highest value shown, or above `floor` if higher, rounded up to two digits. */
export function graphTop(points: readonly TimelinePoint[], from: number, floor: number): number {
  const above = 1.1 * points.reduce((most, p) => (p.at >= from ? Math.max(most, p.rate) : most), floor);
  const step = 10 ** (Math.floor(Math.log10(above)) - 1);
  return Math.ceil(above / step - 1e-9) * step;
}

/* The series web/page.ts's run statuses give the timeline (docs/inside-view.md 4.4). */
export const STEPS = "steps";
export const MACRO = "macroinstructions";
export const COMPILED = "compiled";

/* The rail's sparkline spans up to the last two minutes; the Speed tab's graphs up to the timeline's five. */
const RAIL_SPAN_MS = 2 * 60_000;
const TAB_SPAN_MS = 5 * 60_000;

/* What web/page.ts tells the view. */
export interface InsideSink {
  /* A new machine: the timeline, every reading and the listing's pin go. */
  machine(): void;
  /* The function the listing is pinned to, null when it follows the heaviest; the page reads it into each watch it makes. */
  readonly pinned: number | null;
  /* Whether the new machine runs the microload the routine names belong to: the release disk's. */
  microload(labelled: boolean): void;
  /* A run status while the machine runs steps, at the page's clock. */
  status(status: RunStatus, at: number): void;
  /* The machine stopped running steps (held, stopped): the series break here. */
  gap(): void;
  /* The watch the page sent. */
  watch(watch: Watch | null): void;
  /* An inside message that passed its check. */
  message(message: InsideMessage): void;
  /* The who-line's figure, the machine's speed as a multiple of a CADR's, or null while it has none. */
  speed(ratio: number | null): void;
}

/* The elements a list of bars is drawn with: web/main.ts's document, or a test's. */
export type Maker = Pick<Document, "createElement">;

/*
 * The five heaviest functions as the rail draws them: each a name, a bar
 * and a share. Names are set as text, so a name that is markup shows its
 * characters.
 */
export function renderBars(document: Maker, list: Pick<HTMLElement, "replaceChildren">, rows: readonly ShareRow[]): void {
  list.replaceChildren(...rows.map((row) => {
    const item = document.createElement("span");
    item.className = "row";
    const name = document.createElement("span");
    name.className = "name";
    name.textContent = row.label;
    name.title = row.label;
    const bar = document.createElement("span");
    bar.className = "bar";
    const fill = document.createElement("span");
    fill.style.width = `${(row.bar * 100).toFixed(1)}%`;
    bar.append(fill);
    const share = document.createElement("span");
    share.className = "share";
    share.textContent = row.share;
    item.append(name, bar, share);
    return item;
  }));
}

/* The Lisp tab's table body: share, bar, function, kind. */
export function renderTable(document: Maker, body: Pick<HTMLElement, "replaceChildren">, rows: readonly ShareRow[]): void {
  body.replaceChildren(...rows.map((row) => {
    const tr = document.createElement("tr");
    const cell = (text: string, className: string) => {
      const td = document.createElement("td");
      td.className = className;
      td.textContent = text;
      return td;
    };
    const barCell = document.createElement("td");
    barCell.className = "bar";
    const fill = document.createElement("span");
    fill.style.width = `${(row.bar * 100).toFixed(1)}%`;
    barCell.append(fill);
    tr.append(cell(row.share, "share"), barCell, cell(row.label, "name"), cell(row.kind, "kind"));
    /* Only a FEF can be listed: another kind's address is not a FEF's (a U-entry's is its index). */
    if (row.address !== null && row.kind === "fef-pointer") {
      tr.setAttribute("data-address", String(row.address));
      if (row.name !== null) tr.setAttribute("data-name", row.name);
      tr.setAttribute("tabindex", "0");
      tr.setAttribute("title", "List this function and pin the listing to it");
    }
    return tr;
  }));
}

/* An element the view needs from web/index.html. */
function find<T extends Element>(document: Document, id: string): T {
  const element = document.getElementById(id);
  if (element === null) throw new Error(`the page has no #${id}`);
  return element as unknown as T;
}

/* The flips within the axis from `from` to `to` as vertical marks across a graph `width` by `height`. */
export function flipsPath(flips: readonly number[], from: number, to: number, width: number, height: number): string {
  return flips.filter((at) => at >= from && at <= to)
    .map((at) => `M${(((at - from) / Math.max(to - from, 1)) * width).toFixed(1)} 0V${height}`).join("");
}

/* The guest's counters the Memory tab graphs, by the names web/inside.ts gives them, and the consing rate's series. */
export const MAP_RELOADS = ["%COUNT-FIRST-LEVEL-MAP-RELOADS", "%COUNT-SECOND-LEVEL-MAP-RELOADS"] as const;
export const DISK_PAGES = ["%COUNT-DISK-PAGE-READS", "%COUNT-DISK-PAGE-WRITES"] as const;
export const DISK_OPERATIONS = ["%COUNT-DISK-PAGE-READ-OPERATIONS", "%COUNT-DISK-PAGE-WRITE-OPERATIONS"] as const;
export const CONSED = "consed";
const GRAPHED_COUNTERS: ReadonlySet<string> = new Set([...MAP_RELOADS, ...DISK_PAGES, ...DISK_OPERATIONS, ...GC_WORK]);

/* One graph: its SVG paths (a second series dashed), the flips' marks, and the latest value beside it as text. */
interface Graph {
  svg: SVGSVGElement;
  line: SVGPathElement;
  second: SVGPathElement | null;
  mark: SVGPathElement | null;
  flips: SVGPathElement | null;
  value: HTMLElement;
}

/*
 * The rail and the view, drawn at the rate their readings come and never
 * while the document is hidden. web/main.ts says what is shown (show);
 * a part that is not shown is not drawn, and is drawn from the latest
 * readings when it is shown again.
 */
export class InsideView implements InsideSink {
  private readonly document: Document;
  private readonly timeline = new Timeline();
  private latest: InsideMessage | null = null;
  private run: RunStatus | null = null;
  /*
   * The last status's counts, which every series is a difference of; null
   * after a gap, so the first status after one sets the level and gives no
   * point.
   */
  private last: { at: number; steps: bigint; icount: bigint; compiled: bigint } | null = null;
  private shown: Shown = { rail: false, view: null, slow: false };
  private ratio: number | null = null;

  private readonly railFigure: HTMLElement;
  private readonly railSpark: Graph;
  private readonly railTier: HTMLElement;
  private readonly railNow: HTMLElement;
  private readonly railTop: HTMLElement;
  private readonly viewNow: HTMLElement;
  private readonly viewCaption: HTMLElement;
  private readonly viewRows: HTMLElement;
  private readonly graphs: Record<typeof STEPS | typeof MACRO | typeof COMPILED, Graph>;
  private readonly facts: HTMLElement;
  private readonly micro: MicroView;
  private readonly registers: RegistersView;
  private readonly memory: MemoryView;
  private readonly listing: ListingView;
  private readonly memoryGraphs: Record<"consed" | "gc" | "reloads" | "pages" | "operations", Graph>;
  /* The worker's clock at the latest counters' and collector's readings drawn, so a reading that carried over adds no point. */
  private countsAt: number | null = null;
  private collectorAt: number | null = null;

  /*
   * loads fetches and checks the Microcode tab's page material, the
   * routine names (web/micro-labels.ts) and the compiled words
   * (web/t1-words.ts); typeGcOn types the Memory tab's form into the
   * machine and is called only from its Type it button.
   */
  constructor(document: Document, loads: MicroLoads, typeGcOn: () => void, pinChanged: () => void) {
    this.document = document;
    const graph = (id: string): Graph => {
      const svg = find<SVGSVGElement>(document, id);
      return { svg, line: svg.querySelector<SVGPathElement>(".line")!, second: svg.querySelector<SVGPathElement>(".second"),
        mark: svg.querySelector<SVGPathElement>(".cadr"), flips: svg.querySelector<SVGPathElement>(".flips"),
        value: find<HTMLElement>(document, `${id}-value`) };
    };
    this.railFigure = find(document, "rail-figure");
    this.railSpark = graph("rail-spark");
    this.railTier = find(document, "rail-tier");
    this.railNow = find(document, "rail-now");
    this.railTop = find(document, "rail-top");
    this.viewNow = find(document, "inside-now");
    this.viewCaption = find(document, "inside-caption");
    this.viewRows = find(document, "inside-functions");
    this.listing = new ListingView(document, {
      title: find(document, "inside-listing-title"), pin: find<HTMLButtonElement>(document, "inside-listing-pin"),
      note: find(document, "inside-listing-note"), rows: find(document, "inside-listing-rows"), functions: this.viewRows,
    }, shareText, pinChanged);
    this.graphs = { [STEPS]: graph("inside-steps"), [MACRO]: graph("inside-macro"), [COMPILED]: graph("inside-compiled") };
    this.facts = find(document, "inside-facts");
    this.micro = new MicroView(document, {
      map: find(document, "micro-map"), cursor: find(document, "micro-cursor"), rows: find(document, "micro-rows"),
      columns: find(document, "micro-columns"), promBar: find(document, "micro-prom-bar"), prom: find(document, "micro-prom"),
      readout: find(document, "micro-readout"), caption: find(document, "micro-caption"), names: find(document, "micro-names"),
      routines: find(document, "micro-routines"), railMap: find(document, "rail-micro"), railCaption: find(document, "rail-micro-top"),
      marks: find(document, "micro-marks"), tierNote: find(document, "micro-tier-note"), tierList: find(document, "micro-tier-list"),
    }, shareText, loads);
    this.registers = new RegistersView(document, {
      macro: find(document, "regs-macro"), macroAge: find(document, "regs-macro-age"),
      processor: find(document, "regs-processor"), processorAge: find(document, "regs-processor-age"), stack: find(document, "regs-stack"),
    }, () => this.micro.labelsWanted());
    this.memory = new MemoryView(document, {
      state: find(document, "gc-state"), lamp: find(document, "gc-lamp"), offer: find(document, "gc-offer"),
      typeIt: find<HTMLButtonElement>(document, "gc-type"), progress: find(document, "gc-progress"), progressBar: find(document, "gc-progress-bar"),
      progressText: find(document, "gc-progress-text"), regions: find(document, "memory-regions"),
      spaces: find(document, "memory-spaces"), counters: find(document, "memory-counters"),
      pageMap: find<HTMLCanvasElement>(document, "memory-page-map"), pageLegend: find(document, "memory-page-legend"),
      railLine: find(document, "rail-gc"), railText: find(document, "rail-gc-text"),
    }, typeGcOn);
    this.memoryGraphs = {
      consed: graph("memory-consed"), gc: graph("memory-gc"), reloads: graph("memory-reloads"),
      pages: graph("memory-pages"), operations: graph("memory-operations"),
    };
    this.draw();
  }

  show(shown: Shown): void {
    this.shown = shown;
    this.draw();
  }

  /* The function the listing is pinned to, null when it follows the heaviest. */
  get pinned(): number | null {
    return this.listing.pinned;
  }

  machine(): void {
    this.timeline.clear();
    this.latest = null;
    this.run = null;
    this.last = null;
    this.micro.machine();
    this.registers.machine();
    this.memory.machine();
    this.listing.machine();
    this.countsAt = null;
    this.collectorAt = null;
    this.draw();
  }

  microload(labelled: boolean): void {
    this.micro.microload(labelled);
  }

  status(status: RunStatus, at: number): void {
    /* Steps run in compiled microcode show that the core holds T1's module for the loaded control store. */
    if (status.tier === 1 && status.compiledSteps > 0n) this.micro.compiledRuns();
    this.run = status;
    const last = this.last;
    this.last = { at, steps: status.steps, icount: status.icount, compiled: status.compiledSteps };
    if (last !== null && at > last.at && status.steps >= last.steps) {
      const seconds = (at - last.at) / 1000;
      const steps = status.steps - last.steps;
      this.timeline.point(STEPS, at, Number(steps) / seconds);
      this.timeline.point(MACRO, at, Number(status.icount - last.icount) / seconds);
      if (steps > 0n) this.timeline.point(COMPILED, at, Number(status.compiledSteps - last.compiled) / Number(steps));
    }
    this.drawSpeed();
  }

  /* No status since the last gap means no point to break from. */
  gap(): void {
    this.collectorAt = null;
    if (this.last === null) return;
    this.last = null;
    this.timeline.gap();
  }

  watch(watch: Watch | null): void {
    if (watch !== null) return;
    this.timeline.unwatched();
    this.collectorAt = null;
  }

  /*
   * A message's readings go on the timeline at the page's clock: a reading's
   * time is the worker's, so it is placed as far before now as it was read
   * before the message was posted; its rate is taken over the worker's own
   * interval, which the message's delivery does not stretch.
   */
  message(message: InsideMessage): void {
    this.latest = message;
    const shift = performance.now() - message.at;
    if (message.countsAt !== null && message.countsAt !== this.countsAt) {
      this.countsAt = message.countsAt;
      /* The collector's generation goes with the counters only when both came from the same reading. */
      const generation = message.collector.at === message.countsAt ? message.collector.generation : null;
      this.timeline.reading(message.countsAt, message.counts.filter((c) => GRAPHED_COUNTERS.has(c.name)),
        { drawAt: message.countsAt + shift, generation });
    }
    const collector = message.collector;
    if (collector.at !== null && collector.at !== this.collectorAt) {
      const before = this.collectorAt;
      this.collectorAt = collector.at;
      if (before !== null && collector.at > before) this.timeline.point(CONSED, collector.at + shift, collector.consed / ((collector.at - before) / 1000));
      if (collector.flipped) this.timeline.flip(collector.at + shift);
    }
    this.micro.message(message.micro, message.prom);
    this.registers.update(message);
    this.memory.update(message);
    this.drawLisp();
    this.drawMicro();
    this.drawRegisters();
    this.drawMemory();
  }

  speed(ratio: number | null): void {
    if (ratio === this.ratio) return;
    this.ratio = ratio;
    this.drawSpeed();
  }

  private get hidden(): boolean {
    return this.document.visibilityState === "hidden";
  }

  private draw(): void {
    this.drawSpeed();
    this.drawLisp();
    this.drawMicro();
    this.drawRegisters();
    this.drawMemory();
  }

  private drawRegisters(): void {
    if (!this.hidden && this.shown.view === "registers") this.registers.draw();
  }

  /* The rail's collector lamp and the Memory tab with its graphs. */
  private drawMemory(): void {
    if (this.hidden) return;
    if (this.shown.rail) this.memory.drawRail();
    if (this.shown.view !== "memory") return;
    this.memory.drawTab();
    const now = performance.now();
    const g = this.memoryGraphs;
    this.drawGraph(g.consed, CONSED, TAB_SPAN_MS, now, 1, "words consed per second over the last five minutes");
    this.drawGraph(g.gc, GC_WORK[0], TAB_SPAN_MS, now, 1, "cons work (solid) and scavenger work (dashed) per second", undefined, GC_WORK[1]);
    this.drawGraph(g.reloads, MAP_RELOADS[0], TAB_SPAN_MS, now, 1,
      "first-level (solid) and second-level (dashed) map reloads per second", undefined, MAP_RELOADS[1]);
    this.drawGraph(g.pages, DISK_PAGES[0], TAB_SPAN_MS, now, 1, "disk pages read (solid) and written (dashed) per second",
      undefined, DISK_PAGES[1]);
    this.drawGraph(g.operations, DISK_OPERATIONS[0], TAB_SPAN_MS, now, 1,
      "disk read (solid) and write (dashed) operations per second", undefined, DISK_OPERATIONS[1]);
  }

  /* The Microcode tab and the rail's map, with the caption of docs/inside-view.md 3.2 for the tier the machine runs. */
  private drawMicro(): void {
    this.micro.show(this.shown.view === "microcode", this.shown.rail, this.microCaption());
  }

  private microCaption(): string {
    const sample = "A sample, not a profile: the word about to run where each chunk of steps ended, its weight halving every " +
      "4 seconds of running.";
    if (this.run === null) return sample;
    if (this.run.tier === 0) return `${sample} The machine runs the emulator alone (T0), which can end a chunk at any word.`;
    const compiled = this.timeline.series.get(COMPILED)?.at(-1)?.rate;
    const share = compiled === undefined ? "" : ` (${shareText(compiled, 1)} of steps)`;
    return `${sample} Under compiled microcode${share} a chunk ends only where compiled code hands control back to ` +
      "the emulator, so the samples may cluster at those words; the page opened with ?tier=0 runs the emulator alone " +
      "and samples without that bias.";
  }

  /* The rail's Speed and the Speed tab. */
  private drawSpeed(): void {
    if (this.hidden) return;
    const now = performance.now();
    const run = this.run;
    const compiled = this.timeline.series.get(COMPILED)?.at(-1)?.rate;
    if (this.shown.rail) {
      const share = compiled === undefined ? "" : ` ${shareText(compiled, 1)}`;
      const tier = run === null ? "" : run.tier === 1 ? `T1${share}` : "T0 alone";
      this.railFigure.replaceChildren(this.ratio === null ? "--" : this.ratio.toFixed(1), this.unit("x a CADR"));
      this.railTier.textContent = run === null ? "" : `${tier}${run.idle ? ", idle" : ""}`;
      this.drawGraph(this.railSpark, STEPS, RAIL_SPAN_MS, now, CADR_STEPS_PER_SECOND,
        "steps per second over up to the last two minutes");
    }
    if (this.shown.view === "speed") {
      this.drawGraph(this.graphs[STEPS], STEPS, TAB_SPAN_MS, now, CADR_STEPS_PER_SECOND,
        "microinstructions per second over the last five minutes, a CADR's 5.56 M marked");
      this.drawGraph(this.graphs[MACRO], MACRO, TAB_SPAN_MS, now, 1, "macroinstructions per second over the last five minutes");
      this.drawGraph(this.graphs[COMPILED], COMPILED, TAB_SPAN_MS, now, 1, "the share of steps run in compiled microcode", 1);
      this.drawFacts(compiled);
    }
  }

  private unit(text: string): HTMLElement {
    const unit = this.document.createElement("small");
    unit.textContent = text;
    return unit;
  }

  /*
   * A graph of one series, and a `second` drawn dashed on the same scale, over up to the last `span` ms to
   * `now` (graphFrom), with the flips marked; `fixed` pins its top (a share's 1), else the top follows the
   * values above `floor`.
   */
  private drawGraph(graph: Graph, name: string, span: number, now: number, floor: number, what: string, fixed?: number,
    second?: string): void {
    const points = this.timeline.series.get(name) ?? [];
    const others = second === undefined ? [] : this.timeline.series.get(second) ?? [];
    const { width, height } = graph.svg.viewBox.baseVal;
    const from = graphFrom(this.timeline.began, now, span);
    const top = fixed ?? Math.max(graphTop(points, from, floor), graphTop(others, from, floor));
    graph.line.setAttribute("d", graphPath(points, from, now, top, width, height));
    graph.second?.setAttribute("d", graphPath(others, from, now, top, width, height));
    graph.flips?.setAttribute("d", flipsPath(this.timeline.flips, from, now, width, height));
    if (graph.mark !== null) {
      const y = (height - (CADR_STEPS_PER_SECOND / top) * height).toFixed(1);
      graph.mark.setAttribute("d", `M0 ${y}H${width}`);
    }
    const latest = points.at(-1);
    const latestSecond = others.at(-1);
    const rate = (point: TimelinePoint | undefined) => point === undefined ? "-" : rateText(point.rate);
    const text = latest === undefined ? "-" : fixed === 1 ? shareText(latest.rate, 1) :
      second === undefined ? rateText(latest.rate) : `${rate(latest)} / ${rate(latestSecond)}`;
    graph.value.textContent = text;
    graph.svg.setAttribute("aria-label", `A graph of ${what}; latest ${text}`);
  }

  /* The Speed tab's facts under its graphs, as text. */
  private drawFacts(compiled: number | undefined): void {
    const m = this.latest;
    const tier = this.run === null ? "-" : this.run.tier === 0 ? "T0, the emulator alone" :
      compiled === undefined ? "T1, compiled microcode" : `T1, ${shareText(compiled, 1)} of steps in compiled microcode`;
    const facts: [string, string][] = [
      ["Against a CADR", this.ratio === null ? "measuring" : speedText(this.ratio)],
      ["Tier", tier],
      ["Idle policy", this.run === null ? "-" : this.run.idle ? "throttling: the machine is idle" : "running at full speed"],
      ["Slices sampled", m === null ? "-" : m.samples.toLocaleString("en-US")],
      ["Missed", m === null ? "-" : `${shareText(m.missed, m.weight)} of the profile's weight`],
    ];
    this.facts.replaceChildren(...facts.flatMap(([term, value]) => {
      const dt = this.document.createElement("dt");
      dt.textContent = term;
      const dd = this.document.createElement("dd");
      dd.textContent = value;
      return [dt, dd];
    }));
  }

  /* The rail's Now running and the Lisp tab. */
  private drawLisp(): void {
    if (this.hidden) return;
    const m = this.latest;
    const now = m === null ? "waiting for a sample" : m.now === null ? "(between instructions)" : functionLabel(m.now);
    if (this.shown.rail) {
      this.railNow.textContent = now;
      this.railNow.title = now;
      /* The five heaviest functions; the missed weight is the Lisp tab's row alone. */
      renderBars(this.document, this.railTop, m === null ? [] : shareRows({ ...m, missed: 0 }).slice(0, 5));
    }
    if (this.shown.view === "lisp") {
      this.viewNow.textContent = now;
      this.viewCaption.textContent = m === null ? "No samples yet." :
        `Shares of the host's time over the last few seconds of running, from ${m.samples.toLocaleString("en-US")} ` +
        "slices sampled since the machine started.";
      /* Each message replaces the rows, so the focus moves to the new row of the function that had it. */
      const active = this.document.activeElement;
      const focused = active !== null && this.viewRows.contains(active) ? active.getAttribute("data-address") : null;
      renderTable(this.document, this.viewRows, m === null ? [] : shareRows(m));
      if (focused !== null)
        [...this.viewRows.children].find((tr): tr is HTMLElement => tr.getAttribute("data-address") === focused)
          ?.focus({ preventScroll: true });
      this.listing.draw(m?.listing, m?.at ?? 0);
    }
  }
}
