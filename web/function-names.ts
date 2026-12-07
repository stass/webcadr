// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>

// The function-name table (docs/inside-view.md 3.4): the function names of
// the release band's FEFs by address, as the Inside view's reading gives
// them with the name resident, and the band's area names by area number,
// made at build time by tools/gen-function-names. The worker fetches it the
// first time the view is watched on the release disk and names from it a
// function or an area whose name the reading finds paged out. The table is
// untrusted input: it is checked whole before use, and one that fails any
// check is not used at all.

export const FORMAT = "webcadr-function-names-2";
/* Far above the release band's FEFs (about 18 000); a bound on the work a malformed table can cause. */
export const ENTRIES_MAX = 65_536;
/* A sanity bound on the text, far above the release table's 690 KB; it bounds the parse, not the fetch. */
export const BYTES_MAX = 16 * 1024 * 1024;
/* Area numbers run 0 to SIZE-OF-AREA-ARRAYS 0377 (profiles/100/evidence/machine-observe.md 4a). */
export const AREAS = 256;
/* A virtual address is the 25-bit pointer field of a word. */
const ADDRESS_LIMIT = 2 ** 25;
/* One to 64 characters from space to tilde: the reading's name field (include/lm/observe.h). */
const NAME = /^[\x20-\x7e]{1,64}$/;

export class FunctionNamesError extends Error {}

export class FunctionNames {
  private readonly addresses: Uint32Array;
  private readonly names: readonly string[];
  private readonly areas: ReadonlyMap<number, string>;

  private constructor(addresses: Uint32Array, names: readonly string[], areas: ReadonlyMap<number, string>) {
    this.addresses = addresses;
    this.names = names;
    this.areas = areas;
  }

  /*
   * The table in bytes, checked: its format, the world it was made for
   * (the SHA-256 of the release disk's file, as the manifest pins it),
   * addresses ascending and within 25 bits, one printable name each,
   * and [area number, printable name] pairs, numbers ascending from 0 to
   * 255 (so at most 256 pairs).
   */
  static parse(bytes: Uint8Array, world: string): FunctionNames {
    if (bytes.length > BYTES_MAX) throw new FunctionNamesError(`the table is over ${BYTES_MAX} bytes`);
    let table: unknown;
    try {
      table = JSON.parse(new TextDecoder("utf-8", { fatal: true }).decode(bytes));
    } catch (error) {
      throw new FunctionNamesError(`the table is not JSON: ${error instanceof Error ? error.message : String(error)}`);
    }
    if (typeof table !== "object" || table === null) throw new FunctionNamesError("the table is not an object");
    const { format, world: madeFor, addresses, names, areas } = table as Record<string, unknown>;
    if (format !== FORMAT) throw new FunctionNamesError(`the table's format is not ${FORMAT}`);
    if (madeFor !== world) throw new FunctionNamesError("the table was made for another disk");
    if (!Array.isArray(addresses) || !Array.isArray(names) || addresses.length !== names.length)
      throw new FunctionNamesError("the table's addresses and names do not pair");
    if (addresses.length > ENTRIES_MAX) throw new FunctionNamesError(`the table has more than ${ENTRIES_MAX} entries`);
    addresses.forEach((address: unknown, n) => {
      if (!Number.isInteger(address) || (address as number) < 0 || (address as number) >= ADDRESS_LIMIT)
        throw new FunctionNamesError(`the table's address ${n} is not a 25-bit address`);
      if (n > 0 && (address as number) <= addresses[n - 1])
        throw new FunctionNamesError(`the table's address ${n} is not above the one before`);
    });
    names.forEach((name: unknown, n) => {
      if (typeof name !== "string" || !NAME.test(name))
        throw new FunctionNamesError(`the table's name ${n} is not 1 to 64 printable characters`);
    });
    if (!Array.isArray(areas)) throw new FunctionNamesError("the table has no areas list");
    areas.forEach((pair: unknown, n) => {
      if (!Array.isArray(pair) || pair.length !== 2) throw new FunctionNamesError(`the table's area ${n} is not a pair`);
      const [area, name] = pair as unknown[];
      if (!Number.isInteger(area) || (area as number) < 0 || (area as number) >= AREAS)
        throw new FunctionNamesError(`the table's area ${n} has no area number`);
      if (n > 0 && (area as number) <= areas[n - 1][0])
        throw new FunctionNamesError(`the table's area ${n} is not above the one before`);
      if (typeof name !== "string" || !NAME.test(name))
        throw new FunctionNamesError(`the table's area ${n} name is not 1 to 64 printable characters`);
    });
    return new FunctionNames(
      Uint32Array.from(addresses as number[]),
      names as string[],
      new Map((areas as [number, string][]).map(([area, name]) => [area, name])),
    );
  }

  get size(): number {
    return this.addresses.length;
  }

  /* The name of the FEF at address, or null when the table has none. */
  find(address: number): string | null {
    let [low, high] = [0, this.addresses.length];
    while (low < high) {
      const mid = (low + high) >>> 1;
      if (this.addresses[mid]! < address) low = mid + 1;
      else high = mid;
    }
    return this.addresses[low] === address ? this.names[low]! : null;
  }

  /* The name of area n, or null when the table names no such area. */
  area(n: number): string | null {
    return this.areas.get(n) ?? null;
  }
}
