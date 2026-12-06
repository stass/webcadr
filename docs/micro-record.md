# Micro record

The micro record is the processor's state after each microinstruction
step of a window, one line per step. It is what lockstep compares below a
macroinstruction boundary ([engine](microcode-engine.md) 7.3): compared
over their `S`, `D` and `E` lines (headers and comments differ by
producer), the first line on which two records differ is the first step,
or the first K steps, where the two machines part. The reference's adapter writes it (`docs/reference.md`, Micro
record); `lm dev micro-record` writes T0's in the same format,
`lm dev micro-compare` compares two, and `tools/lib/lm/micro_record.rb`
reads it.

## 1. Steps

A step is one cycle of the processor as [engine](microcode-engine.md) 3.2
defines it: an inhibited step is a step, and so is a step of the PROM.
Steps are numbered from 0, the first step after power-on, and the number
never resets: a guest reset or the PROM's exit does not restart it. The
same number is the `step` field of version 3 trace lines
(`docs/reference.md`, Trace file).

## 2. Format, version 1

Text, one line per record, LF line ends, ASCII. The first line is
`# usim micro record 1` (`# lm micro record 1` from `lm dev micro-record`); further
lines starting with `#` are comments and carry nothing compared. Then one
of the following per line, fields separated by single spaces:

```
S step upc next unpc flags word dest out q vma md lc pdlp pdli spcp spc ic
D step digest
E step
```

`step` is decimal without leading zeros; every other `S` field is octal
without leading zeros; `digest` is 16 lower-case hex digits.

A window is the steps from `start` to `start + steps - 1`. Without a
digest interval, the record holds an `S` line for each step of the window
in order, the step numbers consecutive. With a digest interval K it holds
no `S` line; instead a `D` line follows every K steps of the window and
the window's last step, its `step` the last step it covers; when the run
ends inside the window a `D` line also follows the last step it ran. There
is at most one `D` line per step. When the
window is complete the record ends with `E step`, `step` being the first
step after it; an open window (no length given) that has started is
complete when the run ends. A record without `E` is incomplete: the run
ended before the window's end, or before its start.

## 3. Fields

Every value is sampled after the step: after its destinations are written,
its transfer resolved and its POPJ taken. The line does not hold the whole
pending group of [engine](microcode-engine.md) 3.1 (a waiting OA, a read's
word not yet in MD, a due control-store write or PROM-disable change);
those show in later lines.

| Field | Width | Meaning |
|---|---|---|
| `step` | 64 | the step's number (section 1) |
| `upc` | 14 | the address the step executed: the engine's `this` |
| `next` | 14 | the address the next step fetches (and executes, unless `inhibit` is set): the engine's `upc` after the step |
| `unpc` | 14 | the address the step after that is fetched from unless the next step transfers: the engine's `unpc` |
| `flags` | 7 | below |
| `word` | 48 | the microinstruction the step executed, with the OA register merged in; 0 for an inhibited step, which executes nothing (a waiting OA stays for the next step that executes) |
| `dest` | 12 | the destination field, instruction bits 25-14, of an ALU or BYTE step that ran (`written` set); 0 otherwise |
| `out` | 32 | the value that step wrote to its destination; 0 when `written` is clear |
| `q` | 32 | Q |
| `vma` | 32 | VMA |
| `md` | 32 | MD as the processor reads it after the step; a read's word not yet due is not in it |
| `lc` | 32 | LC in bits 25-0; bits 29-26 copy interrupt control bits 29-26 at each write of interrupt control, bit 30 is 0, bit 31 is need-fetch as the reference keeps it (a write of LC sets it and keeps bits 30-26) |
| `pdlp` | 32 | the PDL pointer |
| `pdli` | 32 | the PDL index |
| `spcp` | 5 | the SPC pointer, which addresses the word pushed last (a push increments it first) |
| `spc` | 19 | the SPC word the pointer selects |
| `ic` | 32 | interrupt control: bits 29-26, the rest 0 |

