// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// The Inside view's Microcode tab and the rail's small map
// (docs/inside-view.md 6, 7.2, 8): the control store's 16,384 words as a
// heat map of the worker's decayed micro-PC weights, the share of samples
// in the PROM, and the heaviest routines, named from the microcode's
// labels (web/micro-labels.ts) when the machine runs the microload they
// belong to. The map is one canvas pixel a cell, scaled by the stylesheet
// with image-rendering: pixelated. The parts with no DOM (binning, the
// heat scale and its colours, the routines' weights, the cell under a
// point, the words T1 leaves to the emulator) are exported for the unit
// tests; MicroView draws. Under T1, the words T1's module does not compile
// (web/t1-words.ts) are outlined on the map and listed under it, so the
// map shows whether the hot words are the compiled ones.

import { CONTROL_WORDS, type MicroLabels, octal } from "./micro-labels.ts";
import type { T1Words } from "./t1-words.ts";

/* The tab's map: 0200 words a row, so a row's first address is a round octal number; labelled every 16 rows. */
export const MAP_SIDE = 128;
const ROW_LABEL_EVERY = 16;
const COLUMN_LABEL_EVERY = 32;
/* The rail's map: 64 by 64 cells of four words each. */
export const RAIL_SIDE = 64;
const RAIL_WORDS_PER_CELL = CONTROL_WORDS / (RAIL_SIDE * RAIL_SIDE);
/* The top routines' table holds the 16 heaviest. */
export const HOT_ROUTINES = 16;
/* The heat scale spans three decades under the heaviest cell; a lighter cell with any weight still shows. */
const DECADES = 3;
const LEVEL_FLOOR = 0.12;

/*
 * Sums each run of perCell adjacent words into one cell: the rail's map
 * is the control store binned four words a cell.
 */
export function binWords(weights: ArrayLike<number>, perCell: number): Float64Array {
  const cells = new Float64Array(Math.ceil(weights.length / perCell));
  for (let word = 0; word < weights.length; word++) cells[Math.floor(word / perCell)]! += weights[word]!;
  return cells;
}

/*
 * A cell's place on the heat scale, 0 to 1: 0 for no weight, else
 * logarithmic over DECADES below the heaviest cell, never under
 * LEVEL_FLOOR, so one sample among millions is still seen.
 */
export function heatLevel(weight: number, heaviest: number): number {
  if (!(weight > 0 && heaviest > 0)) return 0;
  return Math.min(1, Math.max(LEVEL_FLOOR, 1 + Math.log10(weight / heaviest) / DECADES));
}

/*
 * The heat ramp (docs/inside-view.md 8): from the paper (--paper, no
 * samples) through a pale amber and the latched key's amber (--latch) and
 * a burnt amber to its ink (--latch-ink), each stop darker than the one
 * before, so the scale reads in luminance alone.
 */
const RAMP_STOPS: readonly (readonly [number, number, number, number])[] = [
  [0, 0xf6, 0xf4, 0xec],
  [LEVEL_FLOOR, 0xf3, 0xe4, 0xb8],
  [0.45, 0xf2, 0xc4, 0x5a],
  [0.75, 0xb8, 0x74, 0x1e],
  [1, 0x3b, 0x2a, 0x10],
];
/* The case colour (--case): what a cell outside the selected routine fades toward. */
const CASE: readonly [number, number, number] = [0xdc, 0xd8, 0xcd];
const FADE = 0.72;

/* The heat ramp's colour at a level, 0 to 1, as red, green and blue. */
export function heatColour(level: number): [number, number, number] {
  const above = RAMP_STOPS.findIndex(([at]) => at >= level);
  if (above <= 0) return [RAMP_STOPS[0]![1], RAMP_STOPS[0]![2], RAMP_STOPS[0]![3]];
  const [a, b] = [RAMP_STOPS[above - 1]!, RAMP_STOPS[above]!];
  const t = (level - a[0]) / (b[0] - a[0]);
  return [1, 2, 3].map((n) => Math.round(a[n]! + (b[n]! - a[n]!) * t)) as [number, number, number];
}

/*
 * Writes cells as RGBA pixels into out, one a cell, by heat over the
 * heaviest cell; with a range of cells given, those outside it fade toward
 * the case colour, so a selected routine stands out with its heat intact.
 */
