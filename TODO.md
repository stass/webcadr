# TODO

Open work, by category. Each item has a severity and a component. Closed
items are deleted; git history is the record.

## Inside view: observation reader (src/observe/)

* [Medium] src/observe/observe.c: the A and M addresses of microcode 323 (counters, collector, region tables, A-QCSTKG, M-FLAGS) are constants, gated only on some microload record being held; carry them in the microload record (profiles/100/strata/ucode.dl) so a second record cannot read the wrong words.
* [Medium] tests/fuzz/fuzz_observe.c has no seed corpus and no section-walking oracle; add seeds with a valid page hash table, FEF, symbol and list, and check part order, lengths and printable names.
* [Low] Inside-view core tests (docs/inside-view.md 13) not yet written: the seeded register-writing part, `lm_micro_pc` against a state image saved at a BUDGET stop, the Function part against the note experiment's values, and the deterministic watched-run equality under T0 and T1 (with the run loop's tail call).
* [Low] web/inside-micro.ts: the Microcode map draws a word with no samples and a word the microload does not load alike, in the paper colour; docs/inside-view.md 7.2 draws the latter in the case colour. The page has no record of which words are loaded: a loaded-words bitmap built from MCR1's control-store form beside `ucode-labels-323.txt` would give it. I2 and I7 (docs/inside-view.md 15) are not yet run, so the map carries the fallback caption.
* [Low] web/page.ts: the routine names are used on the release disk's machine (`microload(disk.kind === "release")`), standing in for docs/inside-view.md 7.2's check of the control store's digest: a guest that loads another microload from the release disk would be named wrongly, and a picked copy of the release disk gets addresses only. The worker could report whether the loaded control store's digest (the one T1's key is checked against) is microcode 323's.
* [Low] web/inside-regs.ts: the Registers boards show tagged words (A-QCSTKG, M-AP) in octal only; docs/inside-view.md 7.3 also shows them decoded (data type, cdr code, pointer) by the core's word table, which the page does not have.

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
- [Low] usim fork (`sdl3-keyboard-cadet-scancodes.defs`, the names `key
  NAME` reads): `call` is 0o100, the Macro key's number (Call is 0o107,
  as its own `cadet.defs` says), `repeat` is 0o0 (Repeat is 0o115), and
  only the left key of each shifting pair has a name. Scripts press
  those keys by their raw words (`profiles/100/strata/keyboard.dl`, rule
  `kbd_recording`); correcting the names and adding `right_shift` and
  the like would let a script name every key.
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
- [Medium] profiles/100 (`cite_file(doc: usim, ...)` in `devices.dl` and the
  fork line numbers the docs cite): nothing checks a cited range against the
  pinned fork, so moving `reference/usim.pin` leaves ranges pointing at
  unrelated code unless each is remapped by hand. Record each cited range's
  text digest and have the profile check compare it with the pinned commit
  when `LM_USIM_REPO` is set, so a repin fails loudly.
- [Low] usim fork: the `errx` stops end the process
  without closing the trace and micro records, so a run that stops that
  way leaves them truncated. Close them on the stop path.
- [Medium] usim fork: every path that delivers a Chaosnet packet (the
  local, `udp` and daemon polls, `uch11_xmit_pkt`'s own packets and the
  adapter's logged packets) writes the receive buffer and tests it empty
  in its own way or not at all (`uch11_xmit_pkt` overwrites it), and the adapter infers a delivered packet from the
  buffer going from empty to full. One receive entry point that every
  path calls would make the recording rule hold by construction rather
  than by each path following it.
- [Low] E12 (`profiles/100/evidence/E12.md`, Open): the 60-cycle
  handler's Chaosnet retry, disk idle count and sequence-break clock run
  at an idle Listener only after `(si:setup-cpt)` sets the TV's interrupt
  enable (E12, Idle mouse tracking); a watched run (method in E12) of
  such a session would observe them and settle the clock row.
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
- [Medium] tests/web/peer-core.test.mjs, tests/browser/peer.test.mjs: the
  page session checks that the guest's read fetched and verified its
  entry, not what the guest did with it (no screen text is read), and no
  Wasm test drives `lm_pack_fetched` with corrupted staged bytes or
  `lm_pack_fetch_failed` on an outstanding fetch (the native pack tests
  do). Check a guest-visible result of the load, and serve one session a
  corrupted entry.
- [Medium] web/asset-manifest.ts, web/worker.ts: the release pack is
  served as `assets/sys-100-0.lmpk`, not under the content-hashed name
  docs/chaosnet-peer.md 6.5 and design 14 give it (plan S7.5 hashes every
  file), so a deploy that replaces it breaks `LOCAL-FILE` in open tabs
  until reload (the validator and digest checks refuse the new bytes).
- [Low] web/pack.ts PackFetcher: each request posts a notice, and the
  page keeps a bounded list, so a long session pushes out the start's
  notices; count requests in the status line instead.
- [Low] src/peer/file.c, docs/chaosnet-peer.md 5.3 and 5.6: OPEN READ
  and an input `CLOSE` find their data connection by either handle, so
  a `CLOSE` on `O<nnnn>` with no output open stops an input streaming on
  that connection; require the `I` handle as OPEN WRITE requires `O`.
  `ESTIMATED-LENGTH` is compared with the byte limit in binary mode too;
  section 5.6 does not say whether the guest counts 16-bit elements
  there (only the failure path changes). The rule of one component not
  starting with `.` is checked twice (`src/peer/upload.c`,
  `download_name` in `src/peer/file.c`); section 6.1 wants one function.
- [Medium] tests/fuzz/fuzz_pack.c, fuzz_peer.c: the lazy store's fuzzing
  reads every entry before taking any fetch, so read-ahead is never
  fuzzed, and completes fetches in order; `fuzz_peer` mounts only a whole
  pack, so the FILE layer's pending path is not fuzzed. Interleave
  input-chosen reads, fetches, supplies, failures and peer steps, and
  mount a lazy pack in `fuzz_peer` (unit tests cover each path once).
- [Medium] docs/chaosnet-peer.md section 5.8 and 11,
  `tests/integration/test_s4_peer_dir.rb`: the peer answers `DIRECTORY`
  and `COMPLETE` (unit-tested), but no session has shown the guest
  parse a listing or send `COMPLETE`. The listing session of section 11
  (`listf`, `fs:directory-list` written to `/download/`, `COPY-FILE` of a
  QFASL file without `:CHARACTERS`, `fs:complete-pathname`) is not
  written, so section 5.8's provisional rows (the guest's reading of a
  record, the `COMPLETE` string line) stay open. Write it, then do P12
  of section 13 (plan S7.2).
