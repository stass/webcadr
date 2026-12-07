// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// The Inside view's Memory tab (docs/inside-view.md 7.4) and the rail's
// collector lamp (6): the collector's state line, with, while the collector
// is off, the form (si:gc-on) and a Type it button that types it through
// the page; the scavenger's progress while a collection is in progress; the
// page map, a cell a physical frame coloured by its swap status with a mark
// on a dirty frame, and a legend of the states' counts as text; the region
// map, each region that is not a free slot a bar as long as the region (with
// a floor), filled to its free pointer, a tick at the scavenger's offset,
// coloured by space type and grouped under its area's name where it was
// read; a table of the space types; the counter block as text. The graphs
// are drawn by web/inside-view.ts on the shared timeline. Nothing here
// types on its own: only the button's click calls onType.

import { FRAME_DIRTY, FRAME_LISTED } from "./inside-record.ts";
import { ageText } from "./inside-regs.ts";
import type { InsideCollector, InsideMessage, InsideRegion } from "./protocol.ts";

/* The form Type it types: the user's own way to turn the collector on (the note, 4a). */
export const GC_ON_FORM = "(si:gc-on)";

/* The state line, as on the rail; null while the state is unknown, when the rail's lamp is absent. */
export function collectorText(collector: InsideCollector): string | null {
  switch (collector.state) {
    case "unknown": return null;
    case "off": return "GC off";
    case "idle": return "GC idle";
    case "scavenging": return collector.progress === null ? "GC scavenging" : `GC scavenging ${Math.floor(collector.progress * 100)}%`;
  }
}

/* The space types the map colours, in the legend's order; any other is drawn as "other". */
export const SPACE_CLASSES: readonly string[] = Object.freeze(["new", "old", "copy", "static", "fixed", "extra PDL"]);
export const spaceClass = (space: string): string =>
  space.startsWith("new") ? "new" : SPACE_CLASSES.includes(space) ? space.replace(" ", "-").toLowerCase() : "other";

/* The words used and free in each space type, and its regions, in the legend's order then the others'. */
export function spaceTotals(regions: readonly InsideRegion[]): { space: string; regions: number; used: number; free: number }[] {
  const totals = new Map<string, { space: string; regions: number; used: number; free: number }>();
  for (const r of regions) {
    const total = totals.get(r.space) ?? totals.set(r.space, { space: r.space, regions: 0, used: 0, free: 0 }).get(r.space)!;
    total.regions += 1;
    total.used += Math.min(r.free, r.length);
    total.free += Math.max(r.length - r.free, 0);
  }
  const order = (space: string) => { const at = SPACE_CLASSES.indexOf(space); return at < 0 ? SPACE_CLASSES.length : at; };
  return [...totals.values()].sort((a, b) => order(a.space) - order(b.space) || a.space.localeCompare(b.space));
}

/* A bar's width as a share of the map's widest region, with a floor so the smallest is visible. */
export const barShare = (length: number, longest: number): number => Math.max(length / Math.max(longest, 1), 0.04);

/* An area's heading: its name, or its number (octal) when no name is known. */
export const areaTitle = (r: InsideRegion): string | null =>
  r.area === null ? null : r.areaName ?? `area ${r.area.toString(8)}`;

/*
 * The regions, already in address order, in groups by area number under
 * the area's heading, each group where its first region falls; a region
 * whose area was not read stands alone, with the title null.
 */
export function regionGroups(regions: readonly InsideRegion[]): { title: string | null; regions: InsideRegion[] }[] {
  const groups: { title: string | null; regions: InsideRegion[] }[] = [];
  const byArea = new Map<number, InsideRegion[]>();
  for (const r of regions) {
    const group = r.area === null ? undefined : byArea.get(r.area);
    if (group !== undefined) group.push(r);
    else {
      groups.push({ title: areaTitle(r), regions: [r] });
      if (r.area !== null) byArea.set(r.area, groups.at(-1)!.regions);
    }
  }
  return groups;
}

