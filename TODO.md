# TODO

Open work, by category. Each item has a severity and a component. Closed
items are deleted; git history is the record.

## Major initiatives

The plan's stages are tracked in [plan.md](plan.md); this file holds work
that falls outside or between its packages.

- [Medium] Evidence data (profiles/100/evidence/*.md, docs/microcode-engine.md
  33, 50, 1447, docs/microcode-notes/, docs/reference.md 283): about 40
  citations name run data by a path on the development machine
  (`/Volumes/Optaine/lispm/...`, "not in git"), which no other reader can
  follow and which disappears with the scratch disk. Keep the data each
  note's claims rest on (scripts, event logs, digests, small extracts; not
  the multi-GB traces, which a note's commands regenerate) in a separate
  evidence repository and cite it by path and commit. Needs an owner
  decision on that repository's location and what it keeps.

## Bugs by subsystem

### Reference simulator (usim fork)

- [Medium] usim fork, `uexec.c` (`dsp`), triage: a deterministic boot
  keystroke delivered inside the DISPATCH step is overwritten when `dsp()`
  sets `npc` to the dispatch target, so the delivery would be lost.
  Inferred from the code, not run; confirm with a recorded keystroke at a
  boundary and the micro record across it.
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
- [Low] usim fork (`mouse.c`, `sdl2.c`): the X11 and SDL2 mouse backends
  keep the pointer's baseline when it leaves the window, and the SDL2
  change has not been seen to compile. Record and replay refuse these
  builds, so lockstep never runs them; the items and an owner decision on
  pointer capture are in docs/todo-mouse.md section 1.
- [Low] usim fork (`sdl3-keyboard.c`, `iob.c`): live keys are applied
  from the SDL main thread (`iob_set_keyboard_ready`) while the CPU
  thread clears CSR bit 5 on a read of 764100, both read-modify-writes
  of `iob_csr`, so a race can restore bit 5 and deliver a word twice
  (inferred from the code; the thread structure is not traced). Queue
  live keys to the CPU thread as `adapter_post_mouse` does for the mouse.
- [Medium] usim fork: a keyboard boot code delivered at a boundary calls
  `machine_control_boot` inside the dispatch microinstruction, whose `dsp()`
  then overwrites `npc`; the reboot starts only after `npc` wraps, and
  the step it was delivered in still makes its stream advance (the due
  advance of `f650bdb`). Apply the boot between `uexec_step` calls
  (deterministic in record and replay, but not clean).
- [Low] usim fork: the `errx` stops (`f650bdb`) end the process
  without closing the trace and micro records, so a run that stops that
  way leaves them truncated. Close them on the stop path.
- [Medium] usim fork: in replay the local Chaosnet backend still queues
  answers to the guest's requests that are never polled, so its queue grows
  for the run; give replay a sink instead of a backend.
- [Low] E12 (`profiles/100/evidence/E12.md`, Open): the 60-cycle handler
  (the Chaosnet retry, the disk idle count, `TRACK-MOUSE`, the
  sequence-break clock) and the microcode mouse path run at an idle
  Listener only after `(si:setup-cpt)` sets the TV's interrupt enable
  (E12, Idle mouse tracking); a watched run (method in E12) of such a
  session would observe them and settle the mouse and clock rows; the
  S4.2 pointer session is such a run for the mouse.
- [High] usim fork (`tv.c`, `ucode.c`) and T0 (the TV and bus-interface
  devices; `devices.dl` `tv` `vertical_interrupt`, `interrupts`
  `xbus_line`; docs/device-contract.md 4, 8.2): the TV's Xbus request
  is latched into interrupt-status bit 14 at a tick and falls only at a
  disk command write, where the CADR requests exactly while mode bits 3
  and 4 are both set (E12, TV frame interrupt: the schematics). Once
  `(si:setup-cpt)` sets bit 3, as any mouse session must, every
  `INTRX0` that clears bit 4 leaves the model interrupting again at each
  interrupt check until a disk command write that clears it (a write of
  0, or one with bits 11 and 10 clear; contract 4). Make bit 14 the
  request line, computed where it is read (the 766040 read and the
  processor's interrupt check) rather than stored: a disk-owned latch
  with `xbus_line`'s set and clear rules, OR the TV's level, mode bit 3
  AND bit 4. Do it in the fork (`set_interrupt_status_reg` caches the
  request in `interrupt_pending_flag`, `ucode.c` 126-131) and in T0
  together; the disk latch becomes its own field of the device record
  (contract 2, the `BUSI` `interrupt_status` mask; a
  docs/state-contract.md format note). Tests: a mode write clearing bit
  4 drops bit 14 with no disk request held; a disk command write while
  the TV level holds leaves it set; a bus reset clearing bit 4 drops
  the TV's part. Update `devices.dl` `tv` `vertical_interrupt` and
  `interrupts` `xbus_line`, and contract sections 2, 3 (the 766040
  read), 4, 5 (bus reset), 6.7 and 8.2, in the same change. A fork
  build with this rule (`/Volumes/Optaine/lispm/s44-level/level.patch`)
  runs E12's `b1`, `b2` and `b3` to the same macroinstruction results as
  the latch (E12, The `b1` halt and the `b2` cursor): the change is for
  observable results, not a cause of that halt; the dumps differ in the
  map-reload and PDL-fault meters and the map reuse pointer.
- [Low] Machine contract 10.1, need-fetch (spec): the CADR does not
  store need-fetch; each step derives it from LC, byte mode and a
  flip-flop an LC write sets (lcc 3E09, 3E11, 3E17, 1E07;
  evidence/H17.md, The return target and the step's own advance). The
  contract's stored flag differs in two cases. A write that changes
  interrupt-control bit 29 while LC is odd with bit 1 clear changes the
  CADR's need-fetch at once (to 1 when byte mode is cleared, to 0 when
  it is set). Reset sets the flip-flop (3E12 pin 1 clears its Q,
  `-NEWLC`), so need-fetch is 1 after reset whatever LC holds, where
  12.2 leaves the flag. Census (H12) whether microcode 323 ever writes
  bit 29 as 1, and whether any advance falls between a reset and the
  next LC write; if neither, record both cases as limitations in 10.1
  and delete this item, otherwise make need-fetch derived.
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
- [Low] usim fork: deterministic mode raises interval-timer vector 274
  16 v microseconds of virtual time after a write of v (v = 0 fires at the next boundary);
  no source or run confirms the hardware semantics. System 100 never
  writes the timer in a boot and session (E12), so this matters only for a
  workload that does.
- [Low] usim fork: in live usim a guest write of the interval timer
  (`iob.c`) re-arms the 60 Hz `ITIMER_REAL` as a one-shot running the 60 Hz
  handler, so the tick stops and vector 274 is never raised. Give the
  interval timer its own deadline.
- [Low] usim fork: `cold_boot_scancode`/`warm_boot_scancode`
  (`sdl3-keyboard.c`) use `<`
  where `<<` is meant; `uch11_get_csr` masks the lost count to 0.
- [Low] usim fork, triage: which Chaosnet CSR bits a write leaves as
  written rests on `CHAOS_CSR_LOST_COUNT`, which `uch11-backend.h` gives as
  bit 11 while usim also includes headers under `chaos/` that the licence
  rule keeps unread (`profiles/100/devices.dl` chaos `csr`). Write 017000
  to the CSR in an oracle run with no packet moving and read it back; the
  bits of 9-12 that do not stick are the mask.
- [Low] usim fork (`adapter-export.c` `adapter_export_after_step`):
  `export_upc` triggers only on an I-memory word, so no state of the PROM
  run can be exported, while engine 7.5 asks for an image at a micro-PC.
  Accept a PROM address too (the fetch source then selects it).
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
  unused (`profiles/100/cadr.dl`, `dest_unused_24`). Mask the A index to
  10 bits and the functional code to 5. No loaded word of the PROM or
  `MCR1` sets the bit (H12); only an OA-REG-LOW value ORed in at run time
  reaches it. T0 stops on the form with bit 25 set or clear
  (`dest_unused_24`, machine contract decision 3), so the change is for
  the fork's own safety and alters no default.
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
- [Low] tools/lib/lm/trace.rb: the Ruby trace reader accepts version 2
  only; tools/lm/lockstep.c reads version 3 (a trailing `step` on D and
  I lines). Accept version 3 there too.

- [Medium] usim fork (`adapter-windows.c`): window output names
  (`NAME.entry.lmstate`, `NAME.exit.lmstate`, `NAME.frames`) are not
  checked against the `trace`, `export_file` and `record` paths, so
  `trace = w.frames` with a window `w` replaces the trace. Write window
  files into a dedicated directory, or refuse a collision at start.
- [Low] usim fork (`adapter-windows.c`, `adapter.c` `adapter_quit`): two
  runs sharing a directory can race on a `.tmp` name (as the single export
  can), and an unreached `export_at` exits before the windows report and
  the final `D` line.

### Profile extractors

- [Medium] tools/lib/lm/profile/facts.rb: `fill` decides how to continue a
  fact by reading back the text it has already laid out; build each
  fact's lines from its structured arguments instead (the output stays
  byte-identical, which regenerating the tables confirms).
- [Low] tools/lib/lm/datalog/facts_text.rb: the guard's reader of the
  facts syntax accepts a few inputs awklog then refuses (`x:-4`, a block
  headed by an aggregate word, mixed named and positional arguments, raw
  control bytes in strings, a comment between a column name and its
  colon); none gets past awklog. The isa round-trip test compares sorted
  lines, so it would not notice a fact moving between blocks. Both go
  away with Strata (docs/ruby-datalog.md); fix them only if E1 loses.
- [Medium] tools/lib/strata, tests/tools/strata: experiment E1 of
  docs/ruby-datalog.md (section 10): write Strata's language reference,
  build the engine and its tests, port `devices` and `layout` with their
  loaders and rules tests, and measure against profile-datalog.md section
  10. Two items wait on its outcome: the shared rules-test harness
  (today each table's `assert_violates` only checks that its label
  appears, so a case whose edit also breaks something else still passes)
  and adopting awklog's named arguments, blocks, `matches` and
  `distinct`. If E1 wins, both come with the migration (section 11); if
  it loses, both are done on awklog as section 10 says.
- [Medium] tools/lib/strata/LANGUAGE.md R14, tools/lib/strata/declarations.rb:
  R14 refuses only the public methods Ruby gives every `Data`, so a column
  named after a conversion protocol Ruby calls implicitly is accepted:
  with a `to_ary` column `puts row` and `[row].flatten` raise TypeError,
  and `to_str`, `to_hash` and `to_proc` act alike; a `method_missing`
  column makes an unknown method on a row raise ArgumentError. Owner
  decision: add a closed list of such names (`to_ary`, `to_str`,
  `to_hash`, `to_proc`, `to_io`, `to_int`, `method_missing`) to R14, or
  accept them.
- [Low] profiles/100/sources.lock, docs/compatibility.md: the CADR
  schematics index (design.md reference 3) and its sheet images, which
  compatibility.md cites as `board/sheet`, have no `sources.lock` entry,
  so the citations name an unpinned page. Pin the index and the cited
  sheets with their digests.
- [Low] profiles/100/ucode.json: the kept build reads only
  `microloads.entries` (gen-microload-table); symbols, error_table,
  a_memory_variables and meters (about 14,000 lines) are read by nothing
  kept. Decide whether tools still need them, else drop them from the
  extractor.
- [Low] profiles/100/transport.json, tools/gen-transport-table, the typed
  access funnel in src/core/mem.c and include/lm/mem.h: the table is not
  converted to Datalog; it is deleted with its generator, the typed funnel
  and tests/unit/test_transport.c as part of plan S2.6a's rewrite of mem.c
  (the microcode does transport; docs/microcode-engine.md A.1, A.2). The
  extractor tools/lib/lm/profile/transport.rb may stay as tool input
  (design.md section "Profiles"); decide then.
- [Low] tools/lib/lm/profile/isa.rb (`mark_repeated`),
  tools/lib/lm/profile/isa_facts.rb, rules/isa.dl (`lap_repeated`): the
  extractor keeps a fields or lap_symbols name defined twice, marked
  unverified with `conflicts_with` `{name, line}`; the mapping refuses
  it, while `lap_repeated` states it is kept. The pinned sources define
  none twice. Pick one policy: have the extractor refuse a repeated name
  and delete `mark_repeated` and `lap_repeated` (`isa_field` is already
  `lone per name`), or map the lap_symbols marks by section 2's
  `{name, line}` row.
- [Low] tools/lib/lm/profile/isa_facts.rb, tools/lib/lm/isa.rb: the order
  of a record's `derived_from` and `conflicts_with` elements is carried
  only by their ids' `from<k>` and `conflict<k>` suffixes; give them an
  ordinal if a reader comes to depend on it.
- [Medium] profiles/100/rules/fef.dl: an accessor of a field the fef
  table does not define (`FEF-LENGTH` reads `%%Q-POINTER`, from the word
  table) has its byte checked only to fit the word, so a wrong position or
  size passes and reaches `LM_FEF_LENGTH_POS`/`_MASK`. Check it against
  word.dl's field (load word.dl's facts beside fef.dl, or have
  gen-fef-layout compare it with LM::Word).
- [Medium] profiles/100/rules/fef.dl (`fef_anchor`),
  tools/lib/lm/profile/fef.rb: the names the extractor looks up are kept
  by hand in step with its constants, in `fef_anchor`, `fef_anchored` and
  test_fef_rules' `NAMED`; nothing checks the lists against the
  extractor. Add a test that every String constant of LM::Profile::Fef
  (Hash keys and Array items included) stated in a fef.dl column is in
  `fef_anchor` or another closed vocabulary (`fef_flag_name`,
  `fef_syntax_witness`, `fef_boxed_known`, `fef_unused_evidence`), or is
  marked as found in the sources. Not yet anchored: the dispatch tables'
  names (`ADL_DISPATCH`: `QREDT1`, `QBOPNP`, `QBDT2`, `QBOPTT`;
  `HEADER_DISPATCHES` while the fast types' use is `unknown`) and the
  witnesses' `source` names (`FAST_OPTION_FIELDS`, the walkers and
  emitters); the generator reads none of them. `HEADER_TYPES` and
  `FAST_FEF_FIELDS` are not stated as facts at all.
- [Low] profiles/100/rules/fef.dl: annotation rows are not tied to the
  records they annotate (`fef_init_option_holds` to an init option,
  `fef_source_label`/`_role`/`_syntax` to a derived_from source,
  `fef_conflict_option` to a conflict), and a mark on an id the loader
  does not read back (a fast type, a dispatch entry, a field list's
  header) is accepted and lost. The mapping never writes either; a
  hand-edited fef.dl could.
- [Medium] profiles/100/rules/isa.dl: `field_of_variable` and
  `field_of_value` accept a tested field inside any read of its variable
  (`isa_inside`), in any function and word, not the read the condition's
  function makes: OP is read 9,4 and 9,5, so a narrow OP test at bit 10
  passes on the wide read. Join the condition to its own function's read
  (the length clauses' OP and DISP are pinned by `length_opcode` and
  `length_displacement`).
- [Medium] profiles/100/rules/isa.dl, tools/lib/lm/isa.rb (`dispatch`,
  `source_header`): no rule requires the three dispatch sections
  (`DISPATCHES`), so an isa.dl without `isa_branches` passes the rules and
  the loader raises NoMethodError instead of LM::Error. Require each
  section by rule and have the loader raise LM::Error.
- [Low] profiles/100/rules/isa.dl (`isa_micro_test`): the tested register
  is not tied to the register the cited load writes (the load source
  records only its field). Record the load's register to tie them.
- [Medium] profiles/100/rules/isa.dl, tools/lib/lm/catalog/decoder.rb: an
  extra opcode cited in `misc_encoding`'s derived_from loads, and the
  catalog decoder (`misc_clause?`) then reads that opcode as MISC. Require
  every cited opcode word to be `misc` or `misc1 + extension`, or have the
  decoder take its misc opcodes from those two words.
- [Medium] profiles/100/rules/layout.dl: the wired map word (`map_bits`)
  is not related to its `byte_values` or to its decoded access, status and
  meta fields, so a contradicting word loads; state it field by field with
  `shr` (awklog has no sum reducer).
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
- [Low] profiles/100/rules/disk.dl, tools/lib/lm/profile/disk.rb: checks
  neither form makes. Fixed descriptor fields may overlap; nothing ties the
  version test to the high halfword or to the label's `written` value;
  `disk_read_check_characters` may sit on a test that is not of the check
  word; `disk_cited_text` and `disk_cited_halfword` are not tied to the
  check word and tests they mirror.
- [Low] tools/lib/lm/disk.rb, profiles/100/rules/disk.dl: descriptor
  field order is not checked (the loader sorts the fields by offset), and
  the loader takes `geometry.list` from the first pack's list rather than
  checking every pack names one list.
- [Low] profiles/100/extract, tools/lib/lm/profile/disk_facts.rb: two
  ways write T.dl: disk's record mapping (`FACTS`, digests collected from
  its citations) and an extractor's own `facts` (word, layout; digests of
  the source files read). Give `LM::Profile::Disk` a `facts` over
  `DiskFacts` and check each citation's digest against the source files,
  removing `FACTS` and `Record#files`.
- [Low] tools/gen-disk-layout: the module lives in the script behind a
  `$PROGRAM_NAME` guard so its test can load it; move it to
  `tools/lib/lm/gen/disk_layout.rb` like the other generators.
- [Low] profiles/100/rules/disk.dl: `disk_partition_table` names its count
  and stride fields by symbol; typing those columns by the label field ids
  would let a declaration make the check `partition_count_field` makes.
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
- [Medium] profiles/100/isa.dl: the mapped instance-variable index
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
- [Low] profiles/100/isa.dl: the opcode, register and branch dispatch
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
- [Medium] profiles/100/ucode.json: the closed token set of design 5.4 at 52fa4de has a
  third part, the return addresses of every microinstruction that pushes
  the micro-stack (calls, and dispatches with the push bit). E7 observed
  three (`UAPLY4R+1`, `M-T-TO-STACK`, `QMDDR`). Extract the set
  mechanically from the microcode 323 image into a table the runtime
  binds its continuations to.

### Decoder

- [Low] tests/fuzz/fuzz_fef.c: the input repeats to fill a FEF of up to
  `MAX_WORDS` (4096) words, so every accepted FEF is disassembled over
  thousands of lines, each formatted twice: about 430 executions a second
  against 34-170 million a run for the other targets, with coverage flat
  after the first minutes. A smaller repeat window (or a header field
  choosing the FEF length) would raise throughput; keep one long-FEF seed.
- [Low] profiles/100/README.md (objects sizes): "a header-forward
  word in a list counts `forward_words`" does not say whether that holds
  only for the word an object starts at. src/core/objects.c applies it
  there and measures a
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
  are not checked against layout.dl's areas (AREA-REGION-LIST and
  REGION-LIST-THREAD). rules/objects.dl checks each number name alone, so
  a field `X` and a constant `X-POS` (or an empty name) pass and the
  header defines `LM_OBJ_NUM_X_POS` twice; constrain the generated macro
  names across both relations. Tests lack unit cases for a leader before a
  long-length array and a body-forward to itself; no integration test
  prints a truncated or unreadable print name.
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
- [Medium] profiles/100/objects.dl: the `elements_per_q` of
  `objects_array_entry` and `objects_strings` repeat word.dl's
  `word_array_elements_per_q`, and
  `objects_fixed_areas` repeats what layout.dl and disk.dl give; cite or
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
- [Low] tools/lib/lm/decode_tables.rb `name`: a private helper of an
  `extend self` module that hides `Module#name`, so
  `LM::DecodeTables.name` raises `NoMethodError`; rename it (for example
  `entry_name`).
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
- [Low] src/isa/decode.c: an AREFI word with displacement 0776 (register 7,
  k 62, such as `020776`) counts as two halfwords and takes its register
  and index from the second, so a stop report or a disassembly names it
  AR-1. The microcode runs AREFI-NEW from the first halfword alone; decode
  it so.
- [Low] src/isa/decode.c: `isa_required` (isa.dl) is not
  applied: a misc instruction with a destination its entry does not allow
  decodes legal.

### Build

- [Low] .github/workflows/ci.yml: `cargo install` compiles wasm-tools from
  source on every run. Download the release binary instead and check it
  against a SHA-256 recorded in the workflow.
- [Low] Makefile `check-repro`: both builds use the same checkout, host and
  user, so output that embeds the checkout path or host details passes.
  Build the second copy from a `git worktree` at another path, with a
  different `TZ` and umask.
- [Low] profiles/100/rules: constraint labels are unique per file only;
  `field_in_word` is in both rules/layout.dl and rules/word.dl, and
  `no_default` and `no_default_source` in both rules/isa.dl and
  rules/layout.dl, so a run naming two of them fails with "label ... is
  used twice" (section 4 of docs/profile-datalog.md names both files of a
  table whose checks read another). Prefix the labels with their table
  and add a test that no label repeats across rules files.
- [Medium] tools/lib/lm/microload.rb: its memory sizes are constants read
  from `LM::Cadr.profile` when the file is required, so every requirer
  (`tools/uasm --read`, `tools/extract-microload`, test_microload) pays a
  2 s awklog run, and a broken `cadr.dl` or missing awk fails them at
  require time outside their error handling, though `--read` never uses
  the table. Read the sizes through a memoised module method instead,
  turning `IMEM_WORDS`, `DMEM_WORDS`, `SIZES`, `LIMITS` and the word limits
  into calls; `tools/ucode-census` with another PROFILE_DIR also decodes
  with that profile but sizes from profiles/100.

### Core words

- [Low] tools/lib/lm/gen/word_table.rb, profiles/100/rules/word.dl:
  `lm_array_elements_per_q` and `lm_array_bits_per_element` hold 0 both
  where word.dl gives NIL (an `array_type_entry` without an
  `array_type_value`) and where it has no row, and the rules accept a
  defined array type with no row (ART-ERROR has none). A dropped row thus
  becomes a silent 0 that a length computation may divide by. Require a
  row for every defined type except an explicitly named one, or emit a
  separate "has entry" table.

### Guest memory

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
- [Low] src/core/mem.c `lm_xlate_set`: a refusal for a bad `pht_entry`
  reports only the page and entry, the same as a bad entry.
- [Low] tools/lib/lm/gen/address_layout.rb: the `io.json` `windows` and
  `layout.dl` `page_hash_table` status marks are not checked, so an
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
- [Medium] src/core/mem.c `lookup`, include/lm/mem.h "Resident pages":
  the resident fill takes the oldspace and extra-PDL flags from the
  entry's second word, as the microcode's map reload does (layout.dl
  `map_loads` `reload`). A meta-bit check on a page whose map is not
  loaded reads the region's bits instead (`GET-MAP-BITS`), which equal
  the entry's only through the swap-in copy (`PAGE-IN-GET-MAP-BITS`).
  The pager contract (docs/microcode-notes/pager-contract.md 13) keeps the entry's bits
  for a fillable page and the region's for any other; close P2 there
  with a check over both S0.7 exports that every resident entry's meta
  bits 19 and 18 equal its region's map bits.
- [Low] src/core/mem.c `lm_mem_init`: called from inside a device handler
  it clears the guard that stops the handler's virtual accesses. Refuse it
  with `LM_MEM_UNSUPPORTED` while a handler runs.

### Boot

- [Medium] src/host/: the browser host does not attach a loaded image's
  disk. A loaded image naming a persistent overlay has no attach path, and the IDNT digest is the release image's, not
  that image with the saved overlay applied (design 11.2); define how
  the host verifies its base and resumes its overlay's write generation.

### State image

- [Medium] tests/seeded/, src/image/state_image.c `REJECT_IF`,
  tools/lib/lm/state_image.rb `reject_if`: `make check-seeded` leaves out a
  whole rule, so its samples can never be reported under that rule and
  every seed is caught by construction. Seed each check site instead
  (a site id per `REJECT_IF`, the caller's location in Ruby), require
  every site's skip to change a sample's verdict, and require a sample to
  be accepted with its own rule left out where the contract allows no
  overlap.
- [Low] src/image/state_image.c `put_cpu`, `lm_state_view_cpu`: the two
  hand-kept lists of `lm_cadr_t` fields are tested by a round trip over
  every field, but nothing derives them from the layout file; a CPU field
  added to the layout and to only one list fails only that test.
- [Low] tools/lib/lm/state_layout.rb: the model does not check that a
  device field with `bounds` has count 1; nothing breaks today.
- [Low] docs/microcode-engine.md (kept-code list),
  profiles/100/README.md (the `state.json` description),
  docs/microcode-notes/*.md: still name src/image/load.c, save.c,
  load_disk.c, tools/lm/checkpoint.c or `state.json`, which the version 3
  image code replaced (spec role).

- [Medium] profiles/100/devices.dl `devs_fields`, src/image/state_image.c
  `device_rules`, tools/lib/lm/state_image.rb `disk_controller` and
  `chaosnet`: the device record's cross-field rules (V4: the disk
  controller's reset condition and CCW cycle, the Chaosnet receive
  pointer, `receive_empty` and csr bit 15) are prose in `devs_fields`,
  so both readers restate them by hand and the samples choose their
  values; only `bounds` is machine-readable. Give each rule a
  machine-readable form the generator can emit (spec role).
- [Low] docs/state-contract.md 4.3 L2: the `short-devs` sample cuts DEVS
  to 4 bytes, which breaks F8 first; the samples cut it to 0, the only
  aligned length below 8. Fix the sample's text (spec role).
- [Low] docs/state-contract.md 3: the layout file's check reads each
  table row's width from a leading type or the first byte count the
  field cell states ("Magic, the 8 bytes"), not only a leading one as
  the text says, and treats "n frame records" and the section header's
  "The payload" rows as the record list and the end. Say so in the
  text (spec role).

- [Medium] src/image/state_core.c, Makefile check-seeded: the seeded
  failures of the load refusals (docs/state-contract.md 7, Load
  refusals: each refusal removed in turn from `lm_load_state`, and a
  loader that writes the recorded blocks before checking the overlay's
  capacity) are not built; tests/unit/test_state_core.c checks every
  refusal and the before-and-after comparison only against the real
  loader.
- [Medium] tests/integration, S2.3b: no gated test round-trips the
  oracle's version 3 exports. Add one that, when LM_REF holds a build
  that writes version 3, exports at a boundary and at a PROM address,
  runs `lm state --rewrite` and `lm cut --steps 0 --load-state` over
  each export (both must give its bytes back); it skips without one.
  `make check-g2` already compares `lm boot`'s images with boundary
  exports byte for byte.
- [Low] src/image/state_core.c, tools/lm/cut.c: a load stores every word
  of physical memory and a save scans it, and each harness step saves
  twice and loads once, hashing every image: about 10 ms a step from
  power-on and 1 s a step from a booted image of 23 MB. The harness
  windows stay short; a faster path (a store of whole frames, the
  image's digest kept from the writer) would allow longer ones.
- [Low] tools/gen-state-layout, tools/lm/state_diff.c: `lm state-diff`
  prints a field as bytes when it is wider than 8 bytes or its name ends
  in `name` (`is_bytes`); `state-image.dl` already types those fields
  `bytes`, but the generator drops the type. Emit it into
  `lm_state_field_t` and delete the name rule.
- [Low] tools/lm/state.c `lm state --rewrite`: a partial image that
  omits IMEM or DMEM is refused, since the writer hashes the machine's
  control store; take the contents to supply (`lm_state_view_supply`)
  as options when a fixture needs it.
- [Low] docs/state-contract.md 5: `lm_load_state` also takes the sizes
  of what it is given, `lm_load_state(core, image, size, limit, prom,
  prom_size, imem, imem_size, dmem, dmem_size)`, IMEM and DMEM in their
  sections' encoding; and it refuses an image that records its own
  blocks (zero identifier) while the core's overlay is persistent, as
  `overlay-generation`, which section 5 does not list. Say both in the
  contract (spec role).
- [Medium] docs/state-contract.md 7, tests/seeded: besides the load
  refusals, these section 7 seeds are not built: the facts reader that
  skips P2, each save refusal removed, and Resume after any step at
  each pending item's step in the H17 and H18 microprograms with its
  two seeds (a loader that drops the pending control-store write or the
  pending PROM-disable change). The cut harness's seed leaves MD out of
  the writer (plan S2.3b), not `md_word`.
- [Medium] include/lm/state_core.h, src/image/state_core.c: the core
  checks and rewrites the process's kept disk layer (`lm_disk_*`), not
  the store its disk controller was given, so a host whose controller
  reads another store passes the overlay checks against the wrong disk.
  Give the core the overlay it loads into (with S2.13's rewrite of the
  disk layer), so the loaded disk is the attached one by construction.
- [Low] include/lm/state_core.h: the save's 180 KB device-record
  scratch lives in `lm_state_core_t`; a writer that fills DEVS through
  a callback into its own payload would remove it.

### Machine description and load

- [Medium] profiles/100/cadr.dl, `m_sources` 13 and 22: `MCR1` reads
  reserved functional source 13 at control-store address 8541 and 22 at
  8645 (profiles/100/evidence/H12.md). T0 reads 0 for both, as usim does
  (src/cadr/functional.c, machine contract 4.1). Specify what the
  hardware reads (H2 vectors), and establish from the micro record
  whether either word executes, before the gate that runs past them; the
  H12 counter counts only forms OA modification builds and does not
  answer it (engine 4.5).


### Run loop and lockstep

- [Low] tests/unit/test_cadr_boundary.c
  `cadr_boundary_resumes_the_log_at_events_delivered_after_a_mouse_event`
  assigns the counters and the event index instead of saving and loading a
  state image, so it cannot catch an image that loses the switch bits or
  replays a delivered mouse event. Save into a fresh machine, load, and
  compare the resumed delivery with an uninterrupted run.
- [Low] tests/integration/test_s4_gc.rb: the session shows its two flips
  only on the reference's screens, read when the script was written; the
  test checks T0 against the reference, not that a flip happened, so a
  reference build that declined or never flipped would still pass. A
  spec-role fact naming the state word that counts flips would let it
  assert the count rises at 192000000 and again at 238000000 in the
  reference's images.
- [Low] tests/integration/test_lm_micro.rb
  `test_boot_delivers_host_time_when_it_resumes_after_saving_an_image`:
  passes if host time is delivered only once, before the first run. Check
  that vtime rises between each saved checkpoint and the stop, or drive a
  controlled clock, so each resume is shown to deliver.
- [Low] design.md 799-800, 828-831, docs/microcode-engine.md 1165, 1361, 1612:
  name `lm run`, `lm compare` (T0 from a state image against a reference
  trace) and `lm trace --micro`, which do not exist; the tree has
  `lm trace-compare` and `lm micro-record`. Decide whether tracing from a
  state image is still the target, and edit the design in place (spec role).
- [Low] docs/microcode-notes/pager-contract.md 14.1, docs/microcode-engine.md
  7.2: 14.1 lists what a checkpoint does not compare (free frames, the X2
  meters) while 7.2 says a field is excluded only by name with evidence and
  names none for memory. Spec role: name the exclusions in 7.2 with their
  evidence, or drop them from 14.1.
- [Medium] `src/host/wasm.c` and `tools/lm/micro_machine.c` each assemble
  the same machine (memory size, Chaosnet address, the order of the
  device inits, deterministic time, the overlay). `check-g2w` catches a
  divergence, but one owner in the core, taking caller-owned buffers,
  would leave each host only its allocation and I/O; S5.1's worker is
  the third host and the moment to do it.
- [Medium] `tests/wasm/selftest.mjs`: `check` covers only `lm_create`'s
  refusals that need no disk label. A successful create, the overlay and
  event-log refusals, `lm_run`'s budget and boundary stops, a save and
  the overlay-full `FAULT` are exercised only by `check-g2w`, which needs
  the release disk. A labelled disk synthesised in the self-test's
  `lm_host.disk_read` (a T-80 label, zeros elsewhere) would cover them.
- [Low] `src/host/wasm.c`: the stop report exports only cause, upc and
  word, not an ACCESS stop's request and access, so a `FAULT` under Wasm
  is reported less precisely than `lm boot`'s `print_stop_detail`.

- [Medium] src/cadr/run.c `deliver_input`: the run loop trusts its
  `lm_cadr_run_t` `log` (include/lm/cadr.h states the rule): a word the
  board refuses (wider than 24 bits) is counted delivered with no
  report, as is a mouse event out of range or an event of no known
  `kind`, a boot word raises the boot signal inside the boundary's work,
  and the count order is not checked. Only the tools'
  reader (`lm_event_log_keys`) checks a log, so a second builder (the
  browser host) must repeat it. Stop the run with a precise report at
  the first such event as it becomes due, so the rule holds by
  construction.
- [Medium] src/cadr/run.c `deliver_input`, src/core/events.c
  `lm_event_log_keys`: the run loop delivers logged keyboard words and
  mouse events only,
  so `--events` refuses a log holding a `chaos` event, such as the TIME
  answer a `start_time` run records; the reference delivers words and
  packets as one ordered log (device contract 7.2). Give
  `lm_cadr_event_t` a packet kind offered to the Chaosnet interface while
  `receive_empty` is set, with the word-blocks-packet order.
- [Low] src/cadr/run.c `lm_cadr_take_record`: `pc` is LC minus 2, which
  is the dispatched macroinstruction only when no stream advance is due
  in the boundary step. Microcode 323 never has one due there (machine
  contract 10.2; evidence/H17.md, The boundary), a reading of the source
  that no run checks. Give `lm_cadr_take_record` a distinct result
  when the pending group has an advance due, and have the digest loop
  (`run.c` near 380), which skips any other result, stop with a
  precise report on it rather than drop the record.
- [Medium] src/cadr/run.c `lm_cadr_take_record`: its lookup can compute
  the digest uncharged, so a tool that calls it after a control-store
  change shifts later slices' budget. Give fetch.c a lookup that answers
  only from the kept digest and use it there, so every computing lookup
  is the run loop's by construction.
- [Medium] src/cadr/run.c: lm_cadr_run makes a lookup before any
  non-misc-2 DISPATCH, not only one through a record's boundary address
  (engine 3.6), so an interactive microprogram that rewrites the control
  store and dispatches pays a digest each pass. Keep the set of record
  boundary addresses in fetch.c and look up only for those. Make one
  lookup per iteration for both the boundary and the time rule.
- [Low] src/cadr/run.c `next_word` repeats lm_step's fetch and OA rule
  (step.c, step 1-2); share one helper. The `NO_MICROLOAD` report ORs OA
  into an inhibited step's word, which lm_step would not.
- [Low] tools/lm/trace.c: no step limit when boundary `count` is never
  reached; the final D line's step is the last record's, unconfirmed
  against a reference run that exits between boundaries.
- [Low] tools/lib/lm/gen/microload_table.rb: two entries with one digest
  are not refused (the lookup takes the first).
- [Low] tools/micro-lockstep: the reference run gets a fixed 300 s
  (`run-usim.sh` argument), which ends it near step 3,340,000,000, so no
  window past that can be compared; T0 agrees with usim ef9d5d9 over steps
  0 to 3,000,000,000 (digest interval 1,048,576). Make the limit an option
  so a later divergence can be found.

### Devices

- [Low] profiles/100/devices.dl and cadr.dl `confirm` marks that
  name H11 (the `bus_reset` entries, `interrupt_control` `bus_reset` and
  the disk controller's register entries) still name "lockstep over the
  boot" as what confirms them. That lockstep has run
  (`profiles/100/evidence/H11.md`) and cannot separate T0 from usim where
  T0 follows usim's rule; rewrite each to the schematic sheet or the
  unreached path that remains. Spec role.
- [Low] H9c (engine 4.5): count PROM-disable changes after step
  1,352,364 on T0 over the G2 and S4 sessions, to show whether any write
  of the mode register meets the fetch-timing rule outside the writes a
  source search finds (`profiles/100/evidence/H9.md` section 4).
- [Low] docs/device-contract.md 8.3 display polarity: the contract
  says a 1 bit shows white on black with mode bit 2 clear, and the cold
  boot leaves the mode register 0 (`lm boot --boundaries 150000000`
  prints `tv mode 0`), so its date prompt would show as white text on a
  black screen. If the CADR's usual dark-on-light screen is what this
  boot shows, the polarity is the other way. Spec role: confirm it from
  the schematics before the browser display (S4) chooses its colours.

- [Low] src/cadr/disk.c `move_page`: a read whose page does not exist
  calls the store before the page check and is not charged to the budget
  (at most one block per START); count each store read or write inside
  `move_page`.
- [Medium] include/lm/cadr_bus.h `work`: the budget charge for device work
  holds only for buses made by `lm_cadr_memory_bus`; a bus that wraps
  `memory_call` must pass `.work` on by hand. When a second production
  bus appears, have each bus call report its work through an
  out-parameter that `lm_step` sums, so any wrapper passes it on by
  returning the inner result.
- [Low] src/cadr/iob.c: the board holds its own `lm_cadr_t` pointer for
  the counts and the time mode. Pass the machine to the device entry
  points (`lm_cadr_device_fn_t`, tick, timer, offer) instead of storing
  it.
- [Medium] include/lm/cadr.h `lm_cadr_boot_signal`: public, it returns the
  boot word for the caller to forward, so a host that calls it instead of
  `lm_cadr_iob_boot` boots with no keyboard word and a warm boot becomes
  cold. Make `lm_cadr_iob_boot` the one public boot (S3.4a).
- [Low] src/cadr/iob.c interval timer: a write of 0 at `vtime` 0 makes
  `timer_due` 0, which means disarmed, so vector 274 is lost; the usim
  fork fires it at the next boundary. Reachable only before the first
  boundary; settle in device contract 7.4 (`interval_timer`).
- [Low] src/dev/disk.c `lm_disk_attach` accepts a base image shorter
  than the label, which device contract 6.1 says the attach refuses. The
  disk controller refuses it when the host passes the image's real block
  count as the store's `blocks` (tools/lm/micro_machine.c does); a host
  that passes the label's count would instead stop FAULT at the first
  missing block. Refuse it in the disk layer.
- [Low] include/lm/cadr_memory.h `LM_CADR_UNIBUS_CHAOS_FIRST`/`LAST`,
  src/cadr/chaos.c `REG_`: the Chaosnet interface's range and register
  addresses are written by hand; cadr.dl has no range of its own for
  them (they lie inside `iob`) and nothing ties them to devices.dl
  `chaosnet` `registers`. Give cadr.dl a `chaosnet` range (a
  `cadr_address_range` fact; specification role) so the route comes from
  the generated table, or have tests/tools/test_profile_devices.rb check
  the constants.

- [Medium] Chaosnet reception can stop for good (`docs/device-contract.md` 9.2): a reset or receiver clear with a packet unread leaves `receive_empty` clear, and a host packet over 377 words leaves words unread. Decide whether the host bounds packets to the Chaosnet maximum or the clear steps set `receive_empty` (a usim deviation visible only in that state).
- [Medium] src/dev/disk.c, docs/device-contract.md 9: design 10.2's
  write-behind persistence needs the overlay blocks written since the
  host's last pass (a dirty mark a write sets and the host clears between
  slices); neither the device contract's interfaces nor the disk layer
  have one. Specify and add it with the browser host.

### Kept code awaiting its rewrite

- [Low] src/core/mem.c, include/lm/mem.h: the engine has its own
  physical store, `lm_cadr_physical_t` (include/lm/cadr_memory.h,
  src/cadr/memory.c), beside the kept memory layer, where plan S2.13
  has the store rewritten in place. The version 3 loader does not use
  the kept layer, but the kept device layer (src/dev, whose disk overlay
  the loader and the tools use), include/lm/interp.h, include/lm/state.h,
  tools/lm/lockstep.c and their unit tests still include it. Delete
  src/core/mem.c and include/lm/mem.h with the rewrite that removes the
  last of these, so the tree has one physical store. Removal plan, one
  commit each, nothing the engine runs changing:
  1. Delete the kept device models (src/dev/devices.c, chaos.c,
     dev_internal.h, include/lm/device_record.h, their half of
     include/lm/devices.h, tests/unit/test_dev_devices.c and
     test_dev_chaos.c): nothing outside them calls them; src/cadr has
     the register-level models and the version 3 DEVS section.
  2. Move the disk overlay's declarations from include/lm/devices.h to
     include/lm/disk_overlay.h, without include/lm/interp.h, and delete
     its paging partition (`lm_disk_set_paging`, `lm_disk_paging`),
     which only the deleted pager read.
  3. Delete `lm_record_take` from tools/lm/lockstep.c (the
     macroinstruction boundary record, no caller; the micro lockstep
     uses tools/lm/micro_record.c), move the event types to
     include/lm/events.h, and delete include/lm/interp.h and
     include/lm/state.h.
  4. Delete src/core/mem.c, include/lm/mem.h, src/core/pht.c,
     include/lm/pht.h, tests/unit/test_mem.c, test_resident.c,
     test_transport.c and test_pht.h, and the transport table only
     mem.c reads (include/lm/transport_table.h and its generator).
- [Medium] src/core/mem.c `lm_mem_set_device`, src/dev/devices.c: a device
  installed with `LM_DEVICE_READS_PURE` (the X-bus handler) is trusted:
  the funnel does not stop a handler that writes from inside such a read.
  Check the declaration, or drop the flag, in S2.6a's rewrite of mem.c.
- [Low] src/dev/disk.c `lm_disk_set_paging`, `lm_disk_attach`: that the
  paging partition lies inside the disk is not checked when the
  partition is declared after the disk is attached; check in both orders.
- [Low] src/core/mem.c `lm_mem_write_tested`, `lm_mem_write_test`: which
  raw stores run the write test is a list of call sites each caller must
  remember. S2.6a's rewrite gives the memory layer one tested store and
  one untested store, named for what they do.
- [Low] profiles/100/evidence/S0.7.md: `A-TV-CLOCK-COUNTER` and
  `A-DISK-IDLE-TIME` are zero in both S0.7 exports, although the 60 Hz
  handler updates them; find out whether the reference runs that path.
- [Medium] tools/lm/lockstep.c: the comparison library has no caller
  until S2.7c returns `lm compare`.
- [Low] src/core/mem.c, include/lm/mem.h: the pager hooks
  (`lm_mem_set_pager`, `lm_mem_stop_pager`, `pager_takes`, `LM_MEM_PAGER`,
  `lm_xlate_get`) are unreached; S2.6a's rewrite of mem.c removes them,
  and with them src/core/pht.c.
- [Low] include/lm/interp.h, include/lm/state.h,
  src/dev/disk.c, src/dev/chaos.c, src/dev/devices.c,
  tests/unit/test_lockstep.c: dead declarations and leftovers:
  `LM_MICRO_STACK_DEPTH`, the tokens and the activation in interp.h; the
  enum named `lm_run` and the unused `lm_stop_t` fields in state.h;
  includes that nothing uses in save.c, disk.c, chaos.c, devices.c and
  test_lockstep.c; comments that describe behaviour the code no longer has in
  devices.h, events.h, lockstep.h, pht.h and load.c. Remove them.
- [Low] src/dev/chaos.c, src/dev/devices.c, src/dev/dev_internal.h,
  include/lm/devices.h `lm_chaos_*`, tests/unit/test_dev_chaos.c: the kept
  Chaosnet model (255- and 253-word buffers, a record of its own) is
  superseded by src/cadr/chaos.c and reached only through the kept device
  layer. Delete it with that layer, so one model of the interface is built.

## Security residuals

- [Low] src/cadr/disk.c, docs/microcode-engine.md 9.3: one START can move
  the whole disk inside a single step (about 257 MiB for the release
  disk); the budget charges it afterwards but cannot split it. The
  geometry is bounded by the `LM_CADR_DISK_*_MAX` limits and the host's
  image-size limit. State the worst-case time of one step in 9.3, or end
  a transfer's step after a fixed number of blocks if a host needs a
  tighter slice.
- [Medium] reference: plan S0.2's "boot reproduced on a second checkout"
  needs the usim fork to be reachable from another machine; it has no
  public URL yet (`reference/usim.pin`).
- [Medium] docs/device-contract.md 2.1, docs/state-contract.md 3.8: the
  device record keeps buffer words past each buffer's length (stale
  Chaosnet packets, TV and keyboard residue), so a shared state image can
  carry earlier network traffic. If the guest cannot read past a length
  (device contract 9), the writer zeroes those words and the reader rejects
  nonzero ones, by construction; otherwise state which words are guest
  visible and keep only those. Chaosnet `transmit_buffer[2]` is guest
  visible whatever `transmit_pointer` is: a transmission with the pointer
  below 2 routes on it (device contract 9.4), so zeroing it on save would
  change routing after a restore.

## Planned features

- [Medium] tests/integration/test_s4_windows.rb: S4.2's scripted pointer
session (plan.md) is not written: test_s4_windows.rb drives the window
system from the keyboard only, and check-mouse-lockstep compares device
state only, at an idle Listener where the guest does not read the
counters.
docs/todo-mouse.md section 2 sketches it: run `(si:setup-cpt)`, home
the cursor, move it,
  click the right button twice for the System menu, and compare in
  lockstep with the reference.
- [Low] tools/lm/micro_machine.c, include/lm/cadr_chaos.h: no Chaosnet
  peer is attached (`lm_cadr_chaos_host_t` `transmit` NULL, nothing calls
  `lm_cadr_chaos_offer`), so the machine sees only its own loopback and
  self-addressed packets, while the reference's local backend answers
  STATUS, TIME and UPTIME (docs/reference.md). Add the peer and logged
  packets with the event package (plan S3.4, S4.4).
- [Low] tests/fuzz/fuzz_events.c: asks the event source for ascending
  indexes only, so the kept event of tools/lm/events.c (the same index
  again, a lower index while one is kept) is not fuzzed. Drive the index
  sequence from the fuzz input.

- [Low] profiles/100/catalog: `MISC 424 FLOAT` is declared with two
  arguments (`defmic` 308, "exist only for old code") but its routine
  `XFLOAT` reads only the word at `sp`; nothing in the traced runs
  executes it. Decide whether to specify it as the microcode runs it or
  leave it stopping.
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
- [Low] profiles/100/transport.json `trap_restart`, README transport
  section: the table does not record that `TRANS-REALLY-TRAP` pushes the
  trapping word's pointer and data type as two fixnums before the trap
  and pops them on restart (sys/ucadr/uc-transporter.lisp 143-151;
  docs/microcode-notes/instruction-contract.md 4.1 states it). Extract and check it.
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

- [Medium] src/image/disk.c, profiles/100/disk.dl: band pages in the
  compressed (512) and incremental (513) formats are not decoded;
  `lm_band_check_page_format` reports them as unsupported. `LOD2` is
  compressed, so direct boot needs this. Needs a specification-role table
  of the page formats (from the band reader in the release) and a decoder
  implemented from it.
- [Low] src/image/band.c: incremental bands (format 513) are refused.
  docs/band-format.md describes the layout, but no incremental band has
  been checked against data (E11 open item). Decode them once `usim` has
  saved one and E11 records it.
- [Low] tools/lm/label.c, profiles/100/disk.dl: `lm label` prints band
  headers for partitions named `LOD...`, the release disk's naming. The
  table does not say how the system tells a band partition from others;
  extract that rule and use it instead of the prefix.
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
