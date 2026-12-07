// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// The microcode's routine names (docs/inside-view.md 7.2):
// profiles/100/ucode-labels.txt, the control-store labels of microcode 323
// as the specification role generated them, served beside the page under
// LABELS_FILE as page material. The Microcode tab names a micro-PC by the
// label with the greatest address not above it. The file is untrusted
// input: it is checked whole before use, and one that fails any check is
// not used at all. Its first line names the microload it belongs to; the
// page uses it only for the machine on the release disk, whose MCR1 is
// that microload.

/* The control store's words: a label's address is below this. */
export const CONTROL_WORDS = 16_384;
/* The name the build serves the table under (make web). */
export const LABELS_FILE = "ucode-labels-323.txt";
/* The table's first line: which microload its addresses belong to. */
export const LABELS_IDENTITY = "# Control-store labels of microcode 323 (the release disk's MCR1):";
/* A sanity bound on the text, far above the table's 50 KB; it bounds the parse, not the fetch. */
export const LABELS_BYTES_MAX = 1024 * 1024;
/* A label: five octal digits, a space, then 1 to 64 characters from ! to ~. */
const LABEL = /^([0-7]{5}) ([\x21-\x7e]{1,64})$/;

export class MicroLabelsError extends Error {}

/* The routine a micro-PC falls in: its label's name, its first word and the word after its last. */
export interface Routine {
  name: string;
  start: number;
  end: number;
}

/* A word's address as the machine writes it: five octal digits. */
export const octal = (address: number): string => address.toString(8).padStart(5, "0");

export class MicroLabels {
  private readonly addresses: Uint16Array;
  private readonly names: readonly string[];

  private constructor(addresses: Uint16Array, names: readonly string[]) {
    this.addresses = addresses;
    this.names = names;
  }

  /*
   * The table in bytes, checked: ASCII text whose first line is
   * LABELS_IDENTITY; comment lines (#) and then one label a line, the
   * first at address 0, addresses strictly ascending within the control
   * store.
   */
  static parse(bytes: Uint8Array): MicroLabels {
    if (bytes.length > LABELS_BYTES_MAX) throw new MicroLabelsError(`the table is over ${LABELS_BYTES_MAX} bytes`);
    if (bytes.some((byte) => byte > 0x7e || (byte < 0x20 && byte !== 0x0a)))
      throw new MicroLabelsError("the table is not printable ASCII text");
    const lines = new TextDecoder("ascii").decode(bytes).split("\n");
    if (lines[0] !== LABELS_IDENTITY) throw new MicroLabelsError("the table is not microcode 323's");
    if (lines.at(-1) === "") lines.pop();
    const addresses: number[] = [];
    const names: string[] = [];
    lines.forEach((line, n) => {
      if (line.startsWith("#")) {
        if (addresses.length > 0) throw new MicroLabelsError(`line ${n + 1} is a comment after the labels`);
        return;
      }
      const match = LABEL.exec(line);
      if (match === null) throw new MicroLabelsError(`line ${n + 1} is not an octal address and a name`);
      const address = parseInt(match[1]!, 8);
      if (address >= CONTROL_WORDS) throw new MicroLabelsError(`line ${n + 1}'s address is beyond the control store`);
      if (addresses.length === 0 ? address !== 0 : address <= addresses.at(-1)!)
        throw new MicroLabelsError(`line ${n + 1}'s address is not above the one before`);
      addresses.push(address);
      names.push(match[2]!);
    });
    if (addresses.length === 0) throw new MicroLabelsError("the table has no labels");
    return new MicroLabels(Uint16Array.from(addresses), names);
  }

  get size(): number {
    return this.addresses.length;
  }

  /* The routine of the label with the greatest address not above pc; pc is a control-store address. */
  routine(pc: number): Routine {
    let [low, high] = [0, this.addresses.length];
    /* The first label above pc; the one before it names pc (label 0 is at address 0). */
    while (low < high) {
      const mid = (low + high) >>> 1;
      if (this.addresses[mid]! <= pc) low = mid + 1;
      else high = mid;
    }
    return this.at(low - 1);
  }

  /* Every routine, in address order. */
  routines(): Routine[] {
    return Array.from(this.addresses, (_, n) => this.at(n));
  }

  /* pc as its routine's name and the octal offset into it: "XWIPM+3", or the name alone at its first word. */
  nameOf(pc: number): string {
    const { name, start } = this.routine(pc);
    return pc === start ? name : `${name}+${(pc - start).toString(8)}`;
  }

  private at(n: number): Routine {
    return { name: this.names[n]!, start: this.addresses[n]!, end: this.addresses[n + 1] ?? CONTROL_WORDS };
  }
}
