# TODO

Open work, by category. Each item has a severity and a component. Closed
items are deleted; git history is the record.

## Major initiatives

The plan's stages are tracked in [plan.md](plan.md); this file holds work
that falls outside or between its packages.

## Bugs by subsystem

### Reference simulator (usim fork)

- [Medium] reference: the fork's usim, like upstream trunk, never answers the
  guest's Chaosnet TIME request on the release disk, so boot stops at the
  date prompt, while the release's 2023 package set the date. Find out why
  (S0.6 tracing) and decide whether the oracle keeps asking for the date,
  which then comes from recorded keyboard input.
- [Low] usim fork: the 60 Hz interval timer keeps running while the exit
  dump is written; disarm it before `usim_quit()` so timer-driven state
  cannot change mid-save.
- [Low] usim fork: `sys_directory` and `fs_root_directory` are still
  parsed and documented but do nothing since the FILE server was removed;
  `disk0_filename` is accepted and ignored. Remove the dead keys or reject
  them.
- [Low] usim fork: with FILE and MINI gone, the local backend's connection
  queue and SNS/STS/CLS handling in `uch11-local.c` are unreachable; remove
  them.

### Profile extractors

- [Low] tools/lib/lm/source_archive.rb: `fetch` decompresses the archive up
  to the member on every call; read the members once per run.
- [Low] tools/lib/lm/lisp_reader.rb: `#o`/`#x`/`#b` before a non-integer
  form is refused although the release reader accepts it, and `1_3..` reads
  as a symbol rather than a number.
- [Low] tools/lib/lm/lisp_reader.rb: of the Lisp Machine graphic
  characters only not-equal, less-or-equal and greater-or-equal (0x1a,
  0x1c, 0x1d) are read; any other (such as 0x1b, used by some io files) is
  refused.
- [Medium] tools/lib/lm/profile/isa.rb: the table lacks the operand
  meanings within register 7 (PDL-POP at offset 77, SELF and SELF-MAP
  ranges), the AREFI/ASETI index rule, the UNBIND and POPPDL counts and
  the disassembler's operation names per opcode, sub-opcode and
  destination (DISASSEMBLE-INSTRUCTION and DISASSEMBLE-ADDRESS in
  sys/sys2/disass.lisp), and `disassembler_fields` and `sign_extensions`
  drop the condition of each read (the 5-bit OP read applies only when the
  4-bit one is below 11; the sign extension at 100000 octal applies to the
  long branch's second halfword). The long-displacement and
  extended-address layouts are not extracted either. Recording every step
  of the two functions with its guard was rejected in review: the output
  transcribes the functions statement by statement, which the clean-room
  rule forbids. Extract decoder-shaped facts instead: name lists keyed by
  opcode, sub-opcode and destination; operand modes keyed by register and
  offset range, one-word and extended; the two second-word layouts as
  field lists; the AREFI index rule and the UNBIND/POPPDL count bases as
  numbers. Account for RETURN (it guards later statements), LET scope and
  Lisp truth (0 is not NIL), and refuse unknown special forms.
- [Low] tools/lib/lm/profile/isa.rb: `microcode_tests` records the
  conditional transfers of the register 7 handler blocks but not the
  register loads before them (M-1 from M-INST-DELTA in QADPDL); the ND4,
  AREFI-NEW, UNBIND and POPPDL microcode handlers are not read at all.
- [Low] tools/lib/lm/profile/isa.rb: the pairing of OPDTB, QADCM1 and
  BRDTAB with their fields is assumed and checked only by bit count; read
  it from the microcode's DISPATCH instructions that name both. The misc
  extension's tested variable and mask bit are not checked against the
  sub-opcode field and the MISC/MISC1 opcodes.
- [Low] tools/lib/lm/profile/isa.rb: function-body walks (`nodes`) look
  inside feature conditionals and quoted data, unlike the top-level
  checks; a conditional LDB read or alist would be taken silently. None
  occurs in the pinned sources. Comparison values, thresholds and masks
  are not bounded to the word width.
- [Low] tools/lib/lm/profile/isa.rb: a decoded field missing from the
  derived width ends in a KeyError rather than an ExtractError, and
  `Profile.byte_spec` errors carry no file and line. `lap_symbols` decodes
  misc-number offsets (ASETI, UNBIND, POPPDL) and destinations as
  instruction words, which reads oddly; consider decoding only opcode
  symbols. `dispatch` and `dispatch_entry` take three positional
  parameters.
- [Medium] profiles/100/fef.json: the table lacks the words that follow
  each ADL entry (the name word when %%FEF-NAME-PRESENT is set, the
  initialization word per init option, the optional-argument start PC of
  FEF-INI-OPT-SA) and the microcode's handling of each arg syntax and init
  option (dispatch tables QBOPNP, QBOPTT, QREDT1 and QBDT2, defined in
  sys/ucadr/uc-parameters.lisp and dispatched on (LISP-BYTE
  %%FEF-ARG-SYNTAX) or (LISP-BYTE %%FEF-INIT-OPTION) in
  sys/ucadr/uc-call-return.lisp, which names the field for each table),
  and the compiler's order of the FEF's boxed parts (value-cell pointers,
  self-flavor name, ADL, literals, lexical-closure codes, debugging
  information; QCOMPILE0's OUTF sequence in sys/sys/qcp1.lisp). Extract
  them before the S1.6 FEF decoder needs them; the isa extractor's
  `dispatch` reads tables of this shape.

## Security residuals

- [Medium] reference: plan S0.2's "boot reproduced on a second checkout"
  needs the usim fork to be reachable from another machine; it has no
  public URL yet (`reference/usim.pin`).

## Planned features
