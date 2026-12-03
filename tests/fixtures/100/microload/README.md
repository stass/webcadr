# Microload fixtures

The boot PROM and the control-store and dispatch-memory contents of the
release disk's `MCR1` microload (microcode 323). Every test above the unit
level starts the machine from these (docs/microcode-engine.md decision
O2), and `tools/ucode-census` reads them for the H12 census.

## Licence

These files are **data from the System 100.0 release, not project code**,
and are distributed under the **GNU Affero General Public License,
version 3 or later** (AGPL-3.0-or-later), the licence of the release. The
licence text is [../../COPYING.AGPL-3.0](../../COPYING.AGPL-3.0). The
corresponding source is the release's `sys-100-0.tar.gz`: the PROM is
assembled from `sys/ucadr/promh.text` and the microload from the
`sys/ucadr` sources, as published at the URLs the `sys-100-0.tar.gz` and
`disk-sys-100-0.img.gz` entries of
[profiles/100/sources.lock](../../../../profiles/100/sources.lock) record.
The MIT licence of the rest of the repository does not cover `promh.mcr`,
`mcr1.imem`, `mcr1.dmem` or `mcr1.sections`; this README is the project's
own (MIT). Nothing here is linked into or shipped with the runtime.

## Files

| File | Contents |
|---|---|
| `promh.mcr` | The boot PROM image, the release's `sys/ubin/promh.mcr` byte for byte (20,480 bytes, microload format) |
| `mcr1.imem` | The 16,384 control-store words `MCR1` loads, in address order, each a little-endian 64-bit value holding the 48-bit word; a location `MCR1` does not load is 0 (131,072 bytes) |
| `mcr1.dmem` | The 2,048 dispatch-memory words `MCR1` loads, each a little-endian 32-bit value holding the 18-bit entry with its parity bit 17 as loaded (8,192 bytes) |
| `mcr1.sections` | `MCR1`'s sections in load order, one line each: `imem`, `dmem` or `amem` with its first address and count, or `main` with its block count, first block and physical address |

The microload format is described in `tools/lib/lm/microload.rb` and
profiles/100/evidence/H12.md. `MCR1` loads control-store addresses 0 to
12,448 and all of dispatch memory; the main-memory and A-memory sections
are not kept.

## Provenance

`tools/extract-microload` builds the files from the pinned
`sys-100-0.tar.gz` (the PROM member) and `disk-sys-100-0.img.gz` (partition
`MCR1`, found through the disk label) and records each in the `fixtures`
list of `profiles/100/sources.lock`: the artifact, what was read from it
and that input's SHA-256, and the file's own SHA-256 and size.
`make check-microload-fixtures LM_SOURCES=DIR` rebuilds them from the
artifacts in `DIR` (as `tools/fetch` leaves them) and fails unless the
files and the lock entries are byte-identical; `tests/tools/test_microload.rb`
checks the committed files against the lock without the artifacts.