export function heatImage(cells: ArrayLike<number>, out: Uint8ClampedArray, range: { from: number; to: number } | null): void {
  let heaviest = 0;
  for (let n = 0; n < cells.length; n++) heaviest = Math.max(heaviest, cells[n]!);
  for (let n = 0; n < cells.length; n++) {
    const colour = heatColour(heatLevel(cells[n]!, heaviest));
    const faded = range !== null && (n < range.from || n >= range.to);
    for (let c = 0; c < 3; c++) out[4 * n + c] = faded ? colour[c]! + (CASE[c]! - colour[c]!) * FADE : colour[c]!;
    out[4 * n + 3] = 255;
  }
}

/* The most words the map outlines and the list under it names; the rest are counted. */
export const DECLINED_SHOWN = 32;

/* The control-store words T1's module does not compile, in address order: the emulator runs them. */
export const declinedWords = (words: T1Words): number[] =>
  Array.from({ length: CONTROL_WORDS }, (_, word) => word).filter((word) => !words.has(word));

/* A word's cell on the map as the percentages of the map's width and height at its top-left corner, for the cursor and the outlines. */
export const cellOrigin = (word: number): { left: number; top: number } =>
  ({ left: ((word % MAP_SIDE) / MAP_SIDE) * 100, top: (Math.floor(word / MAP_SIDE) / MAP_SIDE) * 100 });

/* What the readout says of a word's tier, with the compiled set loaded. */
export const tierText = (words: T1Words, word: number): string =>
  words.has(word) ? "compiled by T1" : "run by the emulator";

/* The count line under the map's legend. */
export const tierCount = (words: T1Words): string => `T1 compiles ${words.count} of ${CONTROL_WORDS} words.`;

/* The words the emulator runs as text, each with its address and, when the labels are loaded, its routine and offset. */
export function declinedList(declined: readonly number[], labels: MicroLabels | null): string {
  if (declined.length === 0) return "Run by the emulator: no words.";
  const shown = declined.slice(0, DECLINED_SHOWN).map((word) => labels === null ? octal(word) : `${octal(word)} ${labels.nameOf(word)}`);
  const more = declined.length > shown.length ? `, and ${declined.length - shown.length} more` : "";
  return `Run by the emulator: ${declined.length} ${declined.length === 1 ? "word" : "words"}: ${shown.join(", ")}${more}`;
}

/* A routine's row in the top routines: its name (or a run of words), its words and its summed weight. */
export interface HotRoutine {
  label: string;
  start: number;
  end: number;
  weight: number;
}

/*
 * The n heaviest routines, heaviest first: with labels, each label's words
 * summed; without, each run of adjacent words with weight, named by its
 * first and last addresses.
 */
export function hotRoutines(weights: ArrayLike<number>, labels: MicroLabels | null, n: number): HotRoutine[] {
  const sum = (start: number, end: number) => {
    let weight = 0;
    for (let word = start; word < end; word++) weight += weights[word]!;
    return weight;
  };
  const routines = labels !== null
    ? labels.routines().map(({ name, start, end }) => ({ label: name, start, end, weight: sum(start, end) }))
    : runs(weights).map(({ start, end }) => ({
      label: end - start === 1 ? octal(start) : `${octal(start)}-${octal(end - 1)}`, start, end, weight: sum(start, end) }));
  return routines.filter((r) => r.weight > 0).sort((a, b) => b.weight - a.weight || a.start - b.start).slice(0, n);
}

/* The runs of adjacent words with weight. */
function runs(weights: ArrayLike<number>): { start: number; end: number }[] {
  const found: { start: number; end: number }[] = [];
  let start = -1;
  for (let word = 0; word <= weights.length; word++) {
    const hot = word < weights.length && weights[word]! > 0;
    if (hot && start < 0) start = word;
    if (!hot && start >= 0) {
      found.push({ start, end: word });
      start = -1;
    }
  }
  return found;
}

/* The cell of a side by side map under a point x, y within a box width by height, or null outside it. */
export function cellAt(x: number, y: number, width: number, height: number, side: number): number | null {
  if (!(x >= 0 && y >= 0 && x < width && y < height)) return null;
  return Math.floor((y / height) * side) * side + Math.floor((x / width) * side);
}

