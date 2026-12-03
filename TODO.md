# TODO

Open work, by category. Each item has a severity and a component. Closed
items are deleted; git history is the record.

## Major initiatives

The plan's stages are tracked in [plan.md](plan.md); this file holds work
that falls outside or between its packages.

- [High] plan S3.6, docs/nonlocal-contract.md, src/core/op_nonlocal.c:
  the nonlocal contract is open but for a return's unwind of the blocks
  open in its frame (8.1), which stops at an unwind-protect it would
  resume (9.5), multiple values (3.3, 4.3-4.5 but a count of `NIL`,
  6.1-6.5, 7.1-7.4, 7.5 and 7.6 without a catch, 8.2), and catch
  openers and normal completion (4.1, 4.2, 5), where a count of `NIL`
  (4.5) stops. `RETURN-N-KEEP-CONTROL` also stops on a destination
  other than `D-IGNORE`, which 7.5 step 6 delivers like any misc row
  (section 2, "The keep-control rows deliver"): deliver `t` by 6.6
  instead, with a test per destination. Every trap
  inside an offer (6.2), including a make-list's allocation trap before
  its datum is rewritten, stops as NU10's (12.1 lists only the traps
  after the rewrite); 12.1 also does not name the car as live at a trap
  in the cdr half of `RETURN-LIST`'s first CAR-and-CDR step. Guest words
  held in C locals across a make-list offer's allocation (`x` in
  `RETURN-NEXT-VALUE`, `c` in `store_list`, the rest of the list in `t`)
  are safe only while a list allocation never purges or moves objects
  (design 7 at 52fa4de). The rest, in parts sized for one change each:
  (c) throws: `*THROW`, `*UNWIND-STACK` (9.1), the search and its
  `THROW-TRAP` continuation (9.2), unwinding frames (9.4 steps 2-6),
  resuming a catch or unwind-protect (9.5, also the unwind-protect a return meets), `THROW-N`,
  `THROW-SPREAD` (a Lisp function, so tested with every destination,
  section 2) and a count of `NIL` (4.5, 7.5, 7.6);
  (d) unwind-protect exits and actions: `POP-OPEN-CALL` (10.2),
  `%UNWIND-PROTECT-CONTINUE` (10.3), the action call and token 2535
  (9.6).