/*
 * A frame's state on the page map, from its Frames row (web/inside-record.ts):
 * the swap status the note names (section 4), free for a dummy entry's
 * frame, "no entry" for a frame no entry names, "other" for a status the
 * note does not name. The legend's order, with each state's colour.
 */
export const FRAME_STATES: readonly { state: string; colour: string }[] = Object.freeze([
  { state: "normal", colour: "#3b6f9a" }, { state: "flushable", colour: "#a7c4dc" }, { state: "prepaged", colour: "#6f9a4a" },
  { state: "age trap", colour: "#e7a92b" }, { state: "wired", colour: "#8a5a9a" }, { state: "free", colour: "#cdc5ae" },
  { state: "other", colour: "#9b978c" }, { state: "no entry", colour: "#f4f1e8" },
]);
const SWAP_STATUSES = ["other", "normal", "flushable", "prepaged", "age trap", "wired", "other", "other"];
const FREE_PAGE = 0o177777;
const DIRTY_MARK = [0x14, 0x14, 0x14];

export function frameState(row: number): string {
  if (!(row & FRAME_LISTED)) return "no entry";
  return row >>> 8 === FREE_PAGE ? "free" : SWAP_STATUSES[row & 7]!;
}

/* What hover says of frame `n`; in a cut reading (`cut`) a frame with no entry may have one the core did not read. */
export function frameText(n: number, row: number, cut = false): string {
  const state = frameState(row);
  if (state === "no entry" && cut) return `frame ${n.toString(8)}: no entry read (the reading was cut)`;
  if (state === "no entry" || state === "free") return `frame ${n.toString(8)}: ${state}`;
  return `frame ${n.toString(8)}: ${state}, age ${(row >>> 3) & 3}, virtual page ${(row >>> 8).toString(8)}` +
    `${row & FRAME_DIRTY ? ", dirty" : ""}`;
}

/* The frames in each state, in the legend's order, and the dirty ones. */
export function frameCounts(rows: ArrayLike<number>): { counts: { state: string; frames: number }[]; dirty: number } {
  const tally = new Map(FRAME_STATES.map(({ state }) => [state, 0]));
  let dirty = 0;
  for (let n = 0; n < rows.length; n++) {
    const state = frameState(rows[n]!);
    tally.set(state, tally.get(state)! + 1);
    if (rows[n]! & FRAME_DIRTY) dirty++;
  }
  return { counts: FRAME_STATES.map(({ state }) => ({ state, frames: tally.get(state)! })), dirty };
}

/* The page map's columns; each cell is 2 by 2 pixels of the canvas, its lower right one the dirty mark. */
export const PAGE_MAP_COLUMNS = 128;
const rgb = (colour: string): number[] => [1, 3, 5].map((at) => Number.parseInt(colour.slice(at, at + 2), 16));
const STATE_RGB = new Map(FRAME_STATES.map(({ state, colour }) => [state, rgb(colour)]));

export interface MemoryElements {
  state: HTMLElement;
  lamp: HTMLElement;
  offer: HTMLElement;
  typeIt: Pick<HTMLButtonElement, "onclick">;
  progress: HTMLElement;
  progressBar: HTMLElement;
  progressText: HTMLElement;
  regions: HTMLElement;
  spaces: HTMLElement;
  counters: HTMLElement;
  pageMap: HTMLCanvasElement;
  pageLegend: HTMLElement;
  railLine: HTMLElement;
  railText: HTMLElement;
}

export class MemoryView {
  private readonly document: Document;
  private readonly elements: MemoryElements;
  private message: InsideMessage | null = null;
  private regions: InsideRegion[] = [];
  private frames: { rows: Uint32Array; at: number; cut: boolean } | null = null;
  /* The worker's clock at the reading the page map last drew, so a reading posted again is not drawn again. */
  private drawnAt: number | null = null;

