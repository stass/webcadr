# Compatibility

What the runtime has been shown to do against the reference, the
original microcode in `usim` (plan.md section 7): each entry names the
check, the command that makes it, and the reference it was made
against. Catalog status lives in `profiles/100/catalog/`; open gaps in
`TODO.md`.

## Boot

| Check | Command | Reference | Result |
|---|---|---|---|
| `lm_boot` against the CADR's boot at boundary 1, under `docs/boot-contract.md` section 8 | `lm boot DISK --compare REF` (`docs/lockstep.md` 5.5) | `DISK` the System 100 release disk (band `LOD2`, microload `MCR1`); `REF` its `usim` export at boundary 1, `s07v2-first` (`profiles/100/evidence/S0.7.md`), SHA-256 `0e0833502c4b1b4dea859848d9c4ed0a6ad6c0f0b5654523b1cf9180e87d19f6` | Agrees: every MACH field, the catch fields at A 440-441 (341116 and 0), the paging partition at A 314-315 (2414 and 200000), every compared A-memory word, every memory word outside X3, X6 and X8, and the disk section. Absorbed: X1 0, X2 7, X3 9 (the reverse map, 446-456), X5 376, X6 92813 (boot residue in free frames), X8 0. The reference has no device record, so device state is not compared |
| How far the booted image runs on its own (plan S3.10; not compared) | `lm boot COPY --state S`, then `lm run --disk COPY S N` | `COPY` a scratch copy of the same release disk; no reference: the run measures the next stop | Passes no other stop. Stops `UNIMPLEMENTED` ("an operation with no handler") at boundary 21, fef 04002330000 pc 1007, on `015576 BOUNDP D-IGNORE` (row `MISC 382`, which has no contract yet; `TODO.md`, the S3.10 item) |