- [High] plan S3.10, profiles/100/catalog/contracts.json, docs/
  instruction-contract.md 19.4: the resumed System 100 boot (`lm boot
  DISK --state S`, then `lm run --disk DISK S N` on a scratch copy of the
  release disk) passes no stop and stops `UNIMPLEMENTED` at boundary 21,
  fef 04002330000 pc 1007, on `015576 BOUNDP D-IGNORE` (row `MISC 382`).
  `BOUNDP` is specified in 19.4 beside `FBOUNDP` (catalog status
  `specified`), with the next unverified symbol, predicate, function and
  PDL rows of the frequency list (`SYMEVAL`, `FSYMEVAL`,
  `%EXTERNAL-VALUE-CELL`, `%FUNCTION-INSIDE-SELF`, `%ARGS-INFO`,
  `ARRAYP`, `INTEGERP`, `CHARACTERP`, `VECTORP`, `POP-M-FROM-UNDER-N`;
  19.4, 19.5, 19.9). Implementation role: implement `BOUNDP` (it shares
  `FBOUNDP`'s routine with `k` 1) and the others, then rerun the boot to
  its next stop. The shared restart at `XBOUNP1` tells the two rows
  apart only by `M-1` (19.10), so `FBOUNDP`'s handler, which records no
  `M-1` at its 10155 trap, must carry `k` in the continuation once trap
  continuations exist.

## Bugs by subsystem

### Reference simulator (usim fork)

- [Medium] usim fork, E4: no run records the addresses the guest reaches
  through the direct-address paths, so whether anything touches the gap
  (76776000-76777777, 100000000-176775777 octal), the 24-bit A-memory
  alias or a stale map entry, and the histogram of window addresses, are
  unobserved. An adapter record of the faulting address (and the current
  FEF) at `PGF-MM0` and `PGF-SPECIAL-A-MEMORY-REFERENCE`, enabled like
  `trace`, over the S0.11 session would settle both
  (`profiles/100/evidence/E4.md`).
- [Low] usim fork (`adapter-events.c`): a `type` event delivers its
  characters as fast as the keyboard device accepts them, and a long line
  loses characters, most likely by outrunning the guest's keyboard buffer
  (E10's first run). Scripts pace input by hand (docs/reference.md); a per-character
  minimum interval in the event would make `type` safe for any length.
- [Medium] usim fork (`adapter-events.c`): deterministic mode ignores the
  mouse, which the SDL3 backend applies by writing `A-MOUSE-X/Y`,
  `A-MOUSE-WAKEUP` and the IOB mouse registers from the main thread. Record
  it as an event delivered at a boundary.
- [Medium] usim fork: a keyboard boot code delivered at a boundary calls
  `machine_control_boot` inside the dispatch microinstruction, whose `dsp()`
  then overwrites `npc`; the reboot starts only after `npc` wraps. Apply the
  boot between `uexec_step` calls (deterministic in record and replay, but
  not clean).
- [Medium] usim fork: in replay the local Chaosnet backend still queues
  answers to the guest's requests that are never polled, so its queue grows
  for the run; give replay a sink instead of a backend.
- [High] reference: the TV frame interrupt never occurs. usim raises it
  only when the TV control register's bit 3 is set, and nothing in a boot
  or session sets it (E12), so the 60-cycle handler (`TRACK-MOUSE`, the
  disk idle count, the sequence-break clock countdown, the Chaosnet wake-up
  after a transmit abort) never runs in the reference. The release sources
  do not settle whether the CADR needs that bit or who sets it (E12, TV:
  nothing in the release writes it; `SI:SETUP-CPT` has no source there).
  Settle from the CADR TV schematics or hardware documentation, then fix
  the fork or record the machine's behaviour and re-run the E12 mouse and
  clock observations.
- [Medium] usim fork: only the Chaosnet interface holds its interrupt
  request until the bus interface is free. Every other device
  (`assert_unibus_interrupt` for keyboard 260, mouse 264, interval timer
  274) overwrites the latched vector even while bit 15 is set, so two
  interrupts at one boundary lose one (in deterministic mode a timer
  interrupt and a key delivered together lose the timer for good). Give
  every device a pending request and have one bus-interface function
  accept the next whenever bit 15 is clear and interrupts are enabled; that
  also removes the live-mode race in which the SDL keyboard thread's
  assert falls between the CPU thread's bit-15 test and its Chaosnet
  assert and the key is lost.
- [Medium] usim fork: an adapter watch on guest accesses to the A-memory
  window outside the window set (Lisp-visible words and 215-217) (docs/state-contract.md 1.2, D4)
  over a boot and Listener session, to confirm the runtime may stop on
  them.
- [Medium] usim fork: add an adapter record of device register accesses
  (register, value, microinstruction address, instruction count) to the
  trace. E12 observed them with `lldb` breakpoints (method in
  `profiles/100/evidence/E12.md`), which is slow and not part of the fork.
- [Medium] reference: E11 part 3 (create, write, read and reboot a local
  file system in `FILE`) needs a file server the guest can reach to load
  `LOCAL-FILE`: a confined peer serving the release tree as MIT-OZ, not
  upstream's removed host-wide server. Packets move in the reference (the
  fork's level Chaosnet interrupt); how far `make-system` gets without a
  server is in E11 part 3.
- [Medium] profile (`profiles/100/io.json`): record the microcode's
  readers of the microsecond clock (`%BEEP`, the page swap, timestamped
  Unibus input, the timed-output wait, mouse tracking, metering) with the reads each makes per operation
  and its citation, so T0 advances virtual time as the reference does
  (design 11.1 at 52fa4de).
- [Low] usim fork: deterministic mode raises interval-timer vector 274
  16 v microseconds of virtual time after a write of v (v = 0 fires at the next boundary);
  no source or run confirms the hardware semantics. System 100 never
  writes the timer in a boot and session (E12), so this matters only for a
  workload that does.
- [Low] usim fork: in live usim a guest write of the interval timer
  (`iob.c`) re-arms the 60 Hz `ITIMER_REAL` as a one-shot running the 60 Hz
  handler, so the tick stops and vector 274 is never raised. Give the
  interval timer its own deadline.
- [Low] usim fork: the SDL3 mouse encoding in `iob_set_mouse_ready` masks
  coordinates with `0x7777` where the other backends use `07777`;
  `cold_boot_scancode`/`warm_boot_scancode` (`sdl3-keyboard.c`) use `<`
  where `<<` is meant; `uch11_get_csr` masks the lost count to 0.
- [High] usim fork (upstream code): `chaos_poll_udp` (`uch11-udp.c`) does not
  reject datagrams shorter than the CHUDP header plus the hardware trailer
  before `memmove(..., ret - sizeof header)`; a short datagram to the bound
  UDP port wraps the length and crashes usim or reads out of bounds. Not
  reachable with the local backend that `run-usim.sh` configures.
- [Medium] usim fork (upstream code, `uexec.c` `writeDest`): an A-memory
  destination is indexed with instruction bits 24-14 (11 bits) into the
  1,024-word `amem`, so a microinstruction with bits 25 and 24 set writes
  past the array, and with bit 25 clear bit 24 turns the functional
  destination into an unknown code that is dropped. The memo makes bit 24
  unused (`profiles/100/cadr.json`, `dest_unused_24`). Mask the A index to
  10 bits and the functional code to 5. No loaded word of the PROM or
  `MCR1` sets the bit (H12); only an OA-REG-LOW value ORed in at run time
  reaches it. Masking the functional code changes what `dest_unused_24`'s
  default copies from usim for bit 25 clear; change the entry with it.
- [Low] usim fork (`adapter-events.c`): event limits (2^24 events,
  4096-word packets) are far above what a boot needs; tighten them if logs
  grow.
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
- [Low] usim fork (`disk-unit.c`): `disk_unit_read` and `disk_unit_write`
  check only that a block's offset is below the image size, so on an image
  whose size is not a whole number of 1024-byte blocks the last partial
  block reads and writes past the mapping. Check `offset + BLOCKSIZE`; the
  state image export already refuses such images.
- [Low] usim fork (`dump.c`): `save_state` creates `usim.state`, a full
  memory dump that holds typed input, with mode 0666 (umask applied), while
  the event log and state images are owner-only. Create it 0600.
- [Medium] usim fork (`adapter-export.c`): the state image has no DEVS
  section (docs/state-contract.md 6.3: TV memory and control register,
  IOB CSR, mouse registers, Chaosnet interface, clock latch), so every
  export loads with that state unknown and stops at its first keyboard
  event, TV access, tick, mouse read or Chaosnet access (device contract
  8). Write DEVS from the reference's device registers, keeping the
  TV control word to bits 0-3 (the reference stores the whole word,
  device contract 6.2) and refusing an export whose Chaosnet buffers
  exceed 255 received or 253 transmit words (decimal), which the reader
  rejects. The bus
  interface status stays raw in MACH; which of its bits belong to a
  device model is still to be classified (state contract 1.3).
- [Low] usim fork (`adapter-export.c`): a stack page swapped out while its
  words are still in the PDL buffer stops the export; writing those words
  into the disk copy would remove the limit if a run ever meets one.

- [Medium] usim fork (`adapter-windows.c`): window output names
  (`NAME.entry.lmstate`, `NAME.exit.lmstate`, `NAME.frames`) are not
  checked against the `trace`, `export_file` and `record` paths, so
  `trace = w.frames` with a window `w` replaces the trace. Write window
  files into a dedicated directory, or refuse a collision at start.
- [Low] usim fork (`adapter-windows.c`, `adapter.c` `adapter_quit`): two
  runs sharing a directory can race on a `.tmp` name (as the single export
  can), and an unreached `export_at` exits before the windows report and
  the final `D` line.

- [Low] tools/lib/lm/fixture_select.rb: a clean window is scanned again
  for its required rows, O(length) per window; about 7 us per trace line on
  a flat trace, so the 345 M-line S0.11 trace takes about 40 minutes. Keep
  per-row running counts in the ring as the spoiler count is kept.

### Profile extractors

- [Low] tools/lib/lm/profile/sg.rb, profiles/100/sg.json: the constants
  file and sgdefs name some leader words differently (word 6 `SG-UCODE`
  versus `SG-PLIST`; the PDL leader word `REG-PDL-SG-HEAD-POINTER` or
  `SPECIAL-PDL-SG-HEAD-POINTER` versus `REGULAR-PDL-SG` or
  `SPECIAL-PDL-SG`), and the table marks them unverified conflicts.
  E7 (evidence/E7.md, Leader names) shows they are aliases at the same
  index: the band holds the constants-file names as index constants and
  the sgdefs names as the accessors. Record them as aliases citing E7.
  `%%SG-ST-MICRO-STACK-SAVED` is in the constants file only, and no
  microcode uses it.
- [Low] tools/lib/lm/profile/sg.rb: `saved_state.micro_stack` cites the
  switch and the call-into-Lisp (MMCAL4) uses of the frame-leave routine,
  but not the one in sys/ucadr/uc-array.lisp (around line 742), which
  needs that file read as a source.
- [Low] tools/lib/lm/profile/sg.rb, fef.rb: the labelled-instruction walk
  and `microcode_references` are written twice; move them into `Profile`.
- [Medium] tools/lib/lm/profile/io.rb, profiles/100/io.json: the io table
  does not read the main screen geometry (width, height, locations per
  line, buffer length: marked unverified) or the Lisp-side mouse, clock and
  Chaosnet register uses (named in `e12` rules only). Their files
  (`sys/window/shwarm.lisp`, `sys/window/mouse.lisp`, `sys/io1/time.lisp`,
  `sys/network/chaos/chsncp.lisp`) read; floats and `#.` forms in them are
  opaque reader nodes (`NumberText`, `Prefixed` `:read_eval`), which the
  extractor must refuse or decide explicitly. Extract them, and reword
  the io.rb reasons that say the profile reader does not read these files.
  Then set the `e12` statuses from `profiles/100/evidence/E12.md`: the
  keyboard path and the Lisp reads of the clock and mouse register 1 are
  observed, the TV frame buffer address and geometry are observed, and the
  microcode mouse and Chaosnet buffer paths are still unobserved.
- [Medium] tools/lib/lm/profile/io.rb `keyboard_channel`: a top-level
  `%P-DPB` into the channel whose value is neither an integer nor
  `(VIRTUAL-UNIBUS-ADDRESS n)` is skipped instead of refused; every store
  addressed `(+ channel word)` should parse, with `word` checked against
  `channel_words`.
- [Low] tools/lib/lm/profile/io.rb: loose matches (`unibus_vectors` takes
  any assigned name as a vector; the list-link and BITS-PER-PIXEL patterns
  lack `tail: nil`; `cadr_clause` searches quoted and conditional nodes; the
  first SETF link is taken silently); unmade cross-checks (the clock's
  Unibus address against MICROSECOND-CLOCK-UNIBUS-ADDRESS, SIGN_BIT against
  `%%Q-POINTER`); `WINDOW_CONFIRM` names E9, which is about microcode
  variables; refusal tests for the remaining error paths; `nodes` is the
  fourth copy of the same helper (isa, fef, disassembly): move it into
  `Profile`; `e12` would read better with a small record than positional
  arrays.
- [Low] tools/lib/lm/profile/layout.rb: `system_communication` lists the
  named words 400-432 octal only; the area's page also holds the reverse
  level-1 map (440-477), the keyboard buffer header, the disk error log and
  the command-list area (`cold/qcom.lisp` 124-136), which the boot contract
  names (E4, E6). Add them as ranges.
- [Low] tools/lib/lm/profile/layout.rb: smaller unchecked cases.
  `address_space` stays derived when its page-number field conflicts with
  `PAGE-VALUES`. `fixed` is not cross-checked against the area the
  builder's region loop treats as the first dynamic one. A window address
  is not bounded by `pointer_bits`, and system-communication codes are not
  bounded by the area size. `gc_data` and "set at boot" in
  `physical_page_data` and `page_hash_table` rest on uncited comments and
  boot microcode. `%%PHT2-ACCESS-AND-STATUS-BITS` and the microcode's
  `PHT2-MAP-ACCESS-AND-STATUS-CODE` are the same bits under two names and
  are not paired. The control- and dispatch-memory sizes in `constants`
  have no layout consumer.
- [Low] tools/lib/lm/profile/ucode.rb: the error-table annotation names
  (`ANNOTATIONS`) are written by hand from ASSURE-TABLE-PROCESSED; read
  the names from that function's `SELECTQ` in `sys/eh/eh.lisp` and cite it
  with a digest.
- [Low] tools/lib/lm/profile/ucode.rb: `cold_load_stores` walks into
  feature conditionals and quoted data, so a store or loop under `#+LAMBDA`
  would count as a CADR forward; require the calls and loops to be plain
  nodes. The release has no such form.
- [Low] tools/lib/lm/profile/ucode.rb: only a four-item `PUTPROP` of
  FORWARDING-VIRTUAL-ADDRESS is recognised; a `DEFPROP` or `(SETF (GET
  ...))` setting it would go unnoticed (none in the release). A
  `restart_address` is not checked against I memory, and the A-memory
  variable and meter ranges are not checked for overlap.

- [Low] tools/lib/lm/source_archive.rb: `fetch` decompresses the archive up
  to the member on every call; read the members once per run.
- [Low] tools/lib/lm/lisp_reader.rb: 628 of the 638 `.lisp` files of the
  release read. Refused: `#*` (sys/patch/system-99-18.lisp), `#1A`
  (sys/tape/rmunit.lisp), `` #` `` (sys/ucadr/obsolete-cold-load-maker.lisp),
  the Common Lisp readtable (sys/io/random-walk.lisp), a stray close
  parenthesis (sys/file2/server.lisp, sys/network/server.lisp,
  sys/network/ip/hostsnic.lisp) or a missing one (sys/tape/new/tmunit.lisp),
  which the release's compiler recovers from by indentation
  (READ-CHECK-INDENTATION), prose (sys/doc/common.lisp), and byte 0x7f
  before a newline inside a symbol (sys/demo/colorhack.lisp). Byte 0x7f
  appears to be the file encoding's quote for a Lisp Machine graphic that
  shares its code with an ASCII format effector; the reader honours it only
  after `#/`. Decoding the file into Lisp Machine character codes before
  reading would handle it everywhere. Until then `Char#char` holds the
  bytes written, which JSON cannot emit if a table ever writes one.
- [Low] tools/lib/lm/profile/disk.rb: some links are assumed, not read:
  that the k-th DISK-READ of READ-DISK-LABEL fills label words from
  k * block words (the COPY-ARRAY-PORTION destinations are not read), that
  the descriptor loop's stride variable is the one set from the
  words-per-partition field, and that the initializer's descriptor loop
  starts at the printer's first word. Check them in the extractor.
- [Low] tools/lib/lm/profile/disk.rb: naming the blocks-per-cylinder word
  builds a `(* heads blocks)` form and compares it without line numbers
  (`product_of`, `unlined`); matching the write's value directly would be
  simpler. `label_reads` skips a GET-DISK-* call of an unexpected shape
  where `label_writes` refuses one.
- [Low] tools/lib/lm/disk_label.rb: descriptors of 3 words (no comment),
  which the release's printer allows, are refused; no known disk has them.
- [Low] tools/lib/lm/band.rb: incremental bands (format 513) are refused.
  Their layout (docs/band-format.md) is read from the restore microcode
  alone; the release disk has none to check it against. Decode one once
  an incremental band has been saved in `usim` (E11).
- [Low] tools/lib/lm/band.rb: a table section of the wrong JSON type
  (`layouts`, `areas` or `words` not a list) raises NoMethodError, not
  BandError; partitions over 65,536 blocks are refused though only
  placed pages are 16-bit; the page-image path requires region tables
  the restore never reads; origin and end page are read through
  different fields; the format word is kept whole by name rather than by
  a table key; `regionwise`/`place` hide the cursor in `map.values.max`
  and mutate their map; `Layout#initialize` is a long chain of fetches.
- [Low] tools/lib/lm/profile/disk_band.rb: `system_communication_address`
  cites the first matching read (INITIAL-MAP) rather than the restore's,
  and skips an out-of-range value instead of refusing it; the table window
  and low pages are not cross-checked against the restore's reads.
- [Low] tools/lib/lm/profile/disassembly.rb: `operations` lists the
  destination names of the misc clause without the cases where the
  disassembler prints none (a `(RETURN)` after UNBIND and PDL-POP with
  destination 0, `(SETQ DEST NIL)` in the FLOOR clauses). This is
  display, not decoding; record it if E2's disassembly comparison needs it.
- [Medium] profiles/100/isa.json: the mapped instance-variable index
  disagrees between sources: the disassembler names mapped variable
  offset - 40 octal (`address_modes`), while QADPDLT-MAPPED indexes
  SELF's mapping table with the offset itself (sys/ucadr/uc-macrocode.lisp
  around line 281). Settle whether mapping tables carry a 40-entry bias
  (E2, or the flavor system's table construction) and mark the mode.
- [Low] tools/lib/lm/profile/disassembly.rb: the extended-address register
  7 modes (no pop, offsets from 70 octal undefined), the branch targets,
  the long branch's second-halfword sign (bit 15) and the misc-range forms
  (array references below 200 octal, UNBIND and PDL-POP counts) rest on
  the disassembler alone; check them against the microcode (the
  extended-address operand path, QBRLZ1's bit test after its 17-bit load,
  the AREFI, UNBIND and POPPDL handlers).
- [Low] tools/lib/lm/profile/disassembly.rb: `operations` gives no operand
  kind for ND4 sub-opcodes 0-4 (local slot or immediate), and the two
  FLOOR misc clauses (304 and 328) differ only in the value they test
  (misc.json names them INTERNAL-FLOOR-1 and -2). The module also reads
  Isa's constants and must be required after them (bottom of isa.rb);
  move the shared constants to a module both require if it grows.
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
  symbols.
- [Low] profiles/100/isa.json: the opcode, register and branch dispatch
  tables leave out the START-DISPATCH default flags that the microcode
  assembler adds to every entry (QADCM1's is P-BIT, so every register
  entry is a call). `Profile.dispatch` returns them as `default`; record
  them as the fef table's `adl_dispatch` does.
- [Low] tools/lib/lm/profile/fef.rb: `adl_entry_words` (from the compiler
  and the guest's ADL walkers) is not compared with `adl_dispatch`; that
  the init-word syntaxes and options are exactly where QBOPNP and QBOPTT
  are reached and skip a word was checked by hand (design.md 5.2 at 52fa4de).
  Comparing them needs the handlers' control flow (QREDT1's optional
  handler is QBOPNP's dispatch label; QBDT2's optional and aux handlers
  reach QBOPTT's through jumps).
- [Low] tools/lib/lm/profile/fef.rb: the ADL walkers of sys/sys/qev.lisp
  and sys/sys/qcp2.lisp, further witnesses for `adl_entry_words`, are not
  read.
- [Medium] profiles/100/frame.json: the guest accessor
  RP-DOWNWARD-CLOSURE-PUSHED (sys/sys2/sgdefs.lisp line 154) reads
  `%%LP-CLS-DOWNWARD-CLOSURE-PUSHED`, which the constants file does not
  define; the console program's call-word display (sys/cc/cc.lisp around
  line 3095) puts a field of that name at bit 21 of the call state, a bit
  no constant uses. Settle whether the call state has such a bit (the
  lockstep differential over a downward closure call, design.md 13.1).
- [Low] tools/lib/lm/profile/frame.rb, profiles/100/frame.json:
  `%%US-RPC` is 1600 octal (position 14, size 0), which reads no bits.
  E7 (evidence/E7.md) finds every saved micro-stack word in four exported
  states to be a fixnum with the return address in bits 0-13 and no
  pointer-field bit above them set, and no Lisp source reads the `%%US-` fields. Record the
  address field as a derived entry citing E7 instead of the unverified
  constant.
- [Medium] profiles/100/ucode.json: the closed token set of design 5.4 at 52fa4de has a
  third part, the return addresses of every microinstruction that pushes
  the micro-stack (calls, and dispatches with the push bit). E7 observed
  three (`UAPLY4R+1`, `M-T-TO-STACK`, `QMDDR`). Extract the set
  mechanically from the microcode 323 image into a table the runtime
  binds its continuations to.
- [Medium] docs/allocator-contract.md section 10, U1; docs/state-contract.md
  section 4: the CADR copies an extra-PDL pointer out of the regular PDL
  when its PDL buffer dumps the word (stack deeper than 2000 words) and
  skips the copy for a store into the buffered part; the runtime has no
  buffer, so copy-space addresses diverge once an extra-PDL pointer sits
  deeper than the buffer. Decide whether to keep the buffer's base and
  dump points as derived state (dump policy from
  sys/ucadr/uc-page-fault.lisp `P-B-MR`), after the U1 lockstep
  experiment shows whether real sessions reach it.
- [Medium] docs/allocator-contract.md section 11 U2, U3, U5, U6: run the
  lockstep experiments for extra-PDL locatives and arrays, the overflow
  purge's roots, region creation and the alarms, and a region size that
  rounds to 0.
- [Medium] docs/allocator-contract.md section 9: the call entry of the
  microcode functions `LIST`, `LIST*`, `LIST-IN-AREA`, `LIST*-IN-AREA`
  (callee contract section 12) is not implemented; their MISC rows stop.
- [Medium] docs/allocator-contract.md section 7, src/core/mem.c: which
  raw stores run the write test is a list of CADR call sites each row
  must remember. Give the funnel two named raw stores, tested and
  untested, with no default, so every call site chooses by
  construction.
- [Low] tools/lib/lm/profile/frame.rb: the microcode's own reads of the
  state fields are not compared with the table: the exit PC is stored by a
  selective deposit with a literal 17-bit field at bit 15, which keeps the
  bits above `%%LP-EXS-EXIT-PC` (sys/ucadr/uc-call-return.lisp around line
  598), and
  the call open writes the block with numeric pushes. Compare them as the
  fef table's `microcode_references` does if the lockstep finds a mismatch.
- [Low] profiles/100/frame.json: which ADI fields belong to which ADI kind,
  and what each kind's datum word holds, is not recorded (`adi_fields`
  lists them together; `%%ADI-RET-NUM-VALS-EXPECTING` and
  `%%ADI-RPC-MICRO-STACK-LEVEL` share bits). The source states it only in a
  comment (sys/sys2/sgdefs.lisp around line 234) and in the pushes of the
  call microcode; record it when the multiple-value and catch primitives
  are specified.
- [Low] tools/lib/lm/profile/frame.rb: the field names the prose sections
  use, and the ADI kinds' field, are looked up in one set merged from the
  state, ADI, special-PDL and stack-group state lists (duplicates across
  them are refused), so a name moved to the wrong list still passes. Look
  each name up in the list it belongs to if the lists grow.

- [Low] profiles/100/frame.json: the closure-binding bit of a special PDL
  record is described as set on bindings made "for the function on
  entry", while entry bindings leave it clear
  (docs/instruction-contract.md 15.2, 15.9). Correct the description in
  the extractor's source text and regenerate.

### Decoder

- [Low] tests/fuzz/fuzz_fef.c: the input repeats to fill a FEF of up to
  `MAX_WORDS` (4096) words, so every accepted FEF is disassembled over
  thousands of lines, each formatted twice: about 430 executions a second
  against 34-170 million a run for the other targets, with coverage flat
  after the first minutes. A smaller repeat window (or a header field
  choosing the FEF length) would raise throughput; keep one long-FEF seed.
- [Low] profiles/100/objects.json: "a header-forward word in a list counts
  `forward_words`" does not say whether that holds only for the word an
  object starts at. src/core/objects.c applies it there and measures a
  header-forward met inside a CDR-coded run by its CDR code like any
  other word. LOD2's list region gives the spec-role walk's 19,508
  objects either way; state the rule from STRUCTURE-INFO's list loop
  (spec role).
- [Low] src/core/objects.c: hardening beyond the stated rules. The
  body-forward rule skips the words below its header-forward unchecked,
  so a far-pointing body-forward swallows objects (require each skipped
  word to be a DTP-BODY-FORWARD to the same target). A first-word array
  header with ARRAY-LEADER-BIT set means a misaligned walk. The area table
  is bounded by its length, not its used words.
- [Low] src/core/objects.c, tools/lm/census.c: the census repeats
  `lm_obj_size`'s representation dispatch to tell list from structure
  (give `lm_obj_region_t` the kind); `LM_BAND_*_REGION` and the area
  numbers of the region tables are not tied by a static assert;
  `lm_obj_rule_t.boxed` has no C reader; the kinds share the `LM_OBJ_`
  prefix with the errors (`LM_OBJ_KIND_*` would read better).
- [Low] tools/lib/lm/gen/objects_table.rb: the region-list area numbers
  are not range-checked or checked against layout.json; a missing
  `strings.array_type` is refused only because the first array type is
  illegal. Tests lack refusals of `elements_per_q` 0, a missing
  or duplicate size entry, a wide end bit and bad constants, and unit
  cases for a leader before a long-length array and a body-forward to
  itself; no integration test prints a truncated or unreadable print
  name.
- [Medium] tools/lib/lm/profile/objects.rb: three `objects` values are
  asserted from the cited microcode, not checked: `forward_words`, each
  array target's boxed or unboxed `words` (read the destination register,
  M-3 or M-4, of the target's block), and that each target's packing
  agrees with `ARRAY-ELEMENTS-PER-Q` (check the rounding constant and
  shift). The extractor also does not compare each dispatch's width with
  its field, refuse a `P-BIT` target (a call), or refuse an array entry
  with a target but no type name. Its `values` mixes
  checks and reads in one `case`, and the array targets are listed in
  three places (`KINDS`, `UNBOXED_ARRAYS`, `BOXED_ARRAY_TARGETS`).
- [Medium] profiles/100/objects.json: `array_types[].elements_per_q` and
  `strings.elements_per_q` repeat word.json's `array_elements_per_q`, and
  `fixed_areas` repeats what layout.json and disk.json give; cite or
  cross-check one source. tools/object-walk copies `band_bytes` from
  tools/band-decode; move it into tools/lib/lm.
- [Low] tools/object-walk: a region's used words (free pointer) are not
  checked against REGION-LENGTH, so a hostile free pointer walks into the
  next region (reads stay bounded by the band). The end-of-chain area
  number `regions_of` enforces is cited only in README prose (MAKE-AREA);
  add it as a site.
- [Low] tools/lib/lm/objects.rb: `Layout#size_of` returns a merged hash
  (size entry, `name`, dispatch `entry`); a small Data value would say
  which key comes from where, and `Item#kind` mixes size kinds with
  header-type names. Tests lack an empty leader, a leader not followed by
  an array header, an instance of size 0, a long-length print name and a
  CDR-NORMAL tail that is no list.
- [Medium] src/core/objects.c: `lm_obj_region` reads the region tables
  itself (table addresses, pointer, space-type and representation fields)
  beside src/image/band.c, which validates the same tables. Have both read
  one region-table accessor, so the census walks only regions the decoder
  vouched for. (Both already accept a region's extent by one rule,
  `lm_band_region_extent_valid`.)
- [Low] tools/lib/lm/gen/fef_layout.rb: `adl_walk_block` does not check
  that the name code and init codes fit their fields.
- [Low] tools/lib/lm/decode_tables.rb `name`, tools/lib/lm/gen/objects_table.rb
  `constants`: private helpers of `extend self` modules that hide
  `Module#name` and `Module#constants`, so `LM::DecodeTables.name` and
  `LM::Gen::ObjectsTable.constants` raise `NoMethodError`; rename them
  (for example `entry_name`, `define_lines`).
- [Low] tools/lib/lm/gen/emit.rb `check_unique`: the shared helper builds
  in the word table's header guard (`LM_WORD_TABLE_H`), and `fef_layout.rb`
  passes its own guard through a dummy block; take the guard as a keyword
  (`guard:`). Also in tools/lib/lm/gen: double blank lines left in
  `word_table.rb` where helpers moved out; `FefLayout#field_defines`
  shares a name with `Emit`'s but emits different defines; three
  `c_string` helpers (catalog_rows, fef_layout, transport_table) apply
  three escaping rules: pick one and move it into `Emit`.
- [Low] tools/lm/census.c: the census decodes each counted halfword alone,
  as the catalog does, so an AREFI word with an extended address is
  counted under register 0's row (the decoder takes its register from the
  second halfword). None occurs in LOD2 (no word is in other than one
  row), but the rule should read the first halfword's register.
