// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// The Inside view's Memory tab (docs/inside-view.md 7.4) and the rail's
// collector lamp (6): the collector's state line, with, while the collector
// is off, the form (si:gc-on) and a Type it button that types it through
// the page; the scavenger's progress while a collection is in progress; the
// region map, each region that is not a free slot a bar as long as the
// region (with a floor), filled to its free pointer, a tick at the
// scavenger's offset, coloured by space type and labelled by its area's
// name or else its number; a table of the space types; the counter block as
// text. The graphs are drawn by web/inside-view.ts on the shared timeline.
// Nothing here types on its own: only the button's click calls onType.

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
  railLine: HTMLElement;
  railText: HTMLElement;
}

export class MemoryView {
  private readonly document: Document;
  private readonly elements: MemoryElements;
  private message: InsideMessage | null = null;
  private regions: InsideRegion[] = [];

  /* onType types GC_ON_FORM; it is called only from the Type it button's click. */
  constructor(document: Document, elements: MemoryElements, onType: () => void) {
    this.document = document;
    this.elements = elements;
    elements.typeIt.onclick = () => onType();
  }

  machine(): void {
    this.message = null;
    this.regions = [];
  }

  update(message: InsideMessage): void {
    this.message = message;
    if (message.regions !== undefined) this.regions = [...message.regions].sort((a, b) => a.origin - b.origin);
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
    this.drawRegions();
    this.drawSpaces();
    this.drawCounters();
  }

  private element<K extends keyof HTMLElementTagNameMap>(tag: K, className: string, text = ""): HTMLElementTagNameMap[K] {
    const made = this.document.createElement(tag);
    if (className !== "") made.className = className;
    made.textContent = text;
    return made;
  }

  private drawRegions(): void {
    const longest = this.regions.reduce((most, r) => Math.max(most, r.length), 0);
    this.elements.regions.replaceChildren(...this.regions.map((r) => {
      const row = this.element("div", `region ${spaceClass(r.space)}`);
      const label = r.area ?? `region ${r.number}`;
      row.title = `${label}: ${r.space}, origin ${r.origin.toString(8)}, length ${r.length.toString(8)}, ` +
        `free pointer ${r.free.toString(8)}`;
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
    }));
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
