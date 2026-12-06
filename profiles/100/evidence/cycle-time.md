# CADR microinstruction cycle time

The real machine's microinstruction rate, used only to put the engine's
speed figures in scale (docs/microcode-engine.md 1.2 and 11.5, design.md
"For scale"). The model itself has no cycle time
(docs/machine-contract.md, mode register `speed`; IR `ilong` has no
effect). Facts only; no source text.

## Sources

- AI Memo 528, *CADR*, as the release carries it, `sys/doc/cadr.text` in
  `sys-100-0.tar.gz` (profiles/100/sources.lock): section Clocks
  (line 879 on) and section The Diagnostic Interface, mode register 766012
  (lines 2049-2086). The tumbleweed edition
  (<https://tumbleweed.nu/r/lm-3/uv/cadr.html>, sections 11 and 21) has
  the same text.
- The release's CC diagnostic, `sys/cc/diags.lisp`, `CC-TEST-CLOCK` and
  `CC-MEASURE-CLOCK` (lines 1618-1660).
- A clock-test run on a real machine, CADR18, in the release's hardware
  mail, `sys/doc/cadr-mail.txt` lines 11730-11846 (Krajewski to
  BUG-Hardware, 11 July 1984).
- Mode-register writes: the boot PROM source `sys/ucadr/promh.text`
  (lines 410-411 and 584), the microcode entry in `sys/ucadr/uc-cadr.lisp`
  (lines 70-80) and its cold-boot path in `sys/ucadr/uc-cold-disk.lisp`
  (`COLD-BOOT` line 294, `DISK-RESTORE-1` lines 303-328).

## Facts

1. The memo gives no cycle time in nanoseconds. It says the cycle has a
   variable length: the read phase is set by the instruction's ILONG bit
   (IR<45>) and the two SPEED bits of the mode register; the write phase is
   normally fixed. ILONG adds 40 ns. SPEED codes 0-3 are Extra Slow, Slow,
   Normal and Fast.
2. The clock stops for waits, which the figures below do not include: at
   the end of the read phase ("wait": halt, single step, error, statistics
   overflow, or a memory cycle started while one is in progress, or a read
   result wanted before the bus is granted), and at the end of the write
   phase ("hang": a read result wanted before the memory has delivered it).
   A wait stretches the cycle; the processor's speed then follows the
   memory's.
3. The CC clock test lists a nominal period for each SPEED and ILONG
   setting, in ns:

   | SPEED | ILONG 0 | ILONG 1 |
   |---|---|---|
   | 0 Extra Slow | 235 | 235 |
   | 1 Slow | 180 | 220 |
   | 2 Normal | 180 | 210 |
   | 3 Fast | 160 | 200 |

   It notes that the standard cycle (SPEED 2, ILONG 0) was raised to 180 ns
   from 170 ns for reliability.
4. On CADR18 the same test measured 187 ns at Normal without ILONG and
   205 ns with it (243, 187, 161 ns at the other speeds without ILONG).
5. The boot PROM runs at SPEED 0: reset clears the mode register, and the
   PROM writes mode values 4 and 44, whose SPEED bits are 0. At its entry
   the microcode goes to the cold boot when the keyboard has no character
   ready, which is the case on a power-on boot with no keypress. The cold
   boot (`DISK-RESTORE-1`, also reached by `%DISK-RESTORE`) writes mode 40
   (PROM disabled, SPEED 0), sizes main memory at that speed, and then
   writes 46 (SPEED 2, Normal). The warm boot writes 46 directly. System 100
   therefore runs at Normal once the cold boot has sized memory; the PROM
   and the memory sizing run at Extra Slow (235 ns nominal).

## Conclusion

A CADR running System 100 executes one microinstruction per 180 ns nominal
(SPEED Normal, ILONG clear), 210 ns nominal with ILONG set, and longer for
every memory wait or hang. Its peak is therefore at most 1 / 180 ns =
5.56 M microinstructions per second; the one measured machine ran its
180 ns setting at 187 ns (5.35 M/s). The engine's "N times a CADR"
figures use 180 ns and ignore ILONG, memory waits and the Extra Slow
start, so the CADR rate is a nominal upper bound and the ratio a lower
bound. The bound is nominal: a clock trimmed fast can beat its nominal
period by a few ns (CADR18 ran Fast at 161 ns against 160). The
macroinstruction rate derived from it is an estimate: it assumes usim's
microinstructions per macroinstruction carry over to a real CADR, which
holds only as far as usim's device timing matches the hardware.

Discrepancies: the memo's flat 40 ns ILONG cost matches the nominal table
at Slow and Fast but not at Normal (30 ns) or Extra Slow (0 ns). The
fraction of System 100's cycles that set ILONG or wait is not measured; a
trace count of ILONG steps and of usim's memory-busy cycles over the boot
workload would turn the bound into an estimate; the design uses the
bound.