- [Medium] tools/lib/lm/profile/fef.rb: `adl_location`'s checks do not
  test what tells entries from words. `adl_walk` checks that each
  counter step follows an entry read, not that the name and init skips
  advance the pointer without a step; and `adl_count` cites the first
  counter step in QLP-A-D-L, not that the init-data branch has none.
  `writes?` sees only items whose first element is the destination list.
- [Medium] tools/lib/lm/profile/fef.rb: `fast_fef` names its witnesses
  (two storage dispatch tables, the call microcode's `%%HEADER-TYPE-FIELD`
  reads, quoted names in LAP-MFEF) and misses others: the uc-arith.lisp
  header-type dispatches, reads under the data-field name
  `HEADER-TYPE-FIELD`, LAP-MFEF's unquoted QFASL header type and the
  compile-to-core allocation in qclap.lisp. A name census (no release
  file but the constants file and its patch names a fast-FEF type or
  field) would replace them and hold by construction.
- [Low] src/isa/decode.c: an AREFI word with displacement 0776 (register 7,
  k 62, such as `020776`) counts as two halfwords and takes its register
  and index from the second, so a stop report or a disassembly names it
  AR-1. The microcode runs AREFI-NEW from the first halfword alone
  (docs/instruction-contract.md 16.1), and the interpreter selects its row
  from `raw` (`arefi_row`), so it stops as the unused row. Whether the
  guest disassembler reads it as extended is unverified; settle that and
  make the decoder agree.
