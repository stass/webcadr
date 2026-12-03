# Writers of the wired size and the page hash table's place and size

design.md references in this note are to design.md at 52fa4de.

Facts only; no source text. Paths are in the pinned release
(`profiles/100/sources.lock`); `uc-cold-disk` is
`sys/ucadr/uc-cold-disk.lisp`.

## Question

The memory funnel is told the page hash table's place and the wired size
(`include/lm/mem.h` `lm_mem_set_page_table`, design.md 4.3). Does System
100 change either after boot: `%SYS-COM-WIRED-SIZE`,
`%SYS-COM-PAGE-TABLE-PNTR`, `%SYS-COM-PAGE-TABLE-SIZE`, or the A-memory
variables the microcode keeps them in (`A-V-PAGE-TABLE-AREA`,
`A-PHT-INDEX-LIMIT`, `A-PHT-INDEX-MASK`)?

## Method

References to those names in `sys/` (Lisp and microcode) were listed and
each classified as a read or a write, with the code path it lies on. The
indirect paths were checked too: Lisp stores through the A-memory window
(`A-MEMORY-VIRTUAL-ADDRESS` plus an offset) occur only in `WRITE-METER`
(`sys/sys/qmisc.lisp:1982-1994`, the meter block) and
`sys/window/mouse.lisp:449-450`, neither near these variables; every
store through `SYSTEM-COMMUNICATION-AREA` names its index, and none names
these.

## Writers

All writers are microcode in the boot, `%DISK-RESTORE` and `%DISK-SAVE`
sequences. No Lisp code in `sys/` writes any of these words.

| Writer | Where | What it writes | When |
|---|---|---|---|
| `DISK-RESTORE-1` | `uc-cold-disk:303-306` | `%SYS-COM-WIRED-SIZE` := 64K words (200000 octal), in physical memory | cold boot (`COLD-BOOT`, line 294) and `%DISK-RESTORE` (line 300), before the band is read; the band's first three pages, which hold the system communication area, then overwrite it with the band's own value (lines 332-336) |
| `DISK-RESTORE-REGIONWISE-SUBR` | `uc-cold-disk:383` | the area origins, including `A-V-PAGE-TABLE-AREA`, from the band being restored (`GET-AREA-ORIGINS`) | `%DISK-RESTORE` of a compressed or incremental band, before `COLD-SWAP-IN` |
| `COLD-SWAP-IN` | `uc-cold-disk:567-607` | `A-V-PAGE-TABLE-AREA` and the other area origins (through `GET-AREA-ORIGINS`, `sys/ucadr/uc-storage-allocation.lisp:858-877`); the table size, 4 words per page of main memory rounded up to a page and capped by the space below physical-page data, into `A-PHT-INDEX-LIMIT` and `%SYS-COM-PAGE-TABLE-SIZE`; `A-PHT-INDEX-MASK` (`SET-PHT-INDEX-MASK`, line 764); the whole table zeroed | end of cold boot, `%DISK-RESTORE`, and `%DISK-SAVE` (line 176, after the save) |
| `BEG0000` | `uc-cold-disk:644-695`, `WARM-READ-LABEL` 867-876 | the area origins again (line 689); and, through `WARM-READ-LABEL` when the disk offset is not yet known (a warm boot, line 695), `A-PHT-INDEX-LIMIT` and `A-PHT-INDEX-MASK` from `%SYS-COM-PAGE-TABLE-SIZE` | every start of the world, cold or warm; the values are those already in memory |

`%SYS-COM-WIRED-SIZE` is otherwise only read: by `INITIAL-MAP`
(`uc-cold-disk:27-29`), `SWAP-OUT-ALL-PAGES` (line 272) and
`COLD-SWAP-IN` (line 571) in the microcode; by `SET-MEMORY-SIZE`
(`sys/sys/qmisc.lisp:27`) in Lisp. `%SYS-COM-PAGE-TABLE-SIZE` is read by
`sys/sys2/gc.lisp:904` and `sys/sys2/describe.lisp:634,652`. `%SYS-COM-PAGE-TABLE-PNTR` is
written only when the cold load is built and no code in the world reads
it: the microcode takes the table's place from the region-origin table,
which `%SYS-COM-AREA-ORIGIN-PNTR` locates (`GET-AREA-ORIGINS`). The
writes in `sys/cold/coldut.lisp:1052-1067` and
`sys/ucadr/obsolete-cold-load-maker.lisp` build the cold load and do not
run in the world; the reads in `sys/cc/` belong to the CADR debugger, which
runs on another machine.

## When the values change

- **Wired size:** set by the band; it does not change while a world runs.
  `%DISK-RESTORE` replaces it with the restored band's value.
- **Table place:** the origin of `PAGE-TABLE-AREA`, a fixed area, read
  from the region-origin table in memory (the band's, after a restore);
  it does not change while a world runs.
- **Table size:** recomputed by `COLD-SWAP-IN` from the memory size in
  use. `DISK-SAVE` (`sys/sys/qmisc.lisp:1786`, the `%DISK-SAVE` call at
  1891-1894) passes the current `%SYS-COM-MEMORY-SIZE`, which
  `SET-MEMORY-SIZE` (`sys/sys/qmisc.lisp:20-49`) changes, so a save after
  `SET-MEMORY-SIZE` restarts the world with a table sized for the new
  memory size. `SET-MEMORY-SIZE` itself changes only the table's entries
  (through `%CREATE-PHYSICAL-PAGE` and `%DELETE-PHYSICAL-PAGE`), not its
  place or size.

## Consequence for the runtime

The guest never stores these words while it runs, so the funnel needs no
store hook for them. The runtime's own sequences that replace the
microcode's boot, `%DISK-RESTORE` and `%DISK-SAVE` reinitialize the
table and declare its place and the wired size again, as design.md 4.3
states. The funnel's declared values, not the guest-visible words, are
authoritative: a guest store to the system communication area changes
guest data only. On the CADR a store through the A-memory window into
`A-PHT-INDEX-LIMIT` would change paging; in the runtime it does not, a
deliberate difference no System 100 code exercises. A warm boot reloads
the table size from the guest-visible `%SYS-COM-PAGE-TABLE-SIZE`; the
runtime refuses a warm boot (docs/reference.md), and one built the
microcode's way would have to validate that word as untrusted input.