  /* onType types GC_ON_FORM; it is called only from the Type it button's click. */
  constructor(document: Document, elements: MemoryElements, onType: () => void) {
    this.document = document;
    this.elements = elements;
    elements.typeIt.onclick = () => onType();
    elements.pageMap.addEventListener("mousemove", (event) => {
      const canvas = elements.pageMap;
      const box = canvas.getBoundingClientRect();
      const column = Math.floor(((event.clientX - box.left) / Math.max(box.width, 1)) * PAGE_MAP_COLUMNS);
      const line = Math.floor(((event.clientY - box.top) / Math.max(box.height, 1)) * (canvas.height / 2));
      const n = line * PAGE_MAP_COLUMNS + column;
      const rows = this.frames?.rows ?? null;
      canvas.title = rows !== null && column >= 0 && column < PAGE_MAP_COLUMNS && n >= 0 && n < rows.length
        ? frameText(n, rows[n]!, this.frames!.cut) : "";
    });
  }

  machine(): void {
    this.message = null;
    this.regions = [];
    this.frames = null;
    this.drawnAt = null;
    this.drawFrames(null);
  }

  update(message: InsideMessage): void {
    this.message = message;
    if (message.regions !== undefined) this.regions = [...message.regions].sort((a, b) => a.origin - b.origin);
    if (message.frames !== undefined && message.framesAt !== undefined)
      this.frames = { rows: message.frames, at: message.framesAt, cut: message.framesCut === true };
  }

  /* The rail's lamp: absent while the state is unknown, lit while scavenging. */
  drawRail(): void {
    const collector = this.message?.collector ?? null;
    const text = collector === null ? null : collectorText(collector);
    this.elements.railLine.hidden = text === null;
    this.elements.railLine.classList.toggle("on", collector?.state === "scavenging");
    this.elements.railText.textContent = text ?? "";
  }

  drawTab(): void {
    const collector = this.message?.collector ?? null;
    const text = collector === null ? null : collectorText(collector);
    const age = collector?.at == null || this.message === null ? "" : ageText(collector.at, this.message.at);
    this.elements.state.textContent = `${text ?? "GC state not read yet"}${age === "" ? "" : ` (${age.replace(/\.$/, "")})`}`;
    this.elements.lamp.classList.toggle("on", collector?.state === "scavenging");
    this.elements.offer.hidden = collector?.state !== "off";
    const progress = collector?.progress ?? null;
    this.elements.progress.hidden = progress === null;
    if (progress !== null) {
      this.elements.progressBar.style.width = `${(progress * 100).toFixed(1)}%`;
      this.elements.progressText.textContent = `${Math.floor(progress * 100)}% scavenged`;
    }
    this.drawPageMap();
    this.drawRegions();
    this.drawSpaces();
    this.drawCounters();
  }

  /*
   * The page map, a cell a frame in address order, and its legend of
   * states with their counts, whether the reading was cut (its "no entry"
   * frames then include any the core did not read) and its age as text.
   */
  private drawPageMap(): void {
    const rows = this.frames?.rows ?? null;
    const at = this.frames?.at ?? null;
    const age = at === null || this.message === null ? "" : ageText(at, this.message.at);
    if (at !== this.drawnAt) this.drawFrames(rows);
    this.drawnAt = at;
    const { counts, dirty } = rows === null ? { counts: [], dirty: 0 } : frameCounts(rows);
    this.elements.pageLegend.replaceChildren(...counts.filter((c) => c.frames > 0).map(({ state, frames }) => {
      const item = this.element("li", "");
      const swatch = this.element("i", "swatch");
      swatch.style.background = FRAME_STATES.find((s) => s.state === state)!.colour;
      item.append(swatch, `${state} ${frames.toLocaleString("en-US")}`);
      return item;
    }), ...(rows === null ? [] : [this.element("li", "", `dirty ${dirty.toLocaleString("en-US")}`)]),
    ...(this.frames?.cut ? [this.element("li", "age", "Reading cut: some frames were not read.")] : []),
    ...(age === "" ? [] : [this.element("li", "age", age)]));
  }