- [Low] src/isa/decode.c: misc numbers 128-143 decode as UNBIND with the
  disassembler's count, number - 127 (`operations`), while misc.json names
  number 128 `UNBIND-0`; the PDL-POP range agrees with its names
  (`POPPDL-0` at 144, count number - 144). Settle the UNBIND count with E2
  (the guest's DISASSEMBLE of an UNBIND) and the microcode trace.
- [Low] src/isa/decode.c: the decoder takes legality from the tables'
  names, so ND1 sub-opcode 0 (`ND1-UNUSED`), ND3 0 (`BIND-OBSOLETE?`),
  misc array references `UNUSED-AREFI-3`/`-7` and AREFI register 7
  (`UNUSED-AREFI`) decode legal, and the zero halfword decodes undefined
  although the microcode dispatches it as CALL. Confirm each against the
  microcode's dispatch in E2 and mark the ones that trap.
- [Low] tools/lib/lm/decode_tables.rb: SELF-MAP is marked unverified by
  a generator rule (a register-7 mode that rebases its index), not by a
  table status. Have the isa extractor mark the address_modes run
  unverified with a `confirm` (see the mapped-index item above) and copy
  that status instead.
- [Low] src/isa/decode.c: `lm_insn_format` differs from the guest's
  DISASSEMBLE text by design (register 4 shown as `QAQT|n` instead of the
  constant, `(none)`, the ` ; ` status marks, `#` misc numbers); E2's
  comparison must normalise these.
- [Low] src/isa/decode.c: `required_destinations` (isa.json) is not
  applied: a misc instruction with a destination its entry does not allow
  decodes legal. Decide in S2 whether the interpreter checks it.

### Build

- [Low] .github/workflows/ci.yml: `cargo install` compiles wasm-tools from
  source on every run. Download the release binary instead and check it
  against a SHA-256 recorded in the workflow.
- [Low] Makefile `check-repro`: both builds use the same checkout, host and
  user, so output that embeds the checkout path or host details passes.
  Build the second copy from a `git worktree` at another path, with a
  different `TZ` and umask.

### Core words

- [Low] tools/lib/lm/gen/word_table.rb: `lm_array_elements_per_q` and
  `lm_array_bits_per_element` hold 0 both where word.json has `null` and
  where it has no row, and the generator accepts a defined array type with
  no row (ART-ERROR has none). A dropped row thus becomes a silent 0 that a
  length computation may divide by. Require a row for every defined type
  except an explicitly named one, or emit a separate "has entry" table.

### Guest memory

- [Medium] src/core: `lm_area_number` and `lm_cons` (allocator contract
  12) and `lm_pager_representation` (pager contract 18) are specified,
  not implemented; instruction contract 19's rows and the nonlocal
  contract need them.
- [Medium] docs/stack-group-contract.md 13, docs/callee-contract.md 17:
  `lm_array_decode` (`GAHD1`) is named by both but owned by no
  contract; name it in the instruction contract's array rows.
- [Low] src/core/interp_internal.h `lm_pager_touch`: the comment says
  pager_stub.c holds it until the pager lands; the pager has landed and
  the stub is gone.
- [Low] tools/lm/fixture_set.c: the page hash table is read at
  A-V-PAGE-TABLE-AREA as a physical address and L is the frame of
  `LM_BAND_SYSTEM_COMMUNICATION_ADDRESS`, both on the identity of wired
  pages (design.md 4.3 at 52fa4de). Refuse a table or communication area above the
  view's wired size (`lm_fixture_view_t` `wired`, lm/wired.h).

- [Low] tools/lib/lm/profile/transport.rb: access kinds are the `ASSIGN`s
  of a transport or write-test dispatch; a site that adds its own I-ARG
  (the PDL-buffer dumper's write test adds bit 0) is not scanned, so such
  a site's effective I-ARG is not in the table. Scan every instruction
  naming an access kind or one of the tables, across the microcode files,
  and list or refuse each effective I-ARG.
- [Medium] src/core/mem.c `lm_mem_fetch_code`: the code fetch checks the PC
  against a `limit_pc` its caller supplies, while design 4.5 at 52fa4de bounds it
  against the FEF, so every caller must derive the limit correctly. Once
  the FEF reader (S1.6) exists, take the bound from a validated FEF instead.
- [Medium] src/core/mem.c `store_word`, design.md 4.5 at 52fa4de: the store routine
  is where a write to a `code` page drops compiled-code lookups and dirty
  state is recorded, but it sees only a physical address, while `code`
  lives on virtual `xlate` entries; a physical write would miss the
  invalidation. The pager and compiler need per-frame code and dirty state
  the routine can read.
- [Medium] src/core/op_page.c `lm_t0_op_physical_address`: stops for
  every direct address; contract 12.8 stops only for the A-memory window
  and, for an X-bus or Unibus address, reads the device and returns the
  address's bits 8-21 as the frame.
- [Medium] src/core/pager.c, include/lm/mem.h: the funnel has no forced
  write kind (contract 18, 19), so the transporter's
  `CHECK-PAGE-WRITE-FORCE` path of `lm_pager_fault` is unreachable; add it
  with the transporter.
- [Low] src/core/pager.c, include/lm/pager.h, src/dev/chaos.c
  `lm_pager_fault_needs_disk`: returns a bool, true on any lookup stop,
  an absent frame included, so the Chaos delivery stops `FAULT` "needs
  a disk transfer" without naming the frame, and neither the fixture
  builder's set E pass nor the lockstep test's absent-frame check sees
  it. Pager contract 18 makes it a pager operation that begins with the
  start step and returns the funnel's status, the answer in `&needs`;
  change it and its callers to propagate the status.
- [Low] src/core/pager.c `lm_pager_findcore`, `lm_pager_evict`,
  `lm_pager_create_frame`: their stops name page 0, not the frame or
  address argument.
- [Low] src/core/pager.c `findcore`: several emergency ager passes in one
  scan can make the running FEF's code page flushable and evict it; the
  refill then stops `LM_MEM_RUNNING_WORD` halfway through the swap-in.
  Check against the reference when a fixture reaches it.
- [Low] src/dev/disk.c `lm_t0_op_disk_op` and keyboard delivery: with the
  pager attached, a fault on a request word now runs the fault path;
  device contract 10 asks them to stop first where
  `lm_pager_fault_needs_disk` says the microcode may not swap.
- [Low] src/core/mem.c `lm_xlate_set`: a refusal for a bad `pht_entry`
  reports only the page and entry, the same as a bad entry.
- [Low] tools/lib/lm/gen/address_layout.rb: the `io.json` `windows` and
  `layout.json` `page_hash_table` status fields are not checked, so an
  unverified alias would be routed without a mark.
- [Low] tools/lib/lm/profile/transport.rb: the checks behind
  `direct_addresses` and `forward_addresses` are by name. `check_direct`
  trusts that a `transport` or `extra_pdl_check` outcome validates the
  map (derive the labels from `map_bits` and check each block dispatches
  through `D-GET-MAP-BITS` before its test); steps match symbols as a set,
  so operand order (the body-forward's SUB) and the final deposit that
  makes it modulo 2^25 are not checked; `check_fault_bits` does not tie
  the constant's register to the map write or bound it by the field;
  nothing checks that every `forward` kind has an address rule; only a
  `(LISP-BYTE f) MD` test counts as testing the word.
- [Medium] src/core/mem.c, design.md 4.5 and 8.1 at 52fa4de: three table outcomes stop
  with `LM_MEM_UNIMPLEMENTED` because they depend on state the tables do
  not describe: `self_reference` (every D-TRANSPORT read of a
  `DTP-SELF-REF-POINTER`, routine in flavor methods; the word decides
  `TRANS-SRP`, README transport `handlers`), `stack_closure_check`
  (every typed store of a `DTP-STACK-CLOSURE`) and `extra_pdl_check` (a
  stored pointer into an extra-PDL page). Old-space pointers stop with
  `LM_MEM_NEEDS_TRANSPORT` until the collector exists. The lockstep
  differential and E8 close the outcomes. The committed fixture
  call-54349 stops on `self_reference` at its boundary N (MOVE of
  FEF|20, data type 33 octal; pinned in
  tests/integration/test_lm_lockstep.rb).
- [Medium] src/core/mem.c `lookup`, include/lm/mem.h "Resident pages":
  the resident fill takes the oldspace and extra-PDL flags from the
  entry's second word, as the microcode's map reload does (layout.json
  `map_loads` `reload`). A meta-bit check on a page whose map is not
  loaded reads the region's bits instead (`GET-MAP-BITS`), which equal
  the entry's only through the swap-in copy (`PAGE-IN-GET-MAP-BITS`).
  The pager contract (docs/pager-contract.md 13) keeps the entry's bits
  for a fillable page and the region's for any other; close P2 there
  with a check over both S0.7 exports that every resident entry's meta
  bits 19 and 18 equal its region's map bits.
- [Low] src/core/mem.c `lm_mem_init`: called from inside a device handler
  it clears the guard that stops the handler's virtual accesses. Refuse it
  with `LM_MEM_UNSUPPORTED` while a handler runs.
- [Medium] src/core/mem.c `lm_mem_set_device`, src/core/a_memory.c: a
  typed write reads through a device whose installer declares its reads
  pure (`LM_DEVICE_READS_PURE`); the funnel trusts the declaration and
  does not stop a handler that writes from inside such a read. The one
  pure device, the A-memory window's, holds an `lm_t` pointer, with the
  rules that the machine must not move and that `lm_load` detaches it.
  Serving the A-memory window from storage the funnel owns in
  src/core/mem.c would remove the pointer, the detach and those rules,
  and leave the flag only if a second pure device appears.

### Boot

- [Medium] docs/microcode-engine.md H10 and `cadr.json` `HALT-CONS`
  (spec role): two halt rules with different stop points. The loaded
  halts are JUMPs with misc function 1 (H12 census), which usim executes
  and then halts on; H10 stops when `upc` reaches the address, one step
  earlier, so the reported micro-PC and SPC state differ from the oracle's.
  Choose the instruction rule and drop the address list, or define H10's
  stop as after the JUMP executes.
- [Medium] docs/boot-contract.md section 2 (spec role): every ILLOP
  condition is refused with `FAULT`, which src/image/boot.c applies to
  the pager's H stops during phase 5 too (they reach the run loop as
  `HALT`). Confirm the contract means the pager's halts as well.
- [Medium] src/image/boot.c phase 4: `lm_boot` marks `constants_known`,
  `nil_known` and `true_known` unconditionally, while `lm_load` takes a
  zero word as unknown; a microload whose `A-V-NIL` or `A-V-TRUE` is 0
  boots with that 0 as a known fact. Pick one rule for both loaders (the
  boot contract section 7 says only that the three values are set).
- [Medium] src/image/boot.c phase 3: `lm_boot` takes the microload's
  `A-LOWEST-DIRECT-VIRTUAL-ADDRESS` and Chaosnet transmit words (A 257,
  260) without the checks `lm_load` applies (lm/load.h), so `lm boot
  --state` can write an image that `lm run` refuses. Apply the same
  checks at boot (boot contract section 2, spec role).
- [Medium] src/image/save.c `save_a_memory` and src/image/load.c: the
  A-memory registers lm_load reads facts from and lm_save writes are two
  hand-kept lists, and tests/unit/test_save.c compares lm_t fields by
  hand; a fact added to one side round-trips as 0 unnoticed. Put the pair
  side by side (one register table both walk) and compare whole structs
  with a named exclusion set. The same table should give
  tools/lm/checkpoint.c `engine_a` its words: it restates lm_save's
  encoding of `A-DISK-OFFSET` and `A-DISK-MAXIMUM`.
- [Medium] src/host/: the browser host does not attach a loaded image's
  disk. `lm_load_disk` (include/lm/load.h) refuses an image naming a
  persistent overlay, and the IDNT digest is the release image's, not
  that image with the saved overlay applied (design 11.2); define how
  the host verifies its base and resumes its overlay's write generation.
- [Low] tools/lm/lockstep_main.c `lm_compare_main`: `lm compare` takes no
  `--disk`, so a compared run over a complete image stops at its first
  page-in. The oracle fixtures are partial and record no blocks, so no
  fixture comparison is affected.
- [Low] src/dev/disk.c `lm_disk_attach`, src/core/pager.c
  `lm_pager_attach`: that the paging partition lies inside the disk is
  checked only when the disk is attached after the declaration (the
  load's order); `lm_boot` attaches first and relies on the label
  reader's bound (src/image/disk.c). Check in both orders.
- [Low] tools/lm/lockstep_main.c `lm_print_stop`: a stop's funnel report
  prints its status's sentence but not `mem.name`, the sentence a nested
  stop recorded (src/core/pager_disk.c).
- [Low] tools/lm/boot.c `band_blocks`: the overlay sizing (1 + the
  current band's blocks) restates boot contract B3/B5 and lm_boot's band
  lookup; have lm/boot.h export the capacity a label needs.
- [Low] tools/lm/boot.c: `lm boot D --state D` replaces the input disk;
  refuse an OUT that is DISK (same st_dev and st_ino).
- [Low] tools/lm/state.c `lm_state_write_file`: a short write skips
  `close(fd)` and leaks the descriptor.
- [Low] tests/unit/test_boot.c: the shared builder's `boot_disk_` names
  left about two dozen lines past 80 columns; reflow them.
- [Low] src/image/boot.c B4: a page-image band (format word 0) stops
  `LM_STOP_UNIMPLEMENTED`, while `docs/boot-contract.md` P2 refuses only
  an incremental band and `docs/band-format.md` describes the page-image
  layout. Either expand page-image bands as band-format.md describes, or
  have the contract (spec role) state the stop.
- [Low] src/image/boot.c B2: a microload with a second main-memory section
  is refused; the contract names one section (frames 3-6) and is silent
  on more. Confirm what the PROM does with a second one.
- [Low] src/image/boot.c section 5: `A-DISK-RECALIBRATE-COUNT` := 2 is
  written untyped, as the pager writes the other meters; confirm against
  a usim export at boundary 1 that the CADR's word is untyped.
- [Low] src/image/boot.c: the microcode area's frame count (B2) and other
  fixed-area sizes are derived from the next area's origin rather than
  from `layout.json`'s area sizes; generate the sizes and use them.
- [Low] src/core/boot_entry.c B14: the stack-group leader indices
  (`SG-REGULAR-PDL` 1 to `SG-SPECIAL-PDL-LIMIT` 4) are written by hand
  from `profiles/100/sg.json`; generate them with the other layouts.
- [Low] src/image/boot.c B2: the microload walk is bounded by the
  partition's size only; a large partition of empty sections costs about
  a third of its words in iterations. Cap the section count.
- [Low] src/image/boot.c readability: the wired-range test in B8 spells
  `r < LM_AREA_ORIGIN_REGION_GC_POINTER` as a sum; B5 bounds a region
  number by `LM_PAGE_SIZE` where the region-table size is meant; section
  2's overlap test uses `LM_BAND_LOW_PAGES` for "blocks 0-2"; B4 reads the
  band header twice (decoder, then the raw format word); `copy_ranges`
  (boot) and `load_a_memory` (load.c) fill `a_memory` from different sets
  without saying why; and A-memory words have two generated name
  families (`LM_A_MEM_*` decimal in address_layout.h, `LM_AM_*` octal in
  state_layout.h). Drop one family; rename
  `ALLOCATOR_SYS_COM_WORDS` (tools/lib/lm/gen/address_layout.rb), which
  now holds the boot's words too.
- [Low] src/core/boot_entry.c B16: the FEF's header word is read for its
  `%%FEFH-PC` without checking its data type (the contract checks only
  `A-INITIAL-FEF`'s); a non-header word gives some PC, which the first
  fetch bounds. Have the contract say whether the CADR checks it.

### State image

- [Medium] include/lm/state_image.h, src/image/state_image.c: `lm_state_image_t`
  embeds the whole DEVS record, TV memory included (about 136 KiB), so the
  writer's read-back image is a non-reentrant static, the image is zeroed
  in place, and every holder keeps it off a small stack (the Wasm build's
  `-Wframe-larger-than` enforces the last). The TV memory takes any value,
  so it could travel like frames and blocks, through the sink and source,
  leaving about 1 KiB of record in the image and none of those rules.
- [Low] tools/lm/fixture_set.c `lm_fixture_partial_image`: a fixture cut
  from an export that carries DEVS keeps the record, 132 KiB of reference
  TV memory per entry and exit image; decide whether fixtures drop it
  (docs/fixtures.md) before the usim fork writes DEVS.
- [Low] profiles/100/evidence/S0.7.md: both version 2 exports have
  `ap == ipmark == sp`, so no oracle image checks an `ipmark` distinct
  from `ap`; add an export at a boundary with an open call block.
- [Medium] src/image/state_image.c, disk layer: absent disk blocks of a
  partial state image. `lm_state_store_sink` loads frames only; the
  runtime has no disk layer to take the DISK section's blocks. When it
  lands, a partial image's unrecorded blocks are absent and a transfer,
  read or write, that touches one stops with `FAULT` naming the block
  (docs/state-contract.md 6.2), as an absent frame does with
  `LM_MEM_ABSENT`.
- [Medium] src/core/interp.c `fetch_at_boundary`, docs/lockstep.md 11:
  the boundary fetch is unbounded, as the CADR's is, so code that runs
  off the end of its FEF onto a page that is not resident stops at the
  boundary with the fetch's page fault (UNIMPLEMENTED) rather than
  `step()`'s `CODE_BOUND` (FAULT), and with a pager the page past the FEF
  is paged in first (a device page is read). Only a broken image or frame
  gets there (`restore_caller` takes the exit pc unbounded). Decide
  whether the boundary fetch should refuse a pc past the FEF's limit
  without opening the FEF, for example from the limit `step()` last read.
- [Low] docs/state-contract.md 4: check over both S0.7 exports that every
  page hash table entry with map status 5 (PDL buffer) lies in a region
  whose region bits hold status 5; the contract's word-for-word
  comparison of those entries rests on it.
- [Low] docs/state-contract.md D5: `A-TV-CLOCK-COUNTER` and
  `A-DISK-IDLE-TIME` are zero in both S0.7 exports, although the 60 Hz
  handler updates them; find out whether the reference runs that path.
- [Low] src/image/load.c `localp_derived`: the derivation takes the
  frame from MACH `ap` and the index from A-memory M-AP without checking
  that they name the same frame; with `A-PDL-BUFFER-VIRTUAL-ADDRESS` and
  `A-PDL-BUFFER-HEAD` (A 431, 432) in the table, the loader could convert
  `A-LOCALP` to a virtual address and compare it directly. All 40 s011
  fixture images derive it equal.

### Interpreter

- [Medium] profiles/100/cadr.json, `m_sources` 13 and 22: `MCR1` reads
  reserved functional source 13 at control-store address 8541 and 22 at
  8645 (profiles/100/evidence/H12.md). Specify what the hardware reads
  (H2 vectors), and whether either word executes (T0 counter), before the
  gate that runs past them; until then T0 stops there.
- [Medium] profiles/100/cadr.json, `misc_functions` 1 (HALT-CONS): the
  PROM (15 words) and `MCR1` (addresses 0, 19 `ILLOP` and 112 `XHALT`)
  carry it in JUMP words, so the halt behaviour must be specified with
  H10 before the PROM boot gate (S3.4).
- [Medium] docs/state-contract.md D7, docs/boot-contract.md 7: the
  local-block pointer (`A-LOCALP`) is read not only by `LOCAL` operands
  but, for example, by stack closures (`uc-stack-closure` 328-619), the
  transporter's `TRANS-SRP-MAP-LEADER` (`uc-transporter` 196),
  `QMEX1-COPY` (`uc-call-return` 869, 877) and `QVMALCL`
  (`uc-macrocode` 338); `grep -n A-LOCALP sys/ucadr/*.lisp` lists all. The contracts state the `localp_known`
  check only for `LOCAL` operands, so each other consumer must remember
  it. Specify one accessor for the local-block pointer that checks
  `localp_known` and stops with a report when it is clear, and route
  every use through it, so the boot's unknown value cannot leak by
  construction.
- [Medium] docs/stack-group-contract.md 3, 7.4, 12: pending continuation
  tokens reach a leave only as an argument every caller must pass
  (`lm_sg_leave`, `lm_sg_call`), so a caller that forgets one loses a
  delivery silently. Hold one pending-continuation stack in `lm_t`,
  mirroring the micro-stack (misc dispatch pushes, every leave saves all
  of it, entry and return push, the boundary asserts it empty), so the
  property holds by construction; revise the interfaces before S3.7
  implementation.
- [Low] docs/stack-group-contract.md review residue: 5 step 3 should
  read the saved block by the TRANSPORT-AC typed read (an old-space
  SG-AC-T or previous group is transported by the CADR); 8.4 step 2 and
  8.3 step 1 (`r` above 77) are stricter than the CADR and should be
  labelled divergences; 7.3 should stop on non-empty pending tokens; 7.2
  wording should allow Lisp-edited top frames (PROCESS :INTERRUPT);
  section 11 should re-check sp/sb/ap/ipmark against the arrays at leave
  and check the whole leader range of `g` before any write; section 10
  should order the boundary vtime advance against lm_sb_take, note that
  a switch that page-faults advances virtual time, and that a loaded
  image with sb_request set now waits one instruction (SG1).
- [Medium] src/image/load.c `localp_derived`, docs/fixtures.md set E:
  `lm_load` peeks the entry state at `ap - 1` with `lm_mem_peek`, which
  meets an absent frame without a report and leaves `localp_known` clear.
  When ap is at a page's first word that page lies below S, so the
  builder's engine pass ends on the D7 stop of the first LOCAL operand
  instead of adding the frame. Make the derivation's read name an absent
  frame (refuse the load with `LM_MEM_ABSENT`) so set E gains it.
- [Low] tools/lm/fixture_set.c, docs/fixtures.md 3: set E covers what
  the T rules for instruction N and the running FEF's open, and the entry
  half of P, add for the engine; decide which stay as refusals with
  precise messages and delete the rest (with the `add_fef` item below).
- [Medium] tools/lm/fixture_set.c `add_fef`, docs/fixtures.md row T: the
  frame-set builder models the engine's boundary read of the running FEF
  as `lm_fef_open` (header, last word and ADL), but the interpreter reads
  only `lm_fef_open_code` (header, length, last and start-PC words) at
  each instruction. The builder adds frames no engine reads, and refuses a
  window whose running FEF's ADL lies in a frame the image lacks. Switch
  it to `lm_fef_open_code`, update the docs, and rebuild the committed
  fixtures (a step that needs the reference traces) or confirm they come
  out byte-identical.
- [Low] src/isa/fef.c, src/core/op_call.c: `lm_fef_open` walks the ADL
  of a FEF with NO-ADL set and FAST-ARG clear, because entry by the ADL
  (14.6) reads it. A LOD2 FEF of that kind whose ADL fields fail the walk
  would stop on activation and, as `restore_caller` opens the caller with
  `lm_fef_open` (14.8 step 9), on every return into it, a read the CADR
  does not make on return. `lm census` on LOD2 still decodes all 17707
  FEFs and `check-release-disk` passes, so no System 100 FEF is refused;
  ask the spec role whether 14.8 step 9 should check only the code bounds
  (`lm_fef_open_code`), which every instruction re-checks anyway.
- [Low] src/core/interp.c `open_code`: the code bounds are re-read from
  the FEF for each instruction (four raw reads, one of them the FEF's last
  word, perhaps on another page). Once a pager is modelled these are
  memory touches the reference does not make; cache the bounds behind the
  running-word guard's kind of physical watch if the lockstep shows a
  difference.

- [Medium] src/image/load.c (`lm_load`): the PDL bounds `A-QLPDLO`,
  `A-QLPDLH`, `A-QLBNDO`, `A-QLBNDH` and `A-QLBNDRH` come from the image's
  A-memory, checked only for order, the paged space and the frame
  pointers (lm_run's entry check), so a crafted image can set a limit
  past its stack group's array and let pushes and the leave's micro-stack
  block write past it (inside guest memory). Derive them from A 46 as
  docs/stack-group-contract.md 5 step 2 does (boot_entry.c `pdl_bounds`
  already does for B14) and refuse an image whose words disagree,
  accepting `A-QLBNDH` equal to `A-QLBNDRH` (a trap raises it). Open:
  whether the load's reads may fault (no disk is attached at
  load) or must peek, and whether an image whose stack-group pages are
  not resident is refused or loaded unverified; every synthetic test
  image (test_load.c, test_save.c, test_lm_fixture.rb, the state-image
  seeds) then needs a stack group. The bound is origin + min(length,
  limit) for both PDLs, the rule of boot contract B14 and stack-group
  contract 5 step 2 (uc-stack-groups 186-188, 200-204).
- [Medium] include/lm/interp.h `lm_t`: `pdl_origin` and `pdl_limit` (and the special PDL's three bounds) are a
  cache of the current stack group's PDL bounds (A-QLPDLO, A-QLPDLH) that
  every caller making a stack group current must refresh (boot, state
  restore, stack-group switch, trap entry); a missed refresh gives wrong
  D6 or Q1 stops. Derive them in one place from `%CURRENT-STACK-GROUP`
  (`lm_run` at entry and the switch operation) when the stack-group
  layout is in the core (S3.1, S3.7).
- [Low] src/core/interp.c: the stop report's `row` is NULL for an
  instruction with no handler, because the catalog's row table and the
  matcher are the `lm` tool's (`tools/lm/catalog_rows.h`,
  `tools/lm/census.c`). Move them into the core so every report names its
  row, as design 6 at 52fa4de says; until then a host maps `op` to the row (`lm run`
  and `lm compare` do, through `lm_catalog_row`).
- [Medium] tests/unit/test_lockstep.c, docs/lockstep.md 10: the synthetic
  fixture of section 10 is not written, so the X6 (free frame) and X8
  (word above sp) predicates of `tools/lm/checkpoint.c`, the gate case (a
  seeded entry word located to its instruction), `lm trace --full` with a
  seeded entry, a partial fixture missing a frame, the checkpoint-above-M
  refusal and a tick due through `lm` have no test.
- [Low] tools/lib/lm/fixture_run.rb `size_problems`: the run's size
  budget globs `**/*`, which skips dotfiles; count every regular file.
  Reads stay bounded per file (`read_bounded`, the line-limited trace
  reader), so this is a budget gap, not a memory one.
- [Medium] body-56610: SET-NIL FEF|7 stops `UNIMPLEMENTED` with "outcome
  needs state the tables lack" at 16077114 under `lm compare`; find which
  table fact the store needs.
- [Low] src/core/interp.c `read_code_word`: the FEF reader refuses the
  direct windows but cannot see a device entry inside the paged space
  (xlate is private to `src/core/mem.c`), so a running function placed on
  a device page would have its header read through the device handler.
  Give the funnel a side-effect-free read the FEF reader can use.
- [Medium] src/core/op_list.c, src/core/op_misc.c, src/core/op_bind.c,
  src/core/op_array.c, src/core/op_arith.c, src/core/op_equal.c,
  src/core/op_plist.c: a trap inside the walks of section 20 (20.8: the
  step to resume, the rest of the walk, NTH's pending CAR step, `M-A`,
  `M-B`, `M-D`, `M-E`, `M-S`, `M-1`, `M-I`), a trap
  inside CADDR, CADDDR, CAAAR to CDDDR, LENGTH, MEMQ, %P-CONTENTS-OFFSET, a
  bind's `PDL-OVERFLOW SPECIAL`, an array, leader or instance row, section
  18 part A's `\`, LSH, `*BOOLE` and `%LOGDPB`, `%STRING-EQUAL` or
  `INTERNAL-CHAR-EQUAL` stops without the continuation
  of docs/instruction-contract.md 12.2, 15.8, 16.12, 17.10 and 18.A9: the live
  values (`M-A` the argument; `M-B`, `M-C`, `M-D` of MEMQ; `M-B` and `VMA`
  of %P-CONTENTS-OFFSET; a bind's `L`, old word and new value, and entry's
  S-V pointer and slot; the array rows' `M-A`, `M-B`, `M-E`, `M-Q`, `M-S`,
  the instance rows' `M-1`, `M-2` and the SET value; `\`'s `M-C`, `M-I`
  and `M-2`, LSH's `M-K`, `*BOOLE`'s `M-A` and `M-S`, `%LOGDPB`'s `M-2`,
  `M-K` and `M-E`, where the stop report carries only `M-1`;
  `%STRING-EQUAL`'s `M-J`, `M-Q`, `M-A`; `INTERNAL-CHAR-EQUAL`'s `M-1`;
  the TV rows' `M-A`, `M-C`, `M-T`, `M-I`, `M-J`, and %DRAW-RECTANGLE's
  `M-E`, `M-B`, `M-C`, `M-K` at TV-ERASE-OFF-SCREEN, the screen
  array's displaced-setup registers, %XBUS-WRITE's transported `M-I` at
  13301 and %XBUS-READ's overflow-cons registers, 21.9; the
  higher-context walk's `M-1`, `M-C` and `VMA`, callee contract 4.3) stay
  in host locals, and
  in the list rows the transport trap's two pushed words (and in LENGTH
  the count's push) overwrite
  the popped argument slots, so they cannot be recovered from the PDL.
  With the S3 trap package, make the continuation (entry, resume point
  as tokens of design 5.4 at 52fa4de, kept registers; docs/instruction-contract.md
  3.1) a required argument of `lm_t0_trap`, `lm_t0_read_typed` and
  every helper that calls them, so no trap site can omit it: the
  declarations in src/core/interp_internal.h (`lm_t0_trap`,
  `lm_t0_read_typed`) take none, so a binding-overflow caller compiles
  without one; the
  interpreter's trap sites name no continuation (state contract D1, contract U10). The
  traps inside EQUAL's routine and `PUSH-CDR-IF-CAR-EQUAL` (17.10, a
  saved token block) are marked only by their report text, with
  `stop.trap` set as for a plain trap; their continuation carries their
  token list.
- [Low] src/core/op_array.c `lm_t0_op_set_instance_ref`: the
  `TRANSPORT-WRITE` read of the slot passes the slot locative as `t`;
  on the CADR `M-T` is the value there (docs/instruction-contract.md
  16.12), which a stop report on that read (halt or `UNIMPLEMENTED`)
  shows. The read cannot `TRANS-TRAP`.
- [Low] src/core/op_bind.c: a bind or unbind of a cell in the IO or
  Unibus window reads the device (step A's typed read, the unbind's raw
  read for the CDR code) and writes it by a raw write, which the typed
  write refuses for a device; a bind that then traps or stops has had
  the read's side effect. Section 15 states only the A-memory window;
  settle in the contract whether such a cell binds or stops.
- [Low] src/core/op_bind.c `push_record`: qbbfl is set before the
  record's writes (15.4 B2 then B3), so a write-test stop on the lower
  word (U5) leaves qbbfl set with no record. Revisit with S3's copy.
- [Low] src/core/op_list.c `SYMBOL_PLIST_CELL`: the symbol's
  property-list cell offset (3) comes from the contract's prose (12.4),
  not a generated profile fact; generate it once the objects table
  carries the symbol layout.
- [Low] src/core/op_pdl.c `make_stack_list`: a funnel stop on one of
  the CDR-code rewrites (a PDL word the row has just read) leaves the
  words before it rewritten, short of 19.11's state at the start. It
  needs a write to fail where the read succeeded; restore the words if
  one ever can.
- [Medium] src/core interpreter: each handler that changes state before
  a later stop restores its own part of the start state (LENGTH and
  %SPREAD through `lm_t0_rewind`, SHRINK-PDL-SAVE-TOP also ipmark), so
  the rule of 13.9 and 19.11 holds only as far as each handler's list
  goes. Restoring sp, t and ipmark in the run loop on every non-trap
  stop would make it hold by construction, but POPPDL's stop (12.12)
  leaves sp lowered; reconcile the two stop rules first.
- [Medium] docs/callee-contract.md 11: lexpr and fexpr entry through
  the ADL (`QREW1`, `QBNDL2-NOT-REST`, `QBRA`, uc-call-return
  2405-2510) stops `UNIMPLEMENTED`; specify it.
- [Medium] docs/callee-contract.md 12.4, CE10; docs/numbers-contract.md
  6.5, NU7: `INTERNAL-APPLY`'s traps in its descriptor walk and spread,
  and `SETE-1+`/`SETE-1-` of an out-kind operand, stop instead of
  trapping or calling out until the reference experiments named there
  run; then specify their continuations.
- [Medium] docs/callee-contract.md 12.3 step 2: the micro leave's 1365
  `PDL-OVERFLOW SPECIAL` trap has no stated continuation. On the CADR
  `MLLV` has popped its own return (the dispatch target) into `M-2`
  before the check, and the block then holds the caller's tokens
  (`INTERNAL-APPLY`'s `e` and 3116, numbers 6.5's list, EQUAL's and the
  throw action's); a proceed resumes at key+1 and needs `M-2`. Name the
  tokens and `M-2` as the kept register (instruction contract 3.1 item
  3), or stop there as CE10 does.
- [Low] design.md 5.4 at 52fa4de: "a block word ... the return address of a
  microinstruction that pushed the micro-stack" and the closed set's
  third part omit the misc destination targets (444, 665, 1530) and
  the tokens pushed by name (`M-T-TO-CPDL`, `POP-PP-J`) that
  `ucode.json` `continuation_tokens` lists; reword the set.
- [Low] docs/numbers-contract.md 6.5: the `SETE-1+` stop paragraph sits
  inside the support-vector paragraph; move the vector sentences before
  it.
- [Medium] docs/callee-contract.md 4.2: the stack-closure copies
  (`STACK-CLOSURE-DISCONNECT`, `-UNSHARE`, `-DISCONNECT-FIRST`, the
  return copy `STACK-CLOSURE-RETURN-TRAP` and `QMEX1-COPY` of 14.8 step
  5, the same copy at a multiple-value offer, nonlocal contract 6.2 step
  1, and the typed write's stack-closure check) allocate and are not
  specified; assign them with the allocator contract. The runtime's
  stops for the two return copies (src/core/op_call.c, 14.8 step 5;
  src/core/op_nonlocal.c, 6.2 step 1) name S3.5; name the stack-closure
  copy instead, as the contracts do.
- [Medium] src/core/op_callee.c, callee contract 3 step 1: `QME1`
  compares `u` with the pointer field of `A-AMCENT` and traps
  `MICRO-CODE-ENTRY-OUT-OF-RANGE` from the count up. The runtime stops
  where the pointer-field and whole-word readings differ; trap there
  instead, with a test of a `u` at the count.
- [Medium] docs/callee-contract.md 12.2, src/core/op_call.c
  `restore_caller`: a return to `D-MICRO` into a frame whose slot holds
  no FEF stops, as 12.2 says for every code but `D-RETURN`. A routine run
  by a microcode entry (EQUAL through its U-entry, 17.7) that calls
  `lm_ucall` without the `D-RETURN` form is resumed exactly so, and its
  continuation never reads the macro PC. Specify `D-MICRO` there (resume
  the tokens, `fef` and `pc` not restored) before such a routine is
  marked callable; its `run_u_entry` check (ap below s afterwards) also
  needs the pending activation of `lm_ucall` then.
- [Medium] src/core/op_call.c `lm_t0_activate`, src/core/op_ucall.c:
  inside the activation loop a request is deferred, outside it runs at
  once, so `lm_t0_ucall` from a misc instruction (EQUAL, INTERNAL-APPLY)
  runs a microcode-entry callee nested in the routine's host frame,
  where callee contract 12.3 says it runs from the run loop's dispatch;
  and deferral is sound only while every requester is the last step of
  its callers (an enumeration). Make a pending activation one more
  continuation that `step()` drains with the tokens, so
  `lm_t0_activate` always records and `vm->activating` goes, before the
  first instruction routine calls `lm_t0_ucall`.
- [Low] src/core/interp.c `lm_run`: a stop or trap inside an instruction
  can leave continuations pending (`vm->tokens`, e.g. the micro leave's
  `PDL-OVERFLOW` trap); a resumed run clears them silently. The trap
  package saves them as the trap's block (instruction contract 17.14);
  until then refuse to resume with tokens pending.
- [Low] src/core/op_ucall.c, tests/unit/test_callee.c: `special_read` and
  `special_write` also access the regular PDL's call and exit states
  (rename, pass the message); "no leave" is a bare 0 beside `leave_t`
  (add `LEAVE_NONE`); untested: a block past 32 words, the pending-list
  cap, the `lm_t0_ucall` faults, the micro leave with
  TAIL-RECURSION-FLAG set and after a symbol's cell read, a QMDDR token
  run, 12.2 with a saved block, section 9 by redispatch. The D-LAST chain
  test (60 blocks) passes the removed 64-run bound too: one frame's
  8-bit delta field holds at most 63 four-word blocks.
- [Medium] docs/instruction-contract.md 14.8 steps 9-10: the step-9
  micro-stack stop and the code-4 row still say "stop naming S3.5";
  callee contract 12.3 now restores the block (`QMMPOP`, stack-group
  contract 5 step 8) and runs the tokens, and the runtime stops only for
  `D-MICRO` with nothing pending. Align 14.8's text.
- [Medium] src/core/interp.c `callable_misc`: only eight misc rows are
  marked callable as microcode-entry functions; audit the remaining
  handlers row by row (one delivery through `lm_t0_deliver`, no
  activation, call block, extra push or pc rewind such as MEMQ's
  unbounded stop, op_list.c) and mark those that qualify.
- [Medium] src/core/interp.c `lm_t0_misc_apply`: microcode entries whose
  misc row has no handler or no argument count stop, so `(FUNCALL #'CAR
  X)` (section 15's first fixture) stops at misc 162 (`CAR`, no catalog
  row: the compiler emits `QICAR`), and a rest-argument row (`LIST`,
  `AREF`) stops for want of a count; `*CATCH` (entry 0) is special-cased
  to exactly two arguments (nonlocal contract 5 pops two), and another
  count its args-info allows stops. Specify the misc-only CXR rows and
  how a rest-argument row takes `k` (allocator contract 9 for `LIST`),
  then implement them and fold `*CATCH` into that rule.
- [Low] docs/callee-contract.md 11: a lexpr call with `r` = 0 (LCTYP set,
  no rest list) reaches the fast path with `sp_n` = -1, where the CADR
  takes the CAR of the function word; state it or stop on it. Also
  confirm whether any System 100 microcode entry has min < max in its
  args-info (`lm_misc_apply`'s count, section 3 step 9).
- [Low] docs/callee-contract.md 4.2: E3 covers only an argument in the
  closure specification; add a worked example with a local (bit 24).
- [Low] docs/callee-contract.md 6: the instance-descriptor offsets
  (`%INSTANCE-DESCRIPTOR-BINDINGS` 3 to `-MAPPING-TABLE-ALIST` 6, qcom
  1354-1390), the support-vector indexes (uc-parameters 182-191) and
  `%HASH-TABLE-MODULUS` come from the contract's prose; generate them
  into a profile table.
- [Medium] src/core/op_call.c `bind_slot`: a trap from `lm_t0_bind_entry`
  during a FEF entry (`PDL-OVERFLOW SPECIAL`, or a transport trap, which
  pushes two words onto the half-built frame) stops as a pending guest
  trap while `ap` is the callee's, `fef` and `pc` the caller's, the entry
  state unwritten and the ADL walk's cursors (`i`, `d`, `n`, `l`, `sv`,
  the error flags) only in host locals; a CALL-TRAP likewise drops the
  error flags 14.7 says survive it. Until the S3 trap package carries the
  entry's continuation, treat such a trap as the CU8 stop (no pushes) or
  extend contract 14.10 and 15.9 to name what the continuation holds.
- [Low] docs/instruction-contract.md 14.6 `QBOPT3`: src/core/op_call.c
  `adl_bind_current` reads an absent special optional's current value as
  one typed read of its S-V slot by TRANSPORT-NO-TRAP (15.9's "through
  its S-V slot"), the transport following the value cell pointer. The
  contract does not spell the reads out; the spec role confirms this
  reading or writes the steps, which differ when the slot holds no EVCP.
- [Medium] tests/unit/test_call.c: the S2.7 exit criterion (plan.md:
  recursive and nested calls match the reference trace) is not yet
  checked; the call windows among the S0.11 fixtures
  (tests/fixtures/100/s011/call-*) need a fixture run against T0.
- [Low] tests/unit/test_call.c: no test yet for phase-A OPT entries that
  skip an init word, too many arguments through FREE or INTERNAL,
  `FEF-INI-EFF-ADR` registers 4 and 6 and the 8-bit register 0-3 offset,
  the CU8 stop, the FEF-length stop of `fef_word`, a cleared S-V bitmap
  active bit, the exit-PC range stop and a `%LP-FEF` slot that differs
  from `fef`, metering at the return, and more than 77 arguments (CU5).

### Devices

- [Medium] include/lm/boot.h, src/image/boot.c: design 11.2's (at 52fa4de)
  `lm_boot_config_t` carries the saved overlay's `write_generation`; the
  boot attaches the disk with 0, so a browser checkpoint's generation
  check (design 11.5 at 52fa4de) could match a different session's disk state.
- [Medium] src/dev/disk.c, docs/device-contract.md 9: design 10.2's
  write-behind persistence needs the overlay blocks written since the
  host's last pass (a dirty mark a write sets and the host clears between
  slices); neither the device contract's interfaces nor the disk layer
  have one. Specify and add it with the browser host.
- [Medium] src/dev/disk.c `move_page`: a physical access that stops in
  the middle of a page (an absent frame of a partial store, the running
  word guard) leaves that page partly moved; contract 2.4 allows a stop
  only between pages. Check the page's frame before moving it.
- [Low] docs/device-contract.md 2.4: "a list of more than 177777 CCWs
  stops before CCW 200000" is ambiguous by one; src/dev/disk.c stops
  before CCW index 200000 (so 200000 CCWs complete). Settle the wording
  and add a test at the limit.
- [Low] src/dev/devices.c `AVAR_TV_CLOCK_RATE` is written as
  `LM_WINDOW_BASE + 120` from profiles/100/state.json; have
  tools/gen-interp-layout emit `LM_AVAR_TV_CLOCK_RATE` instead.
- [Low] docs/device-contract.md 5.3 (specification role): confirm that
  `%BEEP`'s end test compares the difference from t0, not the raw low
  32 bits of the clock; with the latter it ends early once vtime's low
  32 bits cross 2^31.

## Security residuals

- [Medium] reference: plan S0.2's "boot reproduced on a second checkout"
  needs the usim fork to be reachable from another machine; it has no
  public URL yet (`reference/usim.pin`).
- [High] src/core/mem.c, interp.c, interp_internal.h, op_list.c,
  op_misc.c, op_store.c, op_equal.c, op_array.c, op_plist.c, op_call.c,
  op_tv.c, numbers.c, pager.c, boot_entry.c, src/dev;
  docs/instruction-contract.md 3.2: replace the per-routine step
  counts with the one work budget of 3.2. The funnel keeps two per-unit
  counts, both set to 0 when the run loop's dispatcher, T1's code or the
  host interface's wrapper opens a unit (`lm_mem_work_begin`/`_end`):
  each instruction, `lm_sb_take`, the tick, each event delivery, the
  Chaosnet service, `lm_boot` and each host call; an access with no unit
  open returns `LM_MEM_NO_UNIT` and stops `FAULT`. The work count: one
  per word a virtual access reads or writes, once when it succeeds, and,
  through a new `lm_mem_charge`, one per CAR, CDR and CAR-and-CDR step,
  per `%DRAW-CHAR` row (21.7 step 7) and per page `%DISK-OP` moves; past
  L = 2^24 - 1 a new `LM_MEM_WORK_LIMIT` with no effect. The service
  count: one per `xlate` fill, charged at the funnel's one fill path, and
  one per pager operation, charged in the pager's shared start step,
  through `lm_mem_charge_service`; past S = 2^17 a new
  `LM_MEM_SERVICE_LIMIT`. Both stops are terminal: `lm_t0_mem_stop` and
  the boundary steps report them as 3.2 says (the row, `pc` and `sp` at
  the unit's start, the refused address, charge or service) and leave
  the state as at the refused access. The stop record marks a limit
  stop, and the shared rewind of the `op_plist.c ... op_pdl.c` item
  skips it, so the per-file rewinds keyed on `stop.trap == NULL`
  (LENGTH, `%SPREAD`, SHRINK-PDL-SAVE-TOP, the stores, EQUAL, the bus
  and plist rows) must go through that helper first; the state image
  writer refuses a machine stopped at a limit. The fill charge sits in
  mem.c's one table lookup (`lookup()`, used by the access fill and
  `map_flags`); `lm_mem_peek` gets a search that charges nothing.
  Host inspection and stop reports read through a new `lm_mem_peek`
  (resident pages only, no pager, no count). T1's inlined hit paths add
  to the count and leave to the funnel when count + words would pass L.
  Delete: MEMQ's, LENGTH's and ASSQ's link counts (`LIST_MAX_LINKS`),
  EQUAL's step count (17.4), the indirect walk's link count (18.B4,
  `WALK_LINKS`), 20.2's former walk count, the callee contract's
  activation count, and numbers.c's ahead-of-work check
  (`8 * (s + i + j + 8)` and its stop reason); the TV rows get no
  drawing check. Tests: in each formerly counted routine (MEMQ, LENGTH,
  ASSQ, a 20.2 walk, EQUAL at depth 0 and at the guest-call depth, the
  17.6 string loop, an indirect-array chain, a circular select-method
  list, callee contract 4.2's walk, MEMQ down a symbol in
  cdr-of-symbol mode 2) a circular structure stops with 3.2's report
  and the state at the refused access (a circular LENGTH keeps its count
  in the argument slot); a stop after side effects (an EQUAL past a
  guest call, a nonlocal 7.4 offer loop) leaves the stores; an access
  at the limit reaches no device handler; a trap whose handler group
  resumes a continuation keeps the switching instruction's count; a
  sequence break whose scheduler (A 101 set by the guest) resumes a
  continuation spinning on a circular list stops with a sequence-break
  report, and a key delivered at the next boundary after a long
  instruction is not refused; the count is the same with `xlate` cold
  and warm and with two store sizes; a loop of many instructions, each
  below the limit, never stops, in T0 and T1; a unit forced to thrash a
  small store, and one that rewrites a resident page's table entry and
  reads the page in turn, stop at S with a resource-limit report; a
  bignum product whose digit reads pass L stops inside its loop with
  its block consed; a `%DRAW-CHAR` of 2^24 rows off the sheet with
  `LPL` = 0 stops at L. src/core/op_tv.c cites 21.8's column loop as
  step 6; it is step 5.
- [Medium] docs/instruction-contract.md 3.2, docs/pager-contract.md 3:
  L and the service limit S are provisional. Run 3.2's experiment
  (each unit's largest work count by row and boundary step, and its
  largest service count, fills and pager operations apart, at two store
  sizes from a cold and a warm `xlate`; the worst-case legitimate
  instructions; the host time of a 2^24-unit walk and of S services
  that each scan every frame, in the native and Wasm builds) and set L
  and S from it as 3.2 says.

## Planned features

- [High] src/core/op_callee.c, docs/callee-contract.md: plan S3.5, the
  callee types that are not FEFs, in parts of about 80 agent calls each;
  each part stops the rows it does not cover `UNIMPLEMENTED` naming its
  part and section. Part 1 is in src/core/op_callee.c: the dispatch
  (1.1), finish (1.2), the closure bindings (1.3), the symbol (2),
  closure and stack closure (4.1), `MAKE-STACK-CLOSURE` (4.2), entity
  (5) and number (10) rows and the leave from a non-FEF frame (12.1).
  Part 2 adds the microcode entry (3) and `lm_t0_misc_apply` (17) in
  src/core/interp.c. Part 3 adds the micro-to-macro call (12.3) in
  src/core/op_ucall.c with the pending-token loop of stack-group
  contract 7.4 (the three misc delivery tokens; the others stop naming
  their package), the one activation loop (`lm_t0_activate`), the
  interpreted function (9) and the return to a non-FEF frame (12.2).
  The parts that remain:
  4. `INTERNAL-APPLY` (12.4, `MISC 284`) with `lm_cont_apply_return`,
     and the fast-option FEF lexpr entry (11) that replaces 14.5's stop;
     its token `UAPLY4R+1` joins `lm_t0_run_tokens`.
  5. Instance (6.1, 6.2), SELF-MAPPING-TABLE at FEF entry (6.3, 6.4,
     replacing 14.4 step 4's stop) and `%SET-SELF-MAPPING-TABLE` (6.5,
     `MISC 222`).
  6. Select-method (7).
  7. Array called as a function (8): the reference, the named structure
     and the funcallable hash table (6.2, so after 5).

  Activation is bounded by instruction contract 3.2's work budget (1.1,
  CE1): a circular function-cell chain or closure binding list loops in
  the runtime as on the CADR until the funnel's work count (above)
  lands.
- [Low] src/core/op_callee.c (higher-context rows): a stop or halt
  leaves the state as far as the row got (`e` popped after step 3,
  `%STORE`'s arguments popped in its list store), while callee contract
  4.3 "Stops and halts" gives 19.11's rule, the state as at the
  instruction's start (`pc` past it). Rewind as the list-store rows do,
  with a test of a stop in the walk and in the store.
- [Low] src/core/op_callee.c `lm_t0_callee_dispatch`: the dispatch
  carries the leave still to run (`QLLV`, `MLLV` or none); parts 5-7
  need the other fact of callee contract 1.1, the I-ARG `ia`. Pass both
  as one value then, and consider making the "Leave first" column table
  data rather than a `leave_once` call in each row.

- [Medium] docs/device-contract.md 7.2: `TRACK-MOUSE` (button buffer,
  speed scaling, cursor drawing; uc-track-mouse 137-305) is not
  specified; the runtime stops `UNIMPLEMENTED` there. No System 100
  session reaches it while the frame interrupt needs TV control bit 3;
  specify it if the CADR TV evidence shows the interrupt runs without it.
- [Low] docs/device-contract.md 13.9, src/dev/chaos.c: no Chaosnet medium
  can be attached (`lm_chaos_medium_t`, `lm_chaos_attach_medium`): a
  medium answers through `lm_event_queue_t`, the event package's queue
  (plan S3.4), which does not exist yet. The interface runs with none
  attached, its default (13.1). Add both with the event package.
- [Low] tests/fuzz/fuzz_events.c: asks the event source for ascending
  indexes only, so the kept event of tools/lm/events.c (the same index
  again, a lower index while one is kept) is not fuzzed. Drive the index
  sequence from the fuzz input.
- [Low] src/core/interp.c `deliver_due`: each boundary action (tick,
  events, Chaosnet service) checks `resumed` itself, so "no boundary
  delivers twice" holds only while every new action remembers to. Make
  lm_run's entry only re-report pending stops and leave deliveries to
  `advance_time`.

- [Medium] docs/instruction-contract.md 12.13: CAR and CDR of an
  instance send it a message (`INSTANCE-INVOKE-1`); no plan stage
  specifies instance invocation yet, so the runtime stops
  `UNIMPLEMENTED` on them.

- [Medium] src/core/op_equal.c, docs/instruction-contract.md 17.7-17.10:
  the guest call of EQUAL and EQUALP (depth 10, and arrays through
  `SVC-EQUALP-ARRAY`) needs `lm_ucall_open`, `lm_ucall` and the
  `D-MICRO` resume of S3.5, the resume from a token list
  (`lm_equal_resume`, 17.8) S3.5 and S3.7, and a trap inside the routine
  or in `PUSH-CDR-IF-CAR-EQUAL`'s CAR-and-CDR step the trap package's
  token blocks (17.10, 17.14); each stops `UNIMPLEMENTED` with a report
  naming 17.7 or the block's innermost token. No fixture reaches the
  guest call, the resume or a trap inside the five rows:
  `s27/call-1035007651` runs `PUSH-CDR-IF-CAR-EQUAL` (17.9) without a
  trap.

- [Medium] src/core, docs/instruction-contract.md 18: the rows of parts
  A and B are implemented; of part B's, only AREFI-NEW SET-AR-1 and an
  indirect AR-1 are reached by a fixture (s011/call-19862,
  s011/body-14843). The experiments of
  18.A12 (FQ1-FQ10) and 18.B9 (BQ1-BQ7) close the provisional points;
  FQ4 (boot ASH shifts by 7 or more, which stop for S3.11) decides
  whether the bignum ASH path is needed before the boot passes.
- [Medium] src/core, docs/instruction-contract.md 16.10, 18.B3, 19.6,
  19.7: the array and pointer rows specified there for the boot are
  not implemented and stop `UNIMPLEMENTED`: `STORE-ARRAY-LEADER` (`MISC
  281` and the old AREFI form), `COPY-ARRAY-CONTENTS`,
  `COPY-ARRAY-PORTION`, `ARRAY-ACTIVE-LENGTH`, `ARRAY-HAS-LEADER-P`,
  `ARRAY-RANK`, `ARRAY-LEADER-LENGTH`, `ARRAY-DIMENSION`, `%POINTER`,
  `%P-POINTER`, `%P-LDB-OFFSET`, `%P-CONTENTS-AS-LOCATIVE` and its
  OFFSET form, `%STORE-CONDITIONAL`, `%REGION-NUMBER`. The locative
  rows need the funnel's `lm_mem_old_space` (19.13). No committed
  fixture runs any of them; 18.B9 BQ8-BQ9 and 19.12 MQ7-MQ8 name the
  experiments.
- [Medium] src/core/op_list.c: `FIND-POSITION-IN-LIST` (`MISC 325`,
  instruction contract 12.11, worked example E34) is specified and not
  implemented; `s011/body-150026696` reaches it at boundary 150026718
  (result `FIX 6`). The trap continuations of MEMQ,
  FIND-POSITION-IN-LIST and PUSH-CDR-STORE-CAR-IF-CONS keep `M-A`, the
  car, at a trap in the cdr part of the CAR-and-CDR step (12.2).
- [High] src/core/op_arith.c, src/core/op_equal.c: what remains of
  docs/numbers-contract.md stops `UNIMPLEMENTED` naming S3.11: the
  call-out to Lisp for a rational or complex operand (6.5, and EQL of two
  of them, 8; needs the micro-to-macro call), and EQUAL/EQUALP's generic
  `=` (instruction contract 17.4 C2 and C5). 17.4's "Numbers in C2 and
  C5" gives `=`'s entry state (`a` = `y`, `t` = `x`), its own header
  reads and their stop, so op_equal.c can call the numbers code's
  comparison with the two words; its call-out for a rational or complex
  operand waits on the micro-to-macro call (17.13 EQ10).
- [Medium] src/core/op_arith.c, src/core/numbers.c: where the number
  paths differ from the contract's settled readings (fix each with a
  regression test): `%DIV` step 5 pushes the numerator first where
  7.6 pushes the denominator first (the words left above `sp`
  differ); EQL of two equal halt-kind headers stops `UNIMPLEMENTED`
  where section 8 step 3 takes section 11's halt stop; a fixnum minus
  a one-digit bignum of equal magnitude conses nothing where 5.2
  conses `n + 1` words and `BCLEANUP` returns them (9.3); 5.4's
  division temporaries carry the operand's sign where they are
  positive; `t`'s CDR code after a number path follows 6.1 (a fixnum
  from `FIXPACK-P` has `CDR-NEXT`, one from a bignum path CDR code
  0); `HAULONG`, `ODDP`, `EVENP` of a float leave the operand in `t`
  where 6.3 makes `t` the new flonum; SCALE-FLOAT of a small flonum
  traps with `t` = `n` where 7.4 has the packed word; MAKE-RATIONAL
  runs the write barrier where 7.6 stores plainly.
- [Medium] src/core/op_arith.c, src/core/numbers.c: the number traps
  report only `M-1` (a fixnum `a`, or a flonum `a`'s high mantissa bits
  at 14515). The registers numbers contract 10 says the restarts need
  (`M-Q`, `M-C`, `M-I` and `VMA = M-Q + 1` at 14515; `M-A` and the
  unpacked pair at the float pack traps) are not recorded; add them with
  the error handler's saved state.
- [Medium] docs/numbers-contract.md section 1: the number paths left
  outside the contract stop `UNIMPLEMENTED`: the remainder `\` and the
  GCD `INTERNAL-\\` with bignums (`XREM`, `REMAINDER-BIG-BIG`, the
  bignum GCD in uc-hacks), `%DIV` with a bignum (needs that GCD), `^`
  (`XUPARROW` and its `SVCEXPT` call-out), `ASH` and the logical rows of
  a bignum, LDB and DPB of a bignum, DPB's bignum results on a fixnum
  word (instruction contract 13.8 steps 6-8), `INTERNAL-FLOOR-1` and
  `INTERNAL-FLOOR-2` (the destination field chooses the rounding),
  `%FLOAT-DOUBLE`, `%MULTIPLY-FRACTIONS`, `%DIVIDE-DOUBLE`,
  `%REMAINDER-DOUBLE`, `BIGNUM-TO-ARRAY`, `ARRAY-TO-BIGNUM` and
  `%COMPLEX-CONS`. Specify them in the same contract when a workload
  needs them; `\` and `INTERNAL-FLOOR-1` run often in the boot.
- [Medium] docs/numbers-contract.md section 15, docs/callee-contract.md
  12.3: the support-vector call of 6.5 is `lm_ucall` with `ARITH-OUT`'s
  micro-stack tokens, which the contract does not yet name with their
  continuations, or for a `D-RETURN` row (token 1530) `MMJCALL`'s
  `D-RETURN` form, whose interface the callee contract has not fixed;
  and `A-ZUNDERFLOW` and `A-NUM-CNSADF`
  are not yet described in docs/state-contract.md; section 10 lists the
  registers a restart needs but not per trap entry. Name the tokens
  and add a per-entry register table.
- [Low] profiles/100/catalog: `MISC 424 FLOAT` is declared with two
  arguments (`defmic` 308, "exist only for old code") but its routine
  `XFLOAT` reads only the word at `sp`; nothing in the traced runs
  executes it. Decide whether to specify it as the microcode runs it or
  leave it stopping.
- [Medium] docs/instruction-contract.md 20.10, tests/fixtures/100: the
  experiments PQ1-PQ6 of section 20 close its provisional points; PQ1
  decides whether the boot needs `GET` of an instance or named structure
  (S3.5) before it passes. The one committed `GET` window,
  `s011/body-150026696`, is a `GET` of a `DTP-LOCATIVE` (a plist on the
  PDL); it agrees through the `GET` and stops at `FIND-POSITION-IN-LIST`
  (`MISC 325`, 12.11), which is specified and not implemented.
- [Medium] src/core/op_plist.c `named_structure_check`: 20.2 defines
  the five words INTERNAL-GET-2 and -3 push around the named-structure
  check (`k`, `e`, `k`, `o`, `o`; 20.3 step 2 sets `M-A` := `k`), but
  a trap inside the check stops in every row and nothing is pushed,
  so an array pointer into the popped argument slots reads the old
  words there. Push the words and give the GET rows the check's trap
  continuation; GETL and GET-LOCATION-OR-NIL keep the stop. The stop
  report names the check, not the inner trap (10471, a `TRANS-TRAP`);
  keep the inner trap's name when the stop report can carry two.
- [Medium] src/core/op_plist.c, src/core/op_store.c, src/core/op_array.c,
  src/core/op_list.c, src/core/op_pdl.c: "a stop that is not a guest trap
  restores the instruction's start" is written out per file (`run_t` and
  `run_end`, `start_t` and `run_row`, `stop_at_start`, MEMQ's start record,
  `lm_t0_rewind`), each keyed on `stop.trap == NULL`. Make one shared
  funnel (record sp, t and the argument words; run a body with a context
  pointer; rewind on a row's own non-trap stop, never on a work or
  service limit stop, instruction contract 3.2) and route the misc rows
  through it.
- [Medium] docs/instruction-contract.md 21.11: the experiments of 21.11
  (OQ1, OQ2, TQ1-TQ5, BQ1) close the provisional points of the section
  21 rows; TQ2 decides whether the boot's TV rows need the
  array-sheet path (`SELECT-SHEET-ARRAY`, `BITBLT-DECODE-ARRAY`) before
  it passes.
- [Low] profiles/100/catalog, docs/instruction-contract.md 16.13: the
  comparison rows' `traps` fields still name an S3.11 stop for a
  number operand, and 16.13 cites "the write tests of S3.3a".
- [Medium] src/core/op_store.c, op_misc.c, op_equal.c: three handlers
  rewind to the instruction's start "unless stop.trap is set", which
  holds only while every stop leaves `trap` NULL. The allocator's
  extra-PDL copy (`alloc_trap` with `transport`, alloc.c) stops with a
  trap name, so RPLACA, SETCAR, RPLACD or SETCDR storing an extra-PDL
  number whose copy cannot be allocated keeps its pops instead of
  rewinding (19.11). Mark guest traps explicitly in `lm_stop_t` (set only
  by `lm_t0_trap` and a transport trap) and share one rewind helper.
- [Medium] src/core/op_store.c (RPLACD-CDR-NEXT), alloc.c (`cons`): a
  stop after `lm_t0_alloc` (a write test that would copy a stack
  closure) leaves the new cons allocated with neither word written, so
  the state is not the instruction's start and a later scan reads stale
  words. Run the side-effect-free `lm_mem_write_test` on both words
  before allocating.
- [Low] docs/instruction-contract.md 19.13, allocator and pager
  contracts: 19.13 names `lm_page_representation`; the code is
  `lm_pager_representation` (include/lm/pager.h) next to `lm_area_number`
  (include/lm/region.h). Neither interface is listed in its contract yet.
  Two readings for the spec role: element 0 of an indirect named
  structure is taken at E plus the indirect walk's offset (19.5 step 4
  says "at E"), and a TRANS-TRAP in the cons store's TRANSPORT-CDR read
  (19.3 step 1, absent from 19.10) keeps the previous `t`.
- [Medium] tests/fixtures/100/s27, docs/instruction-contract.md 13.11
  (AU2-AU4): the purpose-made run covers the six forms S0.11 left
  without a fixture, the fixnum boundaries of `*` and `/` (AU2), their
  sign pairs (session function `ar`, `s27/call-1035007582`) and
  `SETE-1+` into a local (AU5), but not yet `x / 0` and the wrong-type
  operands of 13.5 with a fixnum proceed (AU3, AU4). Those trap into the error
  handler's stack group, and the selector's windows end only at a
  return, so they need a window shape that ends at the trapping
  instruction, or a synthetic case.
- [Medium] tools/lm/disasm.c: `lm disasm` reads a word file or a band
  (docs/build.md). State-image input needs a virtual view of the image:
  its frames are physical (`lm/state_image.h`), so a word reader must find
  each page through the guest's page hash table, which the pager work
  (design 8.2 at 52fa4de) defines. Wired memory below `%SYS-COM-WIRED-SIZE` (126000
  octal in the S0.7 images) is not in that table and is read at its
  virtual address as a physical one (evidence/E8.md, Method). It plugs in as an `lm_word_reader_t`.
- [Medium] usim fork (`adapter.c`), profiles/100/catalog: the dynamic
  counts (evidence/S0.11.md) cannot say which microcode entries were
  reached by CALL: the trace records macroinstruction boundaries only, and
  a CALL's callee is a memory word the trace does not hold. Add an adapter
  record at the execution of microcode label `QME1A`
  (sys/ucadr/uc-call-return.lisp, the u-entry activation after `QME1`
  has read the entry's `MICRO-CODE-ENTRY-AREA` word into `M-T`): the
  count, the u-entry index (`M-D`) and `M-T`, whose pointer plus 200
  octal is the misc number for a microcoded entry. Then count them into
  the catalog's `MISC n` rows as a third phase-independent column.
- [Medium] docs/instruction-contract.md 9 (U1-U4): no SELF, SELF-MAP,
  undefined register-7, extended-address operand or register-4/7 store
  ran in the S0.11 trace, so those paths rest on the microcode alone.
  Build reference fixtures (S2.2) for each: `MOVE D-PDL` with an extended
  LOCAL address (SELF an instance and not), a mapped instance-variable
  read, and `MOVEM` to register 4; compare traps and state, and correct
  the contract where the reference differs.
- [Low] profiles/100/transport.json `trap_restart`, README transport
  section: the table does not record that `TRANS-REALLY-TRAP` pushes the
  trapping word's pointer and data type as two fixnums before the trap
  and pops them on restart (sys/ucadr/uc-transporter.lisp 143-151;
  docs/instruction-contract.md 4.1 states it). Extract and check it.
- [Medium] profiles/100/catalog: design 7 at 52fa4de also lists trap entries and the
  boot entry as catalog rows; the catalog has rows only for
  macroinstruction forms and misc numbers. Add rows for the trap entries
  (from the ucode table's error table) and the boot entry when S3.1 and
  the trap work need them.
- [Low] tools/trace-histogram, profiles/100/catalog: the S0.11 counts
  weight the scheduler's idle loop, which runs most of both phases
  (evidence/S0.11.md). Count by PC as well as by word, or mark the idle
  loop's PC range, so the frequency list can rank the work apart from
  the waiting.
- [Low] tools/lib/lm/catalog/decoder.rb: rows the disassembler names but
  whose microcode is a trap or unused (`QIBRN BR-ILL-7`, whose branch
  dispatch entry is `ILLOP`; `QIND1 ND1-UNUSED`, `QIND3 BIND-OBSOLETE?`,
  the `UNUSED-AREFI` forms) are ordinary rows. Read the sub-opcode
  dispatch tables (`branches` and the non-destination groups') into the
  rows so such a row says what the microcode does. None ran in S0.11.
- [Low] tools/lib/lm/catalog/decoder.rb: the four AREFI-NEW words with
  displacement 776 octal (020776, 060776, 120776, 160776) are extended
  instructions whose register, and so whose name in the disassembler,
  comes from the second halfword; the decoder reads the first halfword
  only and names them `UNUSED-AREFI`. What the microcode does with them
  is not established; check it before the decoder (or S2.3) gives them
  a meaning.
- [Low] tools/lib/lm/band.rb: a page-image band is not refused when a
  region's pages pass the pages the image carries (src/image/band.c
  `plan_regions`, EBAND_UNCARRIED); decide whether the Ruby reader
  should match.
- [Low] tools/lib/lm: review residue of the specification-tooling fixes.
  `catalog/decoder.rb` checks fields in `ldb` at decode time and lets a
  missing key or mistyped `mask`/`added`/`below` raise KeyError or
  TypeError rather than TableError (validate in `initialize`), and still
  uses `find ... or raise` (also `gen/address_layout.rb`,
  `gen/transport_table.rb`; `find(-> { raise ... })` reads better).
  `profile/fef.rb`: `adl_walk` gathers its block by label name, not the
  contiguous stretch (equal for unique labels); its steps are positional
  triples (`stray[1]`); `adl_tag` uses `ops.index`; `qtag_definition`
  accepts any `(CADR x)`; `adl_location` takes four positional files.
  `profile/objects.rb`: `unused_codes` returns nil for a wrong form
  (raise, or name it `find_`) and the REPEAT tests do not cover a
  duplicated or malformed ASSIGN-EVAL. `state_image.rb` `geometry`
  accepts an empty pack list (`1..nil` then bounds nothing).
- [Low] tools/lib/lm/catalog: `Build.order` reads each selecting
  condition's `value`, so a future `in` condition in a row's `when` would
  make the sort fail; and `Histogram.parse` does not check the digest
  line's shape or that its count equals the totals.
- [Low] tools/lib/lm/catalog/build.rb: `catalog/contracts.json` field
  values are not type-checked (for example `allocates` should be a
  boolean); add per-field checks when the first contracts are written.

- [Medium] src/image/disk.c, profiles/100/disk.json: band pages in the
  compressed (512) and incremental (513) formats are not decoded;
  `lm_band_check_page_format` reports them as unsupported. `LOD2` is
  compressed, so direct boot needs this. Needs a specification-role table
  of the page formats (from the band reader in the release) and a decoder
  implemented from it.
- [Low] src/image/band.c: incremental bands (format 513) are refused.
  docs/band-format.md describes the layout, but no incremental band has
  been checked against data (E11 open item). Decode them once `usim` has
  saved one and E11 records it.
- [Low] tools/lm/label.c, profiles/100/disk.json: `lm label` prints band
  headers for partitions named `LOD...`, the release disk's naming. The
  table does not say how the system tells a band partition from others;
  extract that rule and use it instead of the prefix.
- [Low] tools/gen-disk-layout: no `tests/tools` test feeds it altered
  tables to exercise its refusals (word encoding, check word against
  READ-DISK-LABEL's tests, field overlap, band read rules, band page
  layout, space types, layouts and areas).
- [Low] compiler, browser host (design 9.3 at 52fa4de, E13): rerun the E13 spike in the
  installed Safari once "Allow remote automation" is enabled in its Developer
  settings (`safaridriver` refuses a session until then); run a long
  eviction run (many more than three cycles) in every engine to measure the
  bound on process memory under repeated compilation and eviction (design
  9.3 at 52fa4de caps compiled bytes per session until it is known); and measure the cost of tier-up
  after the first call in each engine, which E13 did not.
  The spike lives outside the repository in
  `/Volumes/Optaine/lispm/spike-e13`; `src/safari-run.mjs` drives Safari.
- [Low] browser host, Listener checkpoint (design 11.2,
  docs/microcode-engine.md 5.1): resume the shipped checkpoint with the
  time peer attached and record whether System 100 asks the time server
  again, which settles whether a resumed image's time of day stays
  behind by the time it spent saved.