- [Low] usim fork, `adapter-events.c`: the exported `events_delivered`
  counts only the replayed log's events and is 0 while recording, so an
  image the reference exports while polling the peer does not resume
  from its record (docs/chaosnet-peer.md sections 3.1 and 9). Count
  every input the adapter records, as T0 does.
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
  rule keeps unread (`profiles/100/strata/devices.dl` chaos `csr`). Write 017000
  to the CSR in an oracle run with no packet moving and read it back; the
  bits of 9-12 that do not stick are the mask.
- [Low] usim fork (`adapter-export.c` `adapter_export_after_step`):
  `export_upc` triggers only on an I-memory word, so no state of the PROM
  run can be exported, while engine 7.5 asks for an image at a micro-PC.
  Accept a PROM address too (the fetch source then selects it).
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

- [Low] design.md 3.2 (table row for `isa`, and E2), docs/microcode-engine.md
  appendix A.2: both name the lockstep divergence report as a consumer of
  the isa tables, but no divergence-report code reads them
  (tools/lm/micro_record.c includes no decode header). Specification role:
  decide whether the report should show the macroinstruction a divergence
  falls in (then it gains the decode need) or the documents drop it.
- [Low] tests/tools/test_*_rules.rb, test_profile_keyboard.rb: the same
  `test_every_constraint_has_a_case` body is copied into ten suites and
  scans its own source text, so a commented-out case still counts. Move
  it into tests/tools/strata_findings.rb as one helper that collects the
  labels the cases assert at run time.
- [Medium] tools/lib/lm/profile/facts.rb: `fill` decides how to continue a
  fact by reading back the text it has already laid out; build each
  fact's lines from its structured arguments instead (the output stays
  byte-identical, which regenerating the tables confirms).
- [Low] tests/tools/test_isa_rules.rb, test_objects_rules.rb: their
  declaration sweeps are a variant of tests/tools/strata_declarations.rb's
  (`declared_columns`, `second_row(relation, key)`, a sweep of `one`
  relations), which the device, layout and fef suites include. Include the
  shared module instead, keeping any check it lacks, so a change to the
  sweeps is made once.
- [Low] profiles/100/sources.lock, docs/compatibility.md: the CADR
  schematics index (design.md reference 3) and its sheet images, which
  compatibility.md cites as `board/sheet`, have no `sources.lock` entry,
  so the citations name an unpinned page. Pin the index and the cited
  sheets with their digests.
- [Low] include/lm/address_layout.h, tools/lib/lm/gen/address_layout.rb:
  the windows (`LM_WINDOW_BASE`, `LM_WINDOWS`, `LM_WINDOW_ALIASES`), the
  M-memory size and the page hash table entry fields: no C code reads
  them, and the header's comment (address_layout.rb's emitted text, and
  its `map_halts` justification) still describes an access funnel that
  routes through xlate and windows. Drop them and their checks (among
  them the io window aliases, whose windows `strata/rules/io.dl`
  checks, and the `layout.dl` `page_hash_table` status marks) from the generator, or name the engine
  code that will read them and say so in the comment.
- [Low] tools/lib/lm/profile/isa.rb (`mark_repeated`),
  tools/lib/lm/profile/isa_facts.rb, strata/rules/isa.dl (`lap_repeated`): the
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
- [Medium] profiles/100/strata/rules/fef.dl: an accessor of a field the fef
  table does not define (`FEF-LENGTH` reads `%%Q-POINTER`, from the word
  table) has its byte checked only to fit the word, so a wrong position or
  size passes and reaches `LM_FEF_LENGTH_POS`/`_MASK`. Check it against
  word.dl's field (load word.dl's facts beside fef.dl, or have
  gen-fef-layout compare it with LM::Word).
- [Medium] profiles/100/strata/rules/fef.dl (`fef_anchor`),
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
- [Low] profiles/100/strata/rules/fef.dl: annotation rows are not tied to the
  records they annotate (`fef_init_option_holds` to an init option,
  `fef_source_label`/`_role`/`_syntax` to a derived_from source,
  `fef_conflict_option` to a conflict), and a mark on an id the loader
  does not read back (a fast type, a dispatch entry, a field list's
  header) is accepted and lost. The mapping never writes either; a
  hand-edited fef.dl could.