  /* The page map's image: 2 by 2 pixels a frame, the lower right one dark on a dirty frame. */
  private drawFrames(rows: Uint32Array | null): void {
    const canvas = this.elements.pageMap;
    const lines = rows === null ? 0 : Math.ceil(rows.length / PAGE_MAP_COLUMNS);
    canvas.width = rows === null ? 0 : 2 * PAGE_MAP_COLUMNS;
    canvas.height = 2 * lines;
    const context = rows === null || lines === 0 ? null : canvas.getContext("2d");
    if (rows !== null && context !== null) {
      const image = context.createImageData(canvas.width, canvas.height);
      for (let n = 0; n < rows.length; n++) {
        const colour = STATE_RGB.get(frameState(rows[n]!))!;
        const [x, y] = [2 * (n % PAGE_MAP_COLUMNS), 2 * Math.floor(n / PAGE_MAP_COLUMNS)];
        for (const [dx, dy] of [[0, 0], [1, 0], [0, 1], [1, 1]] as const) {
          const at = 4 * ((y + dy) * canvas.width + x + dx);
          image.data.set(dx === 1 && dy === 1 && rows[n]! & FRAME_DIRTY ? DIRTY_MARK : colour, at);
          image.data[at + 3] = 255;
        }
      }
      context.putImageData(image, 0, 0);
    }
  }

  private element<K extends keyof HTMLElementTagNameMap>(tag: K, className: string, text = ""): HTMLElementTagNameMap[K] {
    const made = this.document.createElement(tag);
    if (className !== "") made.className = className;
    made.textContent = text;
    return made;
  }

  /* The regions grouped by area, after the age of the Areas reading that grouped them when it is stale. */
  private drawRegions(): void {
    const longest = this.regions.reduce((most, r) => Math.max(most, r.length), 0);
    const areasAt = this.message?.areasAt;
    const age = areasAt === undefined || this.message === null ? "" : ageText(areasAt, this.message.at);
    this.elements.regions.replaceChildren(
      ...(age === "" ? [] : [this.element("div", "area-age", `Areas ${age.charAt(0).toLowerCase()}${age.slice(1)}`)]),
      ...regionGroups(this.regions).flatMap(({ title, regions }) => [
        ...(title === null ? [] : [this.element("div", "area-name", title)]),
        ...regions.map((r) => this.regionRow(r, longest)),
      ]));
  }

  /* A region's bar: as long as the region (with a floor), filled to its free pointer, a tick at the scavenger's offset. */
  private regionRow(r: InsideRegion, longest: number): HTMLElement {
    const row = this.element("div", `region ${spaceClass(r.space)}`);
    const label = `region ${r.number}`;
    row.title = `${areaTitle(r) ?? "area not read"}, ${label}: ${r.space}, origin ${r.origin.toString(8)}, ` +
      `length ${r.length.toString(8)}, free pointer ${r.free.toString(8)}`;
    const bar = this.element("span", "bar");
    bar.style.width = `${(barShare(r.length, longest) * 100).toFixed(1)}%`;
    const fill = this.element("span", "fill");
    fill.style.width = `${(Math.min(r.free / Math.max(r.length, 1), 1) * 100).toFixed(1)}%`;
    bar.append(fill);
    if (r.scavenged > 0) {
      const tick = this.element("span", "tick");
      tick.style.left = `${(Math.min(r.scavenged / Math.max(r.length, 1), 1) * 100).toFixed(1)}%`;
      bar.append(tick);
    }
    row.append(this.element("span", "name", label), bar, this.element("span", "space", r.space));
    return row;
  }

  private drawSpaces(): void {
    this.elements.spaces.replaceChildren(...spaceTotals(this.regions).map((t) => {
      const tr = this.element("tr", "");
      const key = this.element("td", "");
      key.append(this.element("i", `swatch ${spaceClass(t.space)}`), t.space);
      tr.append(key, this.element("td", "number", String(t.regions)),
        this.element("td", "number", t.used.toLocaleString("en-US")), this.element("td", "number", t.free.toLocaleString("en-US")));
      return tr;
    }));
  }

  private drawCounters(): void {
    const counts = this.message?.counts ?? [];
    this.elements.counters.replaceChildren(...counts.map((c) => {
      const tr = this.element("tr", "");
      tr.append(this.element("td", "", c.name), this.element("td", "number", c.value.toLocaleString("en-US")));
      return tr;
    }));
  }
}