/* The cursor's cell after a key: Left and Right a word, Up and Down a row, Home and End the store's ends. */
export function cursorAfter(cell: number, key: string): number | null {
  const step = { ArrowLeft: -1, ArrowRight: 1, ArrowUp: -MAP_SIDE, ArrowDown: MAP_SIDE }[key];
  if (step !== undefined) return Math.min(CONTROL_WORDS - 1, Math.max(0, cell + step));
  return key === "Home" ? 0 : key === "End" ? CONTROL_WORDS - 1 : null;
}

/* The map's axes: a row's octal first address every 16 rows, a column's octal offset every 32 columns; each at its fraction of the side. */
export const rowLabels = (): { text: string; at: number }[] =>
  Array.from({ length: MAP_SIDE / ROW_LABEL_EVERY }, (_, n) =>
    ({ text: octal(n * ROW_LABEL_EVERY * MAP_SIDE), at: (n * ROW_LABEL_EVERY) / MAP_SIDE }));
export const columnLabels = (): { text: string; at: number }[] =>
  Array.from({ length: MAP_SIDE / COLUMN_LABEL_EVERY }, (_, n) =>
    ({ text: `+${(n * COLUMN_LABEL_EVERY).toString(8)}`, at: (n * COLUMN_LABEL_EVERY) / MAP_SIDE }));

/* The share of total as the view writes it (web/inside-view.ts shareText). */
type ShareText = (weight: number, total: number) => string;

/*
 * Where the routine names stand: not for this machine's microload; for it
 * but not yet fetched; fetching; loaded; or failed with a reason.
 */
type Names = { state: "absent" } | { state: "wanted" } | { state: "loading" } | { state: "ready"; labels: MicroLabels } | { state: "failed"; reason: string };

/*
 * Where the compiled words stand: no step yet run in compiled microcode
 * (the marks, the count line and the list are absent); some run, but the words not yet fetched;
 * fetching; loaded; or failed with a reason.
 */
type Compiled = { state: "absent" } | { state: "wanted" } | { state: "loading" } |
  { state: "ready"; words: T1Words; declined: readonly number[] } | { state: "failed"; reason: string };

/* How the view fetches and checks its page material: the routine names, and the words T1's module compiles. */
export interface MicroLoads {
  labels: () => Promise<MicroLabels>;
  t1Words: () => Promise<T1Words>;
}

/* A row of the top routines' table, by its cells' parts. */
interface RoutineRow {
  tr: HTMLTableRowElement;
  share: HTMLElement;
  fill: HTMLElement;
  button: HTMLButtonElement;
  words: HTMLElement;
}

/* The Microcode tab's elements in web/index.html. */
export interface MicroElements {
  map: HTMLCanvasElement;
  cursor: HTMLElement;
  rows: HTMLElement;
  columns: HTMLElement;
  promBar: HTMLElement;
  prom: HTMLElement;
  readout: HTMLElement;
  caption: HTMLElement;
  names: HTMLElement;
  routines: HTMLElement;
  railMap: HTMLCanvasElement;
  railCaption: HTMLElement;
  marks: HTMLElement;
  tierNote: HTMLElement;
  tierList: HTMLElement;
}

/*
 * The Microcode tab and the rail's map, drawn from the latest weights. A
 * selected routine (a click on its row or on one of its cells) fades the
 * rest of the map; the cursor, moved by the pointer or the keyboard, names
 * the word under it.
 */
export class MicroView {
  private readonly document: Document;
  private readonly e: MicroElements;
  private readonly shareText: ShareText;
  private readonly loads: MicroLoads;
  private weights: Float32Array | null = null;
  private prom = 0;
  private names: Names = { state: "absent" };
  private compiled: Compiled = { state: "absent" };
  /* The list text last written, so an unchanged list is not rewritten and a selection in it survives each message. */
  private listed = "";
  private selected: { start: number; end: number } | null = null;
  /* The word the keyboard's cursor is on, null until the map is focused; the pointer's word while it is over the map. */
  private cursor: number | null = null;
  private pointed: number | null = null;
  private tabShown = false;
  private railShown = false;
  private caption = "";
  /* The table's rows, made once, and the routines they show. */
  private readonly rows: RoutineRow[];
  private hot: readonly HotRoutine[] = [];