The PDL pointer and index are 10-bit registers and the reference keeps
them so; `q`, `vma` and `md` are whole words.

Flags, octal:

| Bit | Name | Set when |
|---|---|---|
| 1 | `prom` | the step's word did not come from the control store: it came from the PROM, or, at step 0, from nowhere (below) |
| 2 | `inhibited` | the step had no effect: the previous step's transfer inhibited it |
| 4 | `written` | the step was an ALU or BYTE instruction that ran; `dest` and `out` are its |
| 10 | `inhibit` | the next step is inhibited |
| 20 | `fault` | the last memory cycle's map check failed: either page-fault latch (the reference keeps one latch for both) |
| 40 | `interrupt` | an interrupt request is pending |
| 100 | `promdisabled` | the mode register's PROM-disable bit is set |

Bits above 100 are zero in version 1.

Three consequences of sampling the reference as it holds its state:

- **Power-on.** The pipeline holds nothing at power-on, so step 0 is
  inhibited: `upc` 0, `next` 0, `unpc` 1, `word` 0, flags `prom`,
  `inhibited` and `fault`. Step 1 executes PROM word 0. That `fault` is
  set from reset until the first memory cycle is the reference's
  behaviour and provisional for the hardware; the memo's description of
  the latches after reset, or a board-level reset trace, would confirm
  it. Until then the engine matches the reference.
- **Boot of a running machine.** The step after a boot signal is
  inhibited, and its `upc` and `prom` flag are those of the word the
  reference had prefetched before the boot, not of PROM address 0.
- **MD.** A memory read's word reaches MD two steps after the read
  starts, counted at the start of each step, inhibited steps included;
  `md` shows MD before that.
- **Inputs.** In deterministic mode the reference delivers a
  boundary's inputs (ticks, timer, keys, packets) inside the boundary's
  dispatch step, after its word is fetched and before its sources are
  read, so that step's line includes their effects.

## 4. Digest

The digest is FNV-1a 64 (offset basis `cbf29ce484222325`, prime
`100000001b3`, as the trace's) folded over every step of the window from
its first step to the `D` line's `step`, never reset within a window. Each
step contributes its 17 `S` fields in the order of the `S` line, `step`
and `word` as 8 bytes and the others as 4, all little-endian: 76 bytes
per step.

## 5. Determinism and use

A record reads the machine and changes nothing it can observe. It is a
function of the machine's state, so two runs from power-on with the same
inputs give byte-identical records; for the reference that means
deterministic mode (the adapter warns when a record is made without it) (`record` or `replay`), where every input arrives at a
macroinstruction boundary. A window may start at step 0, so the PROM and
the cold boot before the first boundary are recorded whole; for millions
of steps the digest interval keeps the record small and narrows a
difference to K steps, which a second run records in full.

`tools/micro-lockstep` records one window on both machines from power-on
and compares the records. A divergence is narrowed in two passes. The
first records the window with a digest interval K, and the comparison
names the first K steps whose digests differ (or the part of a window a
run reached before it ended); it prints the second pass, which records
those steps with `S` lines on both sides (`micro_start`, `micro_steps`,
`micro_digest = 0`; `--start`, `--steps`, `--digest 0`). Its comparison
names the first differing step, each differing field with both values,
and the executed word with its fields as `cadr.dl` decodes them. A
record that ends without `E` is never the same as another: when every
line both hold is equal, the comparison reports it incomplete, and the
step after its last is where that run stopped.

`word` is microcode: a record of the release's PROM (`promh.mcr`) and
microload carries words of an AGPL work, and `md` and `out` carry words of memory, typed input
included. A record is created owner-only and is run data, kept outside the
repository like traces; a committed fixture taken from one omits `word`. A divergence
report built from records carries numbers only, as
[engine](microcode-engine.md) 4.4 says: no symbol, no listing and no
source. The record itself has none.