- [Medium] profiles/100/strata/rules/isa.dl: `field_of_variable` and
  `field_of_value` accept a tested field inside any read of its variable
  (`isa_inside`), in any function and word, not the read the condition's
  function makes: OP is read 9,4 and 9,5, so a narrow OP test at bit 10
  passes on the wide read. Join the condition to its own function's read
  (the length clauses' OP and DISP are pinned by `length_opcode` and
  `length_displacement`).
- [Medium] profiles/100/strata/rules/isa.dl, tools/lib/lm/isa.rb (`dispatch`,
  `source_header`): no rule requires the three dispatch sections
  (`DISPATCHES`), so a strata/isa.dl without `isa_branches` passes the rules and
  the loader raises NoMethodError instead of LM::Error. Require each
  section by rule and have the loader raise LM::Error.
- [Low] profiles/100/strata/rules/isa.dl (`isa_micro_test`): the tested register
  is not tied to the register the cited load writes (the load source
  records only its field). Record the load's register to tie them.
- [Medium] profiles/100/strata/rules/isa.dl, tools/lib/lm/catalog/decoder.rb: an
  extra opcode cited in `misc_encoding`'s derived_from loads, and the
  catalog decoder (`misc_clause?`) then reads that opcode as MISC. Require
  every cited opcode word to be `misc` or `misc1 + extension`, or have the
  decoder take its misc opcodes from those two words.
- [Medium] profiles/100/strata/rules/layout.dl: the wired map word (`map_bits`)
  is not related to its `byte_values` or to its decoded access, status and
  meta fields, so a contradicting word loads; state it field by field with
  `shr`, or as the `sum` of its fields shifted into place.
- [Medium] tools/lib/lm/profile/io.rb, profiles/100/strata/io.dl: the io table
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
  observed, the TV frame buffer address and geometry are observed, the
  microcode mouse path's results are observed in state images (E12, The
  pointer session), and the Chaosnet buffer path is still unobserved.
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
- [Low] profiles/100/strata/rules/disk.dl, tools/lib/lm/profile/disk.rb: checks
  neither form makes. Fixed descriptor fields may overlap; nothing ties the
  version test to the high halfword or to the label's `written` value;
  `disk_read_check_characters` may sit on a test that is not of the check
  word; `disk_cited_text` and `disk_cited_halfword` are not tied to the
  check word and tests they mirror.