  constructor(document: Document, elements: MicroElements, shareText: ShareText, loads: MicroLoads) {
    this.document = document;
    this.e = elements;
    this.shareText = shareText;
    this.loads = loads;
    const place = (box: HTMLElement, labels: { text: string; at: number }[], edge: "top" | "left") =>
      box.replaceChildren(...labels.map(({ text, at }) => {
        const label = document.createElement("span");
        label.textContent = text;
        label.style[edge] = `${(at * 100).toFixed(4)}%`;
        return label;
      }));
    place(elements.rows, rowLabels(), "top");
    place(elements.columns, columnLabels(), "left");
    this.rows = Array.from({ length: HOT_ROUTINES }, (_, n) => this.makeRow(n));
    elements.routines.replaceChildren(...this.rows.map((row) => row.tr));
    this.wire();
  }

  /* Whether the machine runs the microload the labels belong to (the release disk's); the names are fetched once, when first shown. */
  microload(labelled: boolean): void {
    if (!labelled) this.names = { state: "absent" };
    /* A failed fetch is tried again for a new machine. */
    else if (this.names.state === "absent" || this.names.state === "failed") this.names = { state: "wanted" };
    this.draw();
  }

  /*
   * The machine runs steps in T1's compiled microcode, so the core holds
   * the module for the loaded control store; its words are fetched when
   * the tab is first shown.
   */
  compiledRuns(): void {
    if (this.compiled.state !== "absent") return;
    this.compiled = { state: "wanted" };
    this.draw();
  }

  /* A new machine: its weights are not yet read; drawn at the next show. */
  machine(): void {
    this.weights = null;
    this.prom = 0;
    this.selected = null;
    this.compiled = { state: "absent" };
  }

  /* The latest weights; drawn at the next show. */
  message(micro: Float32Array, prom: number): void {
    this.weights = micro;
    this.prom = prom;
  }

  /* What is shown, and the caption under the map, which names the tier. */
  show(tab: boolean, rail: boolean, caption: string): void {
    this.tabShown = tab;
    this.railShown = rail;
    this.caption = caption;
    this.draw();
  }

  /* The labels for another board (the micro stack's names), fetched once when first asked for; null until they are ready. */
  labelsWanted(): MicroLabels | null {
    if (this.names.state === "wanted") this.fetchNames();
    return this.labels;
  }

  private get labels(): MicroLabels | null {
    return this.names.state === "ready" ? this.names.labels : null;
  }

  private draw(): void {
    if (this.document.visibilityState === "hidden") return;
    if (this.names.state === "wanted" && (this.tabShown || this.railShown)) this.fetchNames();
    if (this.compiled.state === "wanted" && this.tabShown) this.fetchCompiled();
    if (this.tabShown) this.drawTab();
    if (this.railShown) this.drawRail();
  }

  /* Fetches the names once; an answer that comes after the machine changed microload is dropped. */
  private fetchNames(): void {
    const fetching: Names = { state: "loading" };
    this.names = fetching;
    void this.loads.labels().then(
      (labels): Names => ({ state: "ready", labels }),
      (error: unknown): Names => ({ state: "failed", reason: error instanceof Error ? error.message : String(error) }),
    ).then((names) => {
      if (this.names !== fetching) return;
      this.names = names;
      this.draw();
    });
  }

  /* Fetches the compiled words once; an answer that comes after the machine changed is dropped. */
  private fetchCompiled(): void {
    const fetching: Compiled = { state: "loading" };
    this.compiled = fetching;
    void this.loads.t1Words().then(
      (words): Compiled => ({ state: "ready", words, declined: declinedWords(words) }),
      (error: unknown): Compiled => ({ state: "failed", reason: error instanceof Error ? error.message : String(error) }),
    ).then((compiled) => {
      if (this.compiled !== fetching) return;
      this.compiled = compiled;
      this.draw();
    });
  }

  private total(): number {
    let sum = this.prom;
    for (const w of this.weights ?? []) sum += w;
    return sum;
  }

