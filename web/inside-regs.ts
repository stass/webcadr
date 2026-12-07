// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// The Inside view's Registers tab (docs/inside-view.md 7.3): two front-panel
// boards, each headed by where it was read, because a register means
// different things at the two kinds of stop. The macro machine's board is
// read at an instruction boundary; the processor's, with the micro stack, at
// a chunk's BUDGET stop, where its values are the microcode's work in
// progress. Each register is a name, a row of lamps (one per bit) and its
// value in octal as text; a value that changed since the last message is
// drawn inverse. The micro-PC's lamps are lit by duty: each lamp's
// brightness is the share of recent chunk ends in which its bit was set,
// from the message's weights. Everything is drawn as elements and text.

import type { MicroLabels } from "./micro-labels.ts";
import type { InsideBoard, InsideMessage, InsideRegister, InsideRegisters } from "./protocol.ts";

/* A reading older than this is marked with its age (docs/inside-view.md 3.3). */
export const STALE_MS = 2_000;
const UPC_BITS = 14;
const SPC_ADDRESS_MASK = 0o37777;

/* value in octal, as many digits as its width needs. */
export const octalOf = (value: number, bits: number): string => (value >>> 0).toString(8).padStart(Math.ceil(bits / 3), "0");

/* For each of the micro-PC's bits, low first, the share of the weight on control-store words with that bit set. */
export function bitDuty(weights: ArrayLike<number>, bits = UPC_BITS): number[] {
  const duty = new Array<number>(bits).fill(0);
  let total = 0;
  for (let word = 0; word < weights.length; word++) {
    const w = weights[word]!;
    if (w <= 0) continue;
    total += w;
    for (let bit = 0; bit < bits; bit++) if (word & (1 << bit)) duty[bit]! += w;
  }
  return total === 0 ? duty : duty.map((d) => d / total);
}

/* The micro stack top first: from the entry the SPC pointer names, down, wrapping. */
export const stackTopFirst = (stack: readonly number[], pointer: number): number[] =>
  stack.map((_, n) => stack[(((pointer - n) % stack.length) + stack.length) % stack.length]!);

/* "Read 3 s ago." for a reading made more than STALE_MS before the message; else "". */
export const ageText = (at: number, messageAt: number): string =>
  messageAt - at > STALE_MS ? `Read ${Math.round((messageAt - at) / 1000)} s ago.` : "";

export interface RegistersElements {
  macro: HTMLElement;
  macroAge: HTMLElement;
  processor: HTMLElement;
  processorAge: HTMLElement;
  stack: HTMLElement;
}

export class RegistersView {
  private readonly document: Document;
  private readonly elements: RegistersElements;
  private readonly labels: () => MicroLabels | null;
  private message: InsideMessage | null = null;
  /* The boards of the message before the latest, to mark what changed. */
  private before: InsideRegisters | null = null;
  private registers: InsideRegisters | null = null;

  /* labels gives the microcode's routine names for the micro stack, or null while they are not loaded. */
  constructor(document: Document, elements: RegistersElements, labels: () => MicroLabels | null) {
    this.document = document;
    this.elements = elements;
    this.labels = labels;
  }

  machine(): void {
    this.message = null;
    this.before = null;
    this.registers = null;
  }

  update(message: InsideMessage): void {
    this.message = message;
    if (message.registers === undefined) return;
    this.before = this.registers;
    this.registers = message.registers;
  }

  draw(): void {
    const { macro, processor } = this.registers ?? { macro: null, processor: null };
    const at = this.message?.at ?? 0;
    const upcDuty = this.message === null ? null : bitDuty(this.message.micro);
    this.board(this.elements.macro, this.elements.macroAge, macro, this.before?.macro ?? null, at, null);
    this.board(this.elements.processor, this.elements.processorAge, processor, this.before?.processor ?? null, at, upcDuty);
    this.drawStack(processor);
  }

  private element<K extends keyof HTMLElementTagNameMap>(tag: K, className: string, text = ""): HTMLElementTagNameMap[K] {
    const made = this.document.createElement(tag);
    made.className = className;
    made.textContent = text;
    return made;
  }

  private board(box: HTMLElement, age: HTMLElement, board: InsideBoard | null, before: InsideBoard | null, at: number,
    upcDuty: number[] | null): void {
    age.textContent = board === null ? "Not read yet: the machine has not stopped here since the view opened." : ageText(board.at, at);
    box.replaceChildren(...(board?.rows ?? []).map((row) => {
      const was = before?.rows.find((r) => r.name === row.name);
      const line = this.element("div", was !== undefined && was.value !== row.value ? "register changed" : "register");
      line.append(this.element("span", "name", row.name), this.lamps(row, row.name === "upc" ? upcDuty : null),
        this.element("span", "value", octalOf(row.value, row.bits)));
      return line;
    }));
  }

  /* One lamp per bit, high bit first, lit by the value, or by duty for the micro-PC. */
  private lamps(row: InsideRegister, duty: number[] | null): HTMLElement {
    const lamps = this.element("span", "lamps");
    lamps.setAttribute("aria-hidden", "true");
    for (let bit = row.bits - 1; bit >= 0; bit--) {
      const lamp = this.element("i", bit % 3 === 0 && bit !== 0 ? "lamp group" : "lamp");
      const lit = duty !== null ? duty[bit] ?? 0 : (row.value >>> bit) & 1;
      if (lit > 0) lamp.style.setProperty("--lit", lit.toFixed(2));
      lamps.append(lamp);
    }
    return lamps;
  }

  private drawStack(processor: InsideRegisters["processor"]): void {
    if (processor === null) return this.elements.stack.replaceChildren();
    const pointer = processor.rows.find((r) => r.name === "SPC pointer")?.value ?? 0;
    const labels = this.labels();
    this.elements.stack.replaceChildren(...stackTopFirst(processor.stack, pointer).map((entry) => {
      const item = this.element("li", "");
      item.append(this.element("span", "value", octalOf(entry, 19)),
        this.element("span", "name", labels?.nameOf(entry & SPC_ADDRESS_MASK) ?? ""));
      return item;
    }));
  }
}