- [Low] tools/lib/lm/disk.rb, profiles/100/strata/rules/disk.dl: descriptor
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
- [Low] profiles/100/strata/rules/disk.dl: `disk_partition_table` names its count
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
  ...))` setting it would go unnoticed (none in the release).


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
- [Medium] profiles/100/strata/isa.dl: the mapped instance-variable index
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
  (strata/misc.dl names them INTERNAL-FLOOR-1 and -2). The module also reads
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
- [Low] profiles/100/strata/isa.dl: the opcode, register and branch dispatch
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
- [Medium] profiles/100/strata/ucode.dl: the closed token set of design 5.4 at 52fa4de has a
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
  REGION-LIST-THREAD). strata/rules/objects.dl checks each number name alone, so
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
- [Medium] profiles/100/strata/objects.dl: the `elements_per_q` of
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
  `c_string` helpers (catalog_rows, fef_layout) apply two escaping
  rules: pick one and move it into `Emit`.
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
  disassembler's count, number - 127 (`operations`), while strata/misc.dl names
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
- [Low] src/isa/decode.c: `isa_required` (strata/isa.dl) is not
  applied: a misc instruction with a destination its entry does not allow
  decodes legal.

### Build

- [Low] tools/gen-cadr-tables: `src/cadr/alu_table.h` and
  `include/lm/cadr_table.h` lack the SPDX and copyright header the
  project requires of its files; have the generator write it.
- [Low] tools/lm/main.c: a command row pairs each option name with an id
  from the command's enum by hand, and every enum starts at 0, so an id
  taken from another command's enum is read as a different option. Declare
  each command's options once, name and id together, in its header, and
  build the row from that declaration.
- [Low] .github/workflows/ci.yml: `cargo install` compiles wasm-tools from
  source on every run. Download the release binary instead and check it
  against a SHA-256 recorded in the workflow.
- [Low] Makefile `check-repro`: both builds use the same checkout, host and
  user, so output that embeds the checkout path or host details passes.
  Build the second copy from a `git worktree` at another path, with a
  different `TZ` and umask.
- [Low] profiles/100/strata/rules: constraint labels
  are unique per file only; `field_in_word` is in both
  strata/rules/layout.dl and strata/rules/word.dl, so a program naming
  both fails with "label ... is
  used twice" (section 4 of docs/profile-datalog.md names both files of a
  table whose checks read another). Prefix the labels with their table
  and add a test that no label repeats across rules files.
- [Medium] tools/lib/lm/microload.rb: its memory sizes are constants read
  from `LM::Cadr.profile` when the file is required, so every requirer
  (`tools/uasm --read`, `tools/extract-microload`, test_microload) pays a
  Strata check of the table, and a broken `cadr.dl` fails them at
  require time outside their error handling, though `--read` never uses
  the table. Read the sizes through a memoised module method instead,
  turning `IMEM_WORDS`, `DMEM_WORDS`, `SIZES`, `LIMITS` and the word limits
  into calls; `tools/ucode-census` with another PROFILE_DIR also decodes
  with that profile but sizes from profiles/100.

### T1 emitter

- [Medium] S6.7, docs/design-ucode-compiler.md 12: the side reports
  remain: usim, T0 native, the browsers (Chromium on the page: 21.7 M
  steps/s with T1 against 12.8 M with `?tier=0`, idle and while typing
  `(fact 1000)`; Firefox and WebKit unmeasured) and P3 in the browsers.
  The three workloads (`webcadr-results/2026-12-05-s6.1b-workloads/README.md`,
  results commit `edeec8a`) ran on a shared host, not the quiet host
  section 12 asks for, and the boot clears the bar by 0.05: a quiet rerun
  of the boot would firm the verdict.

- [Medium] web/t1.ts offerT1, tools/wasm-boot.mjs offerT1, tests/wasm/t1.mjs:
  section 7's steps 3 to 6 (key, claim, instantiate, offer) are written
  three times, so the measurements and the system test could load the
  module differently from the page. Export them from web/t1.ts and have
  both Node tools import them.
- [Medium] web/t1.ts, tests/browser/tier.test.mjs: P3's start-up
  allowance (docs/design-ucode-compiler.md 7, 13) is not measured; the
  browser test only waits for compiled steps. Have the worker report the
  time from the asset's bytes in memory to lm_t1_offer returning, and
  record it in Chromium, Firefox and WebKit.
- [Medium] tests/wasm/t1_programs.c: the generated microprograms cover
  ALU and BYTE forms, the transfers, MD in a tail, the status, the
  stream advance, a control-store and a dispatch-memory write, but not
  every word class of section 10's generator, functional sources and
  destinations in particular; each such class wants a program run under
  both modules.
- [Medium] Hostile input row of docs/design-ucode-compiler.md 11: no
  build of tests/fuzz/fuzz_aot.c with LM_T1_SEEDED exists. Add a seed
  that skips `put_bytes`'s capacity test in src/aot/emit.h (the row's
  unchecked append; MODULE_FULL_IGNORED keeps every append checked) and
  a seeded fuzz build that runs it and FORM_LEAVES_A_VALUE under the
  sanitizers in the pre-landing sanitizer and fuzz runs.
- [Medium] Key and ABI row of docs/design-ucode-compiler.md 11: the
  seeded Wasm build with one table offset changed is not built, and
  tests/tools/test_t1_abi.rb checks only that the offsets-and-types
  generator keeps the version, not that the loader then admits the
  module emitted before the edit.
- [Medium] tests/wasm/t1.mjs `view`: the terminal comparison covers the
  stop's status, cause, upc and word but not its request or access
  (address, write, detail), which the Wasm core does not export
  (src/host/wasm.c) and the state digest excludes; export them and
  compare the whole stop record.
- [Medium] tests/seeded/t1-seeded: a `programs` seed is caught by the
  first program that differs, not by the one its row names;
  REGISTER_STORED_BEFORE_FAULT changes the unimplemented program too, so
  it can count as caught without the fault program's comparison. Let
  t1.mjs run one named program and give each such seed its program.
- [Medium] tests/wasm/t1_programs.c `forms`: each inline form runs on one
  operand pair, not over section 11's boundary and pseudo-random vector
  set, and the M-memory fill skips the edge values; run each form over
  the vectors.
- [Medium] Passing cases of docs/design-ucode-compiler.md 11 that no
  harness runs with a module in force: a transfer at 16,383 whose tail at
  address 0 executes (tests/unit/test_aot.c checks only the emitted
  code), the Stale words row, and the offer after a state load and after
  a boot signal. tests/wasm/t1.mjs requires only that the boot retires
  some step in blocks, not section 12's compiled share.

- [Low] src/aot/emit.h `put_store`: section 10's rule that every store is
  at an interface-table row plus a masked index holds only while each
  caller pushes `put_base` of the same field first. Its eleven call sites,
  seven in emit.c and four in forms.c, pair correctly. A routine that
  emits base, value and store together would make it hold by
  construction.
- [Low] src/aot/forms.c: design 5.4 names JUMP rows (the bit test and
  the conditions on the two sources or the page-fault flag; the branch's
  `unpc` and `inhibit`) that the table does not have, so every compiled
  JUMP calls `JUMP_CONDITION` and `JUMP_TRANSFER`. By 5.4 rule 4, measure
  the share of steps that call them (the report weighted by H13) and add
  the rows the measurement asks for, with the forms test (S6.6); the
  page-fault condition needs a machine-field row for `page_fault`.
- [Low] src/aot module size (P2): MCR1's module is 4,503,478 bytes with
  every class compiled, 54% of the bound. A further saving is to emit
  simplified ALU terms (SETM is `(m & ~a) | (m & a)` today).
- [Low] src/image/state_core.c `lm_state_digest`: the scratch is cleared
  only after a successful write. A writer rule that refuses after
  serializing (C4, a count past `LM_STATE_COUNT_LIMIT` once a step is
  retired) leaves the refused image in it. Clear the written span on that
  path too, with a regression that drives the late refusal.

### Core words

- [Low] docs/microcode-notes/instruction-contract.md 62, 1697: "the CADR's
  map ignores the carry" rests on an experiment the deleted transport
  table recorded, not on the lines it cited; confirm it with a lockstep
  vector or a hardware-document citation. profiles/100/evidence/
  trans-monitor.md is linked from nothing and no contract states its
  I-ARG bit-0 fact for `TRANS-MONITOR`: link it from U5 or 4.1.
- [Low] tools/lib/lm/gen/word_table.rb, profiles/100/strata/rules/word.dl:
  `lm_array_elements_per_q` and `lm_array_bits_per_element` hold 0 both
  where word.dl gives NIL (an `array_type_entry` without an
  `array_type_value`) and where it has no row, and the rules accept a
  defined array type with no row (ART-ERROR has none). A dropped row thus
  becomes a silent 0 that a length computation may divide by. Require a
  row for every defined type except an explicitly named one, or emit a
  separate "has entry" table.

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
- [Low] docs/microcode-notes/*.md: still name src/image/load.c, save.c,
  load_disk.c, tools/lm/checkpoint.c or `state.json`, which the version 3
  image code replaced (spec role).

- [Medium] profiles/100/strata/devices.dl `devs_fields`, src/image/state_image.c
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
  runs `lm dev state --rewrite` and `lm dev cut --steps 0 --load-state` over
  each export (both must give its bytes back); it skips without one.
  `make check-g2` already compares `lm dev boot`'s images with boundary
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
- [Low] tools/lm/state.c `lm dev state --rewrite`: a partial image that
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

- [Low] src/image/state_image.c, the CPU section's reader: `upc` and
  `unpc` are read as 16-bit fields and a value above 16,383 is not
  refused. T0 masks both at every use and T1's entry test admits only an
  in-range `upc` (docs/design-ucode-compiler.md 3.1), so no step
  misbehaves; refuse them with a reader rule and a rejected sample, so a
  loaded machine holds no value a step would never leave.

### Machine description and load

- [Medium] profiles/100/strata/cadr.dl, `m_sources` 13 and 22: `MCR1` reads
  reserved functional source 13 at control-store address 8541 and 22 at
  8645 (profiles/100/evidence/H12.md). T0 reads 0 for both, as usim does
  (src/cadr/functional.c, machine contract 4.1). Specify what the
  hardware reads (H2 vectors), and establish from the micro record
  whether either word executes, before the gate that runs past them; the
  H12 counter counts only forms OA modification builds and does not
  answer it (engine 4.5).


### Run loop and lockstep

- [Medium] tools/lm/band.c (`lm band IMAGE BAND PAGES`): the page file is
  published by `rename` after `mkstemp`, so a second run silently replaces an
  existing `PAGES` file and the mode is 0644 under the umask, unlike every other
  `lm` output (`lm_write_private`: never over an existing file, 0600). Publish
  it through the same funnel and test that a second run is refused.
- [Low] docs/lockstep.md section 2: in T0 a form of 82 characters typed
  at one count reached the Listener without its last 22, though every
  key was delivered and recorded. That the guest loses them in its own
  buffer, not through a T0 defect, is provisional: replay a `key` log of
  that line at one count in usim and compare the Listener's line.
- [Low] tools/lm (`lm dev boot --measure`), docs/lockstep.md: at boundary
  1,000,000 of the S6.1 boot workload `lm boot` reports vtime 1005602
  where the reference log says 1005603, while steps and the record digest
  agree. Specification role: establish whether the two count vtime from
  different origins (a convention to document in the lockstep contract)
  or the clock differs by one tick (a bug); S6.1's run data is in
  /Volumes/Optaine/lispm/review/s61-run.
- [Low] tests/unit/test_cadr_boundary.c
  `cadr_boundary_resumes_the_log_at_its_position_after_a_mouse_event`
  assigns the counters and the log's position instead of saving and loading a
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
  trace) and `lm dev trace --micro`, which do not exist; the tree has
  `lm dev trace-compare` and `lm dev micro-record`. Decide whether tracing from a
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
  would leave each host only its allocation and I/O. The browser worker
  (`web/`) drives the Wasm core's assembly and adds none.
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
  board refuses (wider than 24 bits), a mouse event out of range, a
  packet the Chaosnet interface refuses and an event of no known `kind`
  are counted delivered with no report, a boot word raises the boot
  signal inside the boundary's work, and the count order is not checked.
  Only the tools' reader (`lm_event_log_run_events`) checks a log, so a
  second builder (the browser host) must repeat it. Stop the run with a precise report at
  the first such event as it becomes due, so the rule holds by
  construction.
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

- [Low] profiles/100/strata/devices.dl and cadr.dl `confirm` marks that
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
- [Low] src/image/disk_overlay.c `lm_disk_attach` accepts a base image shorter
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
- [Low] profiles/100/evidence/S0.7.md: `A-TV-CLOCK-COUNTER` and
  `A-DISK-IDLE-TIME` are zero in both S0.7 exports, although the 60 Hz
  handler updates them; find out whether the reference runs that path.

### Web page

* [Medium] Doom's Run (`web/main.ts` `runDoom`) is not tied to the machine
  it started on: a reset, cold boot or world switch while its files upload
  leaves the upload promise unsettled (`web/transfers.ts` never answers an
  old machine's uploads), so `doomFetching` stays set and Run does nothing
  until the page reloads; a switch during the fetch uploads to the next
  machine, System 304 included. Record the machine at Run and give up when
  it changes.

- [Low] tests/browser/pointer.test.mjs: under Firefox the guest's arrow
  sometimes stops two pixels short of the target (200,500 read as
  498), so the test fails intermittently (one of two runs on
  3ebc749e). Firefox places the pointer at whole CSS pixels, dropping
  a fraction of the screen's fractional top, and the arrow reads one
  pixel short of the placed pixel. Aiming at whole CSS pixels and expecting the guest
  pixel under them, as tests/browser/screen-size.test.mjs does, would
  remove it.
- [Low] web/machine.ts RunLoop.deliver: the leading relative motion (a
  finger on the screen, web/input.ts) is all offered at one chunk
  boundary, so the counts the guest reads at once are bounded only by
  the queue. A sum past about 1536 counts at the top speed factor jumps
  the position by 2^22, and one past 2047 wraps the 12-bit counter
  (profiles/100/evidence/mouse-position.md, Results). Hold motion past
  the bound for a later boundary, as the pointer tracker keeps each
  event within 1024 counts.

- [Low] web/page.ts COLD_BOOT_QUESTION, design.md 11.2: no measurement
  backs how long a cold boot takes in the page. The Cold boot question
  says "about a minute"; design 11.2 says "about 205 s at T0's target",
  which (engine 11.5) is the whole 200 M-boundary window at usim's speed,
  not the time to the Listener. Time a browser cold boot to the Listener
  (tests/browser) and put the figure in both, and in the How it works
  panel, which says only "takes a while".
- [Low] docs/build.md, the web/ table rows: the Smooth/Sharp choice is
  said to be in the About panel (it is in Settings).
- [Medium] web/page.ts Page.restart, web/storage.ts claimStorage: Reset,
  Cold boot and Boot image terminate the worker and claim storage in a new
  one at once. No browser test shows that the old worker's file handles
  close before its Web Lock passes to the new one; if they do not, Reset
  fails with "the saved changes were not discarded" and a Cold boot runs
  memory-only. Add a browser test (start, let the write-behind land, Cold
  boot and expect "saved", Reset and expect the discard notice and the
  shipped checkpoint); if the race shows, retry the open briefly.
- [Low] web/checkpoint.ts, web/block-store.ts: persist the disk overlay
  only together with host checkpoints (one commit per save) so a saved
  session always pairs; not needed while ordinary use writes no blocks
  (results 2026-12-05-disk-write-rate); revisit if collector-heavy or long
  paging sessions on the page lose their session. Every checkpoint lands
  its pass before its slot: a tab that ends between the two (the shipped
  Listener's first checkpoint at the start, or a reload during a hide save
  after a guest's write) leaves the overlay ahead of both slots and the
  next load cold boots. Writing the slot first and resuming whichever slot
  names the saved generation would close it by construction.
- [Low] web/checkpoint.ts Checkpointer.started, web/block-store.ts: the
  first checkpoint of a start from the shipped Listener checkpoint copies
  its 21,340 blocks into the overlay and is stored about 12 to 15 s after
  the load in headless Chromium; a reload before then starts from the
  shipped checkpoint again and loses what was typed. Counting the shipped
  checkpoint's blocks as part of the base disk, rather than copying them,
  would make that first save as small as any other.
- [Medium] web/login.ts COLD_BOOT_SETUP, web/page.ts typeText: the cold
  boot's setup waits fixed boundary counts taken from the deterministic
  build, while the page's guest time follows the host clock, so a fast
  host may reach 161,000,000 before the Listener reads; a guest signal
  (the Listener's first read) would replace the counts. Help's Type it
  queues behind the setup and the login without dropping them or saying
  so; decide whether it drops them as a key does.
- [Low] web/main.ts, web/style.css: the Keys pop-up takes focus off the
  screen and does not close on Escape; on short wide windows (about
  1200x420) the key clusters clip their rows.
- [Low] docs/build.md (the page layout paragraph and the web module
  table): still describe the dark-bezel layout and omit
  web/key-clusters.ts.
- [Medium] web/input.ts touch input: not yet tried on a real iPhone or
  Android phone. Confirm the soft keyboard opens on the screen's touch
  (the sink is focused at pointerdown and again at pointerup), that a
  keycap tap keeps it open, that Backspace on an empty sink reaches the
  page (keydown or beforeinput), and how Gboard's composition reaches it
  (typed only at the word's end).
- [Medium] web/input.ts `TouchMouse`: touch clicks only MOUSE-L; there is
  no way to press MOUSE-M or MOUSE-R (the system menu) by touch. A
  two-finger tap for MOUSE-R, or palette buttons for the mouse's
  buttons, would close it.

## Security residuals

- [Medium] tools/lm/peer_host.c (native download sink): reporting a
  refused download to standard error can itself raise `SIGXFSZ` when
  standard error is a regular file already at `RLIMIT_FSIZE`, as can any
  of `lm`'s diagnostics; decide whether `lm` guards its diagnostics.
  The sink also ignores a failed `unlinkat` of its staging name (a
  permission change mid-run leaves the dot-name unreported), and
  `download_begin` trusts the peer to refuse a name with `/` or a
  leading `.` instead of refusing it at its own boundary.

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

- [Low] tools/fetch (docs/worlds.md 3.5): a Fossil client built against
  OpenSSL 4 cannot clone or pull from tumbleweed.nu; its TLS 1.3 handshake
  ends in `tlsv1 alert decode error`, while plain HTTPS downloads from the
  same server work. A clone with TLS capped at 1.2 succeeds
  (docs/reference.md). `tools/fetch` has no Fossil step; give the one that
  fetches System 304's two check-ins the cap itself, so the fetch does not
  depend on the caller's OpenSSL configuration.

## Planned features

- [Low] web/login.ts COLD_BOOTS (docs/worlds.md 3.6): System 304's
  cold-boot login wait, 100,000,000 boundaries, is provisional, taken from
  the checkpoint build's idle Listener without the peer. Time a cold boot
  of System 304 with the peer on the page and set the wait to when its
  Listener first reads, with a margin.
- [Low] web/worker.ts servePack, src/host/wasm.c lm_peer_attach
  (docs/worlds.md 3.4, 3.6): a picked disk that is no world's release
  image runs with no Chaosnet peer at all, where the design gives it a
  peer without a pack (the time, /upload/ and /download/). The Wasm core
  attaches the peer only over a pack's index; give it the native host's
  optional pack, then attach the empty peer for such a disk.
- [Low] tests/integration/test_world.rb (docs/worlds.md 6): `check-world`
  does not replay its record without the peer, and has no seeded failure
  (`--site=MIT` for System 304, `--site=AMS` for System 100).
- [Low] tests/integration/test_boot_screen.rb, Makefile check-boot-screen
  (docs/worlds.md W5): `check-boot-screen` takes no `WORLD`, so nothing
  compares a System 304 boot with the reference configured at 4401, and
  System 304 stays checked on T0 only (docs/compatibility.md). Run the
  reference on the System 304 disk at that address and compare one
  boundary's screen, with T0 on the System 100 disk as the seeded failure.
- [Low] src/aot (T1 block code): on the cold boot T1 runs at 23.6 M
  steps/s in Node against usim's 32.7 (webcadr-results
  2026-12-06-usim-vs-t1, a loaded host). T0 takes 5.6% of the steps but
  only about 11% of the time, so compiled blocks run at about 25 M
  steps/s and the gap is mostly their code. Profile the emitted Wasm on
  that workload, find the hottest blocks and what their code spends
  time on, and tighten the emitter; measure before and after. Owner:
  after the current page work.
- [Low] src/cadr/step.c (engine 11.2): T0 decodes all 43 fields of each
  word and its census forms before executing it, about a sixth of a
  step on the boot (the S6.2 cache's gain). Extracting only the fields a
  word's class reads, with no cache, may recover part of it; measure on
  the boot workload before and after.
- [Low] web/transfers.ts `uploadOne`, web/worker.ts `onmessageerror`: an
  upload message the worker cannot deserialise is never answered, so the
  page's upload queue waits for good. Give uploads a serial the worker
  answers from `onmessageerror`, or a page-side deadline.
- [Low] web/transfers.ts, web/protocol.ts: the page's upload limits
  (`UPLOAD_FILES_MAX`, `UPLOAD_TOTAL_MAX`, `UPLOAD_SIZE_MAX`, `NAME_MAX`)
  copy `include/lm/upload.h` and the store's, and the page keeps its own
  count of the store; nothing checks they agree. Have the worker's
  `uploaded` answer carry the store's count and total, or test the
  constants against a core export.
- [Medium] web/worker.ts (design 8.2, engine 9.2): an idle guest takes a
  full browser core, since the default is no throttling. The trace the
  policy waited for exists: S6.1 (engine 11.5, H13) shows the idle
  Listener is one macrocode loop of 36.87 steps per macroinstruction.
  Choose the slices-without-input/output/screen-change threshold and the
  reduced rate, measure the guest's response to a key after idling, and
  set the policy in design 8.2 and engine 9.2.
- [Low] web/page.ts, web/worker.ts: a stalled fetch (the worker's assets
  or `lm-core.wasm`) leaves the status line on its progress message
  ("loading the assets and starting") with no
  failure, since no step has a deadline. The page is not blank, but it
  never says the load is stuck; give each load a deadline that fails the
  page.
- [Medium] web/machine.ts `RunLoop.input`: at twice `queueLimit` a key
  or switch change is dropped, a release included, which leaves that key
  or button down in the guest while the page thinks it up; a place
  dropped there leaves the arrow at an earlier place until the pointer
  moves or a button changes. Relative motion is
  dropped at `queueLimit`, so this takes thousands of presses and releases
  while the keyboard is busy. Reserve room for releases, or reconcile
  after an overflow (the worker tells the page, which re-sends its held
  state).
- [Medium] web/input.ts `attachInput`: pointer input has two loose ends
  a browser test should settle. `isPrimary` admits a mouse and a first
  touch or pen at once, so both drive one `Mouse` (a hover is ignored
  while another pointer's press holds the screen); keep the accepted
  pointer's id and apply it to move, up, cancel and capture loss. A
  palette button releases when a chord's `pointermove` shows the primary
  button up but does not press again when it shows it down (`buttons` 1,
  3, 2, 3).

- [Low] web/machine.ts `RunLoop.input`: after any stop the loop drops input,
  but engine 10 lets a boot signal restart a machine stopped HALT or
  UNIMPLEMENTED, and boot words arrive as keyboard words
  (`lm_offer_key`). When the page forwards keys, let a boot word through
  after a stop other than FAULT and resume the loop.
- [Low] design 15 (corresponding source): that the served
  `sys-100-0.tar.gz` assembles to the shipped PROM and microcode is
  provisional. Specification role: in the release world under usim,
  assemble `sys/ucadr/promh.text` and the `UCODE` system
  (`sys/ucadr/ucode.lisp`) with the `CADR-MICRO-ASSEMBLER` system
  (`sys/sys/sysdcl.lisp`), and compare the
  outputs byte for byte with `sys/ubin/promh.mcr` and `ucadr.mcr`; record
  the result in design 15.
- [Medium] web/worker.ts (design 10.2): the worker's storage coordination
  has no test: the hidden message ticking the write-behind, start and
  reset serialised by `withStorage` (a reset waiting for a start that is
  still opening the saved disk, then closing its write-behind before it
  removes files), a reset refused without the lock, a reset after a start
  whose machine could not be built (it reaches the overlay that stopped
  it), and the storage messages each path posts. The parts are tested one by one in
  tests/web/block-store.test.mjs and tests/web/storage.test.mjs. Move the
  claim, `withStorage`, open, reset and export into a module with the
  core's creation passed in, and test it under Node with a start whose
  open or pass is held back.
- [Low] web/worker.ts `hidden` case, web/main.ts `visibilitychange`: no
  test runs a hidden page end to end. The Node tests cover the page
  posting the message (tests/web/page-surface.test.mjs) and the
  write-behind's and checkpointer's own answers to a pass, but nothing
  checks that the worker's `hidden` case starts both (the unit side is the
  [Medium] item above). Playwright cannot hide a page, but a browser test
  can redefine `document.visibilityState` as `"hidden"`, dispatch
  `visibilitychange`, and then check through the test hook that a
  write-behind pass and a checkpoint were taken.
- [Low] tests/web/block-store.test.mjs: the crash sweeps tear the last
  write at chosen offsets but never combine a crash with short writes
  (`maxWrite`), so a header record split across two writes, one of them
  lost, is not exercised. A `maxWrite` below the 96-byte record makes
  every extent write hundreds of steps; tear the header's writes only.
- [Medium] web/machine.ts `IdlePolicy` (engine 9.2): the idle policy is
  built but unmeasured, so the page runs `NO_THROTTLING`. The measurement
  needs a trace of the idle Listener: which slices change the TV memory
  (a blinking cursor, the clock in the who-line), how far apart those
  changes are, and whether disk or Chaosnet activity continues while no
  input arrives. The page's machine reaches the idle Listener by starting
  from the Listener checkpoint (`make web-checkpoint`), which the Wasm
  core loads (`lm_load_state`): give `tools/web-loop.mjs` a way to start
  from it, run it at the idle Listener for some minutes and choose
  `quietSlices` (quiet slices
  before throttling, longer than the longest gap between cursor blinks)
  and `stepsPerSecond` (a rate at which the 60 Hz handler and the cursor
  still run on time); edit engine 9.2 to state them as measured. Until
  then no throttling is the specified default. E12's note that the
  60-cycle handler's work at an idle Listener depends on
  `(si:setup-cpt)` bears on what the trace shows.
- [Low] include/lm/events.h `lm_events_t`, `lm_event_log_t` `current`,
  tests/fuzz/fuzz_events.c: the event source's function pointer and its
  cache of the last event served a run that asked for one event at each
  boundary; the one caller, `lm_event_log_run_events`, walks the log once in
  ascending order. Replace both with a direct walk inside src/core/events.c
  (test_lockstep.c drives the source too); until then fuzz_events.c asks
  for ascending indexes only, so the cache's paths (the same index again,
  a lower index while one is kept) are not fuzzed.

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
  uses `find ... or raise` (also `gen/address_layout.rb`;
  `find(-> { raise ... })` reads better).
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

- [Medium] src/image/disk.c, profiles/100/strata/disk.dl: band pages in the
  compressed (512) and incremental (513) formats are not decoded;
  `lm_band_check_page_format` reports them as unsupported. `LOD2` is
  compressed, so direct boot needs this. Needs a specification-role table
  of the page formats (from the band reader in the release) and a decoder
  implemented from it.
- [Low] src/image/band.c: incremental bands (format 513) are refused.
  docs/band-format.md describes the layout, but no incremental band has
  been checked against data (E11 open item). Decode them once `usim` has
  saved one and E11 records it.
- [Low] tools/lm/label.c, profiles/100/strata/disk.dl: `lm label` prints band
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
- [Low] `web/assets.ts`, Listener checkpoint: the asset ships
  uncompressed, 23.9 MB, where `gzip -9n` makes it 7.7 MB. Serve it
  gzip-compressed as the release disk is, with a bounded decompression
  that, unlike `gunzipDisk`, does not require whole disk blocks.
- [Medium] web/main.ts, tools/gen-asset-manifest: the Listener
  checkpoint's notice names `tools/build-listener-checkpoint` and its event
  log at the commit that built it as part of its corresponding source, but
  the page names neither that commit nor where the emulator's source is.
  Have the release build stamp its commit into the page and link the
  repository at it, or serve the builder, its pin and the event log beside
  the assets.
- [Medium] web/worker.ts, web/checkpoint.ts: a checkpoint taken on hide
  can hold keys the guest still sees pressed, when the focus-loss releases
  queued in `RunLoop` have not reached the guest yet; a reload resumes
  with them held and the new page's `releaseAll()` does not know them.
  Have hide checkpoint only after the queued input is delivered, or
  release every key in the guest after a resume.
- [Low] web/checkpoint.ts: a host checkpoint pairs with the saved disk's
  write generation, so any write the guest makes after it (and the
  write-behind saves within a second) leaves it unloadable, and a reload
  cold boots. Measure how often an idle Listener writes the disk; if it
  does, checkpoint after each write-behind pass that follows a quiet
  period rather than only on hide and every two minutes.
- [Low] browser host, Listener checkpoint (design 11.2,
  docs/microcode-engine.md 5.1): resume the shipped checkpoint with the
  time peer attached and record whether System 100 asks the time server
  again, which settles whether a resumed image's time of day stays
  behind by the time it spent saved.

* [Low] tools/lib/lm/ucode_labels.rb: reads ucadr.sym with its own token
  split rather than LM::Profile::SymbolFile (the Lisp-reader parser the
  profile extractor uses); move it onto SymbolFile so the file has one
  reader (docs/source-map.md).