  private drawTab(): void {
    const weights = this.weights ?? new Float32Array(CONTROL_WORDS);
    const total = this.total();
    const range = this.selected === null ? null : { from: this.selected.start, to: this.selected.end };
    paint(this.e.map, weights, range);
    this.e.promBar.style.width = `${total > 0 ? ((100 * this.prom) / total).toFixed(1) : 0}%`;
    this.e.prom.textContent = total > 0 ? `${this.shareText(this.prom, total)} of samples` : "-";
    const hot = hotRoutines(weights, this.labels, HOT_ROUTINES);
    this.drawRoutines(hot, total);
    const heaviest = hot.slice(0, 3).map((r) => `${r.label} ${this.shareText(r.weight, total)}`).join(", ");
    this.e.map.setAttribute("aria-label", `The control store's 16,384 words by their share of samples` +
      (heaviest === "" ? "; no samples yet" : `; heaviest ${heaviest}`) +
      (this.compiled.state === "ready" ? `; ${this.compiled.declined.length > DECLINED_SHOWN ? `the first ${DECLINED_SHOWN} of ` : ""}the ${this.compiled.declined.length} words the emulator runs are outlined` : ""));
    this.e.caption.textContent = this.caption;
    this.e.names.textContent = this.namesNote();
    this.drawTier();
    this.drawReadout(weights, total);
  }

  /*
   * The top routines' table body: share, bar, routine (a button that
   * selects it), words. Its rows are made once and updated in place, so
   * a focused button, a press and a text selection survive each message.
   */
  private drawRoutines(hot: readonly HotRoutine[], total: number): void {
    const heaviest = hot[0]?.weight ?? 0;
    this.hot = hot;
    this.rows.forEach((row, n) => {
      const routine = hot[n];
      row.tr.hidden = routine === undefined;
      if (routine === undefined) return;
      const selected = this.selected?.start === routine.start && this.selected.end === routine.end;
      row.tr.className = selected ? "selected" : "";
      row.share.textContent = this.shareText(routine.weight, total);
      row.fill.style.width = `${heaviest > 0 ? ((100 * routine.weight) / heaviest).toFixed(1) : 0}%`;
      row.button.textContent = routine.label;
      row.button.setAttribute("aria-pressed", String(selected));
      row.words.textContent = routine.end - routine.start === 1 ? octal(routine.start) : `${octal(routine.start)}-${octal(routine.end - 1)}`;
    });
  }
  
  /* One row of the top routines' table; its button selects the routine shown in it. */
  private makeRow(n: number): RoutineRow {
    const doc = this.document;
    const td = (className: string) => {
      const cell = doc.createElement("td");
      cell.className = className;
      return cell;
    };
    const [share, bar, name, words] = [td("share"), td("bar"), td("name"), td("kind")];
    const fill = doc.createElement("span");
    bar.append(fill);
    const button = doc.createElement("button");
    button.type = "button";
    button.onclick = () => {
      const routine = this.hot[n];
      if (routine === undefined) return;
      const same = this.selected?.start === routine.start && this.selected.end === routine.end;
      this.select(same ? null : routine);
    };
    name.append(button);
    const tr = doc.createElement("tr");
    tr.append(share, bar, name, words);
    return { tr, share, fill, button, words };
  }
  
  /*
   * The count line, the list and the outlines of the words the emulator
   * runs: absent until compiled microcode runs, shown once the compiled
   * words are loaded.
   */
  private drawTier(): void {
    const compiled = this.compiled;
    this.e.tierNote.hidden = compiled.state === "absent";
    this.e.tierNote.textContent = this.tierNote();
    this.e.tierList.hidden = compiled.state !== "ready";
    const declined = compiled.state === "ready" ? compiled.declined : [];
    const list = compiled.state === "ready" ? declinedList(declined, this.labels) : "";
    if (list === this.listed) return;
    this.listed = list;
    this.e.tierList.textContent = list;
    this.e.marks.replaceChildren(...declined.slice(0, DECLINED_SHOWN).map((word) => {
      const mark = this.document.createElement("span");
      const { left, top } = cellOrigin(word);
      mark.style.left = `${left}%`;
      mark.style.top = `${top}%`;
      return mark;
    }));
  }

  private tierNote(): string {
    switch (this.compiled.state) {
      case "absent": return "";
      case "wanted":
      case "loading": return "Loading the compiled words.";
      case "failed": return `The compiled words are not shown: ${this.compiled.reason}.`;
      case "ready": return tierCount(this.compiled.words);
    }
  }

  private namesNote(): string {
    switch (this.names.state) {
      case "absent": return "This machine is not on the release disk, whose microcode 323 the routine names belong to, so its words are shown by address.";
      case "wanted":
      case "loading": return "Loading the routine names.";
      case "failed": return `The routine names are not shown: ${this.names.reason}.`;
      case "ready": return "Routines are named from microcode 323's labels.";
    }
  }

