// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// The Lisp tab's listing (docs/inside-view.md 7.1): the disassembly of one
// function, as the core's disassembler printed it, each line with a bar for
// the share of the function's samples at its PCs and the line of the latest
// sample drawn inverse. The listing follows the heaviest function unless a
// click on a row of the functions table pins it; a click on the pin releases
// it, and so does a message whose name for the pinned address is not the one
// the pin was made with, since a collection can put another function there.
// The pin is the view's alone, cleared with each new machine; the page reads
// it whenever it makes the watch (web/page.ts sendWatch).

import { ageText } from "./inside-regs.ts";
import type { InsideListing } from "./protocol.ts";

/* What a listing ending short says (web/protocol.ts InsideListing.end). */
const END_NOTES: Record<string, string> = {
  "cut": "The listing is cut at what fits.",
  "not read": "The rest is not in memory.",
  "not a FEF": "Not a compiled function: there is nothing to list.",
  "truncated": "The last instruction is truncated.",
};

/* One line as the listing draws it. */
export interface ListingRow {
  pc: number;
  text: string;
  share: string;
  /* The bar's length, 0 to 1 of the heaviest line's. */
  bar: number;
  /* The latest sample's line. */
  current: boolean;
}

/* The listing's lines, each with its share of the function's whole weight, and the latest sample's line marked. */
export function listingRows(listing: InsideListing, shareText: (weight: number, total: number) => string): ListingRow[] {
  const heaviest = listing.lines.reduce((most, line) => Math.max(most, line.weight), 0);
  return listing.lines.map((line) => ({
    pc: line.pc, text: line.text, share: line.weight > 0 ? shareText(line.weight, listing.weight) : "",
    bar: heaviest > 0 ? line.weight / heaviest : 0, current: line.pc === listing.currentPc,
  }));
}

/* A pin: the address the listing is held to and the name the row had when it was clicked. */
export interface Pin {
  address: number;
  name: string | null;
}

/* A name read whole: a list name with an element it could not read ("...") may differ from the same function's whole name. */
const whole = (name: string | null): name is string => name !== null && !name.includes("...");

/* Whether `listing` says the pinned address now holds another function: both names read whole and different. */
export const pinMoved = (pin: Pin, listing: InsideListing | undefined): boolean =>
  listing !== undefined && listing.address === pin.address && whole(pin.name) && whole(listing.name) && listing.name !== pin.name;

export interface ListingElements {
  title: HTMLElement;
  pin: HTMLButtonElement;
  note: HTMLElement;
  rows: HTMLElement;
  /* The functions table's body, whose rows carry their function's address and name. */
  functions: HTMLElement;
}

export class ListingView {
  private readonly document: Document;
  private readonly elements: ListingElements;
  private readonly changed: () => void;
  private readonly shareText: (weight: number, total: number) => string;
  private pin: Pin | null = null;
  private released: string | null = null;

  constructor(document: Document, elements: ListingElements, shareText: (weight: number, total: number) => string,
    changed: () => void) {
    this.document = document;
    this.elements = elements;
    this.shareText = shareText;
    this.changed = changed;
    elements.functions.addEventListener("click", (event) => {
      const row = (event.target as Element).closest<HTMLElement>("tr[data-address]");
      if (row !== null) this.pinTo({ address: Number(row.dataset.address), name: row.dataset.name ?? null });
    });
    elements.functions.addEventListener("keydown", (event) => {
      const row = (event.target as Element).closest<HTMLElement>("tr[data-address]");
      if (row === null || (event.key !== "Enter" && event.key !== " ")) return;
      event.preventDefault();
      this.pinTo({ address: Number(row.dataset.address), name: row.dataset.name ?? null });
    });
    elements.pin.addEventListener("click", () => this.release(null));
  }

  /* The pinned address, null when the listing follows the heaviest function. */
  get pinned(): number | null {
    return this.pin?.address ?? null;
  }

  /* A new machine: the pin goes. */
  machine(): void {
    this.pin = null;
    this.released = null;
  }

  /*
   * Draws the message's listing, after releasing a pin whose address now
   * holds another function; `messageAt` is the message's time, for the age of
   * a reading that is not new.
   */
  draw(listing: InsideListing | undefined, messageAt: number): void {
    if (this.pin !== null && pinMoved(this.pin, listing))
      this.release(`The pinned function was replaced at its address by ${listing!.name}; the pin is released.`);
    const { title, pin, note, rows } = this.elements;
    title.textContent = listing === undefined ? "Listing" :
      `Listing of ${listing.name ?? `#<function ${listing.address.toString(8)}>`}`;
    pin.hidden = this.pin === null;
    note.textContent = [this.released, listing === undefined ? "No function to list yet." : END_NOTES[listing.end ?? ""],
      listing === undefined ? "" : ageText(listing.readAt, messageAt)].filter((text) => text != null && text !== "").join(" ");
    rows.replaceChildren(...(listing === undefined ? [] : listingRows(listing, this.shareText)).map((row) => this.row(row)));
  }

  private row(row: ListingRow): HTMLElement {
    const tr = this.document.createElement("tr");
    if (row.current) {
      tr.className = "at";
      tr.setAttribute("aria-current", "true");
    }
    const share = this.document.createElement("td");
    share.className = "share";
    share.textContent = row.share;
    const bar = this.document.createElement("td");
    bar.className = "bar";
    const fill = this.document.createElement("span");
    fill.style.width = `${(row.bar * 100).toFixed(1)}%`;
    bar.append(fill);
    const text = this.document.createElement("td");
    text.className = "line";
    text.textContent = row.text;
    tr.append(share, bar, text);
    return tr;
  }

  private pinTo(pin: Pin): void {
    this.pin = pin;
    this.released = null;
    this.changed();
  }

  private release(why: string | null): void {
    this.pin = null;
    this.released = why;
    this.changed();
  }
}
