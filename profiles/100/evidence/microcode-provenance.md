# Microcode provenance

How the microcode 323 sources in the pinned release relate to the MIT
backup tape the release was restored from. Facts only; no source text.

## Inputs

- The LM-3 `sys` repository, <https://tumbleweed.nu/r/sys> (fossil). Tags:
  `tid/671` (import of the TID/671 OZ backup tape, check-in
  `b90a83e21e8764dec1cbc406267c1c87e118bafd`) and `system-100-0` (check-in
  `3a06550aec1d9b6cbe828747605366a192d0697b`).
- The pinned release sources, `sys-100-0.tar.gz` (profiles/100/sources.lock).

Method: for each `sys/ucadr/*.lisp` file of the release, the highest-numbered
version of the same file on the tape (`tid/671`, ITS-style version
suffixes) was compared line by line with the release file.

## Results

- The tape holds assembled microcode 320 and 322 (`ubin/ucadr.mcr.320`,
  `ubin/ucadr.mcr.322` and their symbol and error tables) and no 323. The
  release's 323 is a reassembly by LM-3.
- 28 of the 32 microcode source files are identical to the tape's latest
  versions. Four differ:

| File | Lines differing | Change |
|---|---|---|
| `uc-arith.lisp` | 12 | Three dispatch tables gain four trailing entries each that halt (ILLOP), marked unused |
| `uc-storage-allocation.lisp` | 8 | Two dispatch tables gain four trailing ILLOP entries each |
| `uc-macrocode.lisp` | 4 | A return-after-next is moved off a transporter dispatch into following no-op instructions |
| `uc-stack-closure.lisp` | 23 | The tape's code for reading a variable from a higher stack-closure context is a partial port of later (Lambda) microcode, with the CADR original commented out and one operand naming a different register; the release restores the CADR code |

## Consequences

- The behaviour the runtime reproduces is the tape's MIT microcode with
  these four repairs. Dispatch entries past a table's original end halt
  (ILLOP) in 323.
- The stack-closure higher-context read (`uc-stack-closure.lisp`) is a
  place where tape and release behaviour differ; its fixtures (plan S3.5)
  must come from the release microcode in the reference simulator.
- Licensing is unchanged by this: the tape's microcode is MIT's copyright
  and is not covered by MIT's 2005 BSD-style release, which was of a
  separate snapshot from about 1980.