  /* The word under the pointer, else the keyboard's cursor: its address, routine and share; else how to name one. */
  private drawReadout(weights: Float32Array, total: number): void {
    const word = this.pointed ?? this.cursor;
    const box = this.e.cursor;
    box.hidden = word === null;
    if (word !== null) {
      const { left, top } = cellOrigin(word);
      box.style.left = `${left}%`;
      box.style.top = `${top}%`;
    }
    if (word === null) {
      this.e.readout.textContent = "Point at a word or tab to the map.";
      return;
    }
    const name = this.labels?.nameOf(word) ?? "no routine name";
    const share = total > 0 && weights[word]! > 0 ? `${this.shareText(weights[word]!, total)} of samples` : "no samples";
    const tier = this.compiled.state === "ready" ? `  ${tierText(this.compiled.words, word)}` : "";
    this.e.readout.textContent = `${octal(word)}  ${name}  ${share}${tier}`;
  }

  private drawRail(): void {
    const weights = this.weights ?? new Float32Array(CONTROL_WORDS);
    paint(this.e.railMap, binWords(weights, RAIL_WORDS_PER_CELL), null);
    const total = this.total();
    const top = hotRoutines(weights, this.labels, 1)[0];
    const text = top === undefined ? "no samples yet" : `${top.label} ${this.shareText(top.weight, total)}`;
    this.e.railCaption.textContent = text;
    this.e.railCaption.title = text;
    this.e.railMap.setAttribute("aria-label", `The control store by its share of samples; heaviest ${text}`);
  }

  /* Selects a routine (null clears): the routine of a cell, or a row of the table. */
  private select(routine: { start: number; end: number } | null): void {
    this.selected = routine === null ? null : { start: routine.start, end: routine.end };
    this.draw();
  }

  /* The routine of a word: its label's, or with no names the run of words with weight it falls in, or the word alone. */
  private routineOf(word: number): { start: number; end: number } {
    const labels = this.labels;
    if (labels !== null) return labels.routine(word);
    const hot = hotRoutines(this.weights ?? [], null, CONTROL_WORDS).find((r) => r.start <= word && word < r.end);
    return hot ?? { start: word, end: word + 1 };
  }

  /* Where the keyboard's cursor starts: the first word of the heaviest run of words with weight, else word 0. */
  private heaviestWord(): number {
    return hotRoutines(this.weights ?? [], null, 1)[0]?.start ?? 0;
  }

  private toggleAt(word: number): void {
    const routine = this.routineOf(word);
    const same = this.selected?.start === routine.start && this.selected.end === routine.end;
    this.select(same ? null : routine);
  }

  private wire(): void {
    const map = this.e.map;
    const under = (event: PointerEvent | MouseEvent) => {
      const box = map.getBoundingClientRect();
      return cellAt(event.clientX - box.left, event.clientY - box.top, box.width, box.height, MAP_SIDE);
    };
    map.addEventListener("pointermove", (event) => {
      this.pointed = under(event);
      this.drawReadout(this.weights ?? new Float32Array(CONTROL_WORDS), this.total());
    });
    map.addEventListener("pointerleave", () => {
      this.pointed = null;
      this.drawReadout(this.weights ?? new Float32Array(CONTROL_WORDS), this.total());
    });
    map.addEventListener("click", (event) => {
      const word = under(event);
      if (word === null) return;
      this.cursor = word;
      this.toggleAt(word);
    });
    map.addEventListener("focus", () => {
      this.cursor ??= this.heaviestWord();
      this.draw();
    });
    map.addEventListener("blur", () => {
      this.cursor = null;
      this.draw();
    });
    map.addEventListener("keydown", (event) => {
      if (this.cursor === null) return;
      if (event.key === "Enter" || event.key === " ") {
        event.preventDefault();
        this.toggleAt(this.cursor);
        return;
      }
      const next = cursorAfter(this.cursor, event.key);
      if (next === null) return;
      event.preventDefault();
      this.cursor = next;
      this.pointed = null;
      this.draw();
    });
  }
}

/* Paints cells into a canvas one pixel a cell; the canvas's own size is the map's side. */
function paint(canvas: HTMLCanvasElement, cells: ArrayLike<number>, range: { from: number; to: number } | null): void {
  const context = canvas.getContext("2d");
  if (context === null) return;
  const image = context.createImageData(canvas.width, canvas.height);
  heatImage(cells, image.data, range);
  context.putImageData(image, 0, 0);
}
