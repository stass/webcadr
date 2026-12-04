# System 100 profile tables

The machine profile (design.md section 3.1): facts about the System 100.0 /
microcode 323 machine, extracted from the pinned release sources. The tables
hold names, numbers and layouts with citations; they contain no source text.

## Regenerating

    tools/fetch                     # fetch and verify the pinned artifacts
    profiles/100/extract [TABLE...] # rewrite the tables from the sources

`extract` reads `sys-100-0.tar.gz` from `$LM_SOURCES` (default
`./var/sources`, or `--sources DIR`), checks its size and SHA-256 against
`sources.lock`, and reads release files straight out of it. Output is
deterministic: running it twice gives byte-identical files.

## Format

One pretty-printed JSON file per table, `<table>.json`, with keys in a fixed
order. The header names the table and the archive the facts come from:

```json
{
  "table": "word",
  "archive": { "name": "sys-100-0.tar.gz", "sha256": "..." },
  ...sections...
}
```

Each section describes one list of the release. It names the list
(`"list"`), cites where it is defined, and holds `"entries"`. A section
read from a series of top-level forms instead names the form (`"form"`)
and has no citation of its own. Every entry carries a citation of the line
it was read from:

```json
"citation": { "file": "sys/cold/qcom.lisp", "line": 54, "sha256": "<file digest>" }
```

`file` is the path inside the archive and `sha256` the digest of that file,
so a citation stays checkable when only one file is at hand.

An entry read directly from the source has no `status`. Otherwise:

* `"status": "derived"`: computed from cited facts by a stated `"rule"`,
  listing them in `"derived_from"`, with a `"confirm"` string naming the
  experiment that checks it against the running machine.
* `"status": "unverified"`: a value no source settles, with a `"confirm"`
  string naming the experiment that will. No value is ever guessed. An
  entry that conflicts with others is kept as read, marked unverified and
  lists them in `"conflicts_with"` (name and line).

## Value conventions

* Integers are written in decimal, whatever base the source used.
* Enumerated lists (`DEFCONST X '(A B C ...)`) get their values from the
  release's `ASSIGN-VALUES` call for the list, which is cited as the
  section's `"assignment"`: the i-th symbol has `code` = init + i*delta and
  `value` = code shifted left by shift (sys/sys/qmisc.lisp). `code` is what
  the field holds; `value` is the symbol's value.
* In alternating lists (name value ...), a name starting with `%%` is a byte
  specifier, an octal PPSS number: `position` = value / 64 and `size` =
  value mod 64 are given alongside `value`. Other names are plain values.
* In association lists ((name . value) ...), a value of NIL in the source
  is written as `null` (for example the bits per element of Q-type arrays).
* Each `DEFMIC` form (name number arglist lisp-function-p [no-qintcmp]) is
  one misc entry: `name` is the Lisp function and `instruction` the
  instruction, which differ when the source writes (function .
  instruction); `number` is the misc number; `arguments` counts the
  argument symbols before `&REST` (all of them without it) and
  `rest_arguments` those after it (`null` without `&REST`).
  `arguments` is not the minimum argument count of a `&REST` entry: the
  cold-load generator (sys/cold/coldut.lisp) gives such an entry at least
  `arguments + rest_arguments - 1` arguments and at most 63. For example
  an arglist of `&REST` followed by two symbols has `arguments` 0 and
  takes at least one argument. `lisp_function` is lisp-function-p;
  `qintcmp` is true when no-qintcmp is absent or NIL, so the compiler may
  compile calls to the name as the instruction. Entries with different
  names that agree on everything else are aliases of one instruction; any
  other entries sharing a number, or a symbol as name or instruction,
  conflict.

* The isa table reads the microcode (`sys/ucadr/`) as its assembler does
  for the CADR: in base 8, with `#+CADR` forms kept, `#+LAMBDA` forms
  dropped and `(BEGIN-COMMENT)` ... `(END-COMMENT)` regions skipped. Its
  `fields` are the microcode's byte fields of the macroinstruction buffer
  (`position`, `size`). A field whose position plus size passes bit 32
  wraps around the 32-bit word, as the CADR's byte extraction rotates the
  word: `M-INST-ADR-*2+X` (position 31, size 10) is bit 31 followed by
  bits 0-8, so it reads the address times two plus bit 31.
  `opcodes`, `registers` and `branches` are the
  dispatch tables on `M-INST-OP`, `M-INST-REGISTER` and
  `M-INST-SUB-OPCODE`, whose entry for field value `value` lists the
  symbols the microcode writes there (the handler label, and dispatch flags
  such as `P-BIT`; `TRAP` marks an unused value). `lap_symbols` are the
  values the compiler's assembler adds into an instruction for each symbol
  (`DEFPROP ... QLVAL`), each also split into the `fields` that lie within
  the instruction width. `disassembler_fields`, `instruction_length` and
  `sign_extensions` record the guest disassembler's and loader's reads of
  an instruction as written there (variable names included), without the
  conditions around them; the citation gives the line. Each
  `instruction_length` comparison also names the field its variable was
  read from (`word`, `position`, `size`). Comparison tests are written
  `=`, `<`, `>`, `<=`, `>=`, `/=`. A sign extension ORs `or_mask` into the
  variable when the test against `threshold` holds. A branch condition is
  the compiler's (condition state pop) triple and the value it adds to a
  branch instruction, also given as its sub-opcode. A required
  destination's `codes` are the destination field values of its
  destinations. A `destination_field` that disagrees with the microcode's
  `M-INST-DEST` lists that field, with its citation, in `conflicts_with`.
  `microcode_tests` lists the conditional transfers in the named microcode
  blocks (a block runs from its label to the next label): the transfer and
  its operands, registers and targets by name, `{"constant": n}` for an
  A-CONSTANT and `{"position", "size"}` for a byte field.
  `branch_displacement` gives where a one-word branch displacement turns
  negative for the microcode (the bit its branch handler tests in the
  register the branch dispatch loads, mapped back through that
  register's field to a displacement bit) and for the disassembler (its
  sign extension of a displacement-sized value); it is unverified when the
  two differ.

* The isa table's decoder sections read the guest disassembler
  (`sys/sys2/disass.lisp`) as tables, using its variable names: `WD` the
  instruction, `SECOND-WORD` the following halfword, `OP`, `SUBOP`,
  `DEST`, `REG` and `DISP` its fields (`disassembler_fields`), `ILEN` its
  length and `PC` its address. A table is a `COND` or `CASE`; it takes the
  first clause whose `when` conditions all hold (`[]` for the fallback).
  A condition compares `variable` with `value` by `test`, or is `"null"`
  (the variable is NIL; 0 is not NIL). A `<` condition after `<`
  conditions on the same variable also gives `from`, the previous bound.
  Each clause lists the facts of its body outside any nested table, which
  is given as `cases`: `names`, each `(NTH index '(name ...))`, the names
  selected by `index` (a variable or a field of one); when there are none
  and the clause is not undefined, `name`, the first quoted symbol or
  unbound variable it prints, else the first word of its first `FORMAT`
  control string when that is an upper-case name (the SELF mode's name
  is the variable SELF, whose value the disassembler prints); `address`
  when it disassembles a source address; `sets`, the variables it assigns
  (the misc clause adds the misc extension to `DISP`, see `misc_encoding`,
  before its nested table tests it); `offset`, the first `(- variable minus)`; `index`, an index
  rule `(+ field (IF condition add 0))`; and `undefined` when a control
  string says so.
  - `operations`: the `COND` of DISASSEMBLE-INSTRUCTION on `OP`, with
    `opcode`, the one widening of `OP` from `narrow` to `wide` when the
    narrow value is below `below`. In the misc clause (`OP` = 13) `DISP`
    is the misc number: the nested table gives the array references below
    200 octal with their index rule, and the `offset` of the UNBIND and
    PDL-POP ranges is the count base (count = number - minus).
  - `address_modes`: the `COND` of DISASSEMBLE-ADDRESS, evaluated for
    every one-word address (each value of `DISP`, whose top bits are
    `REG`) and every extended one (each register and offset of
    `extended_address`), after its `mask`. The function must be forms that do not mention
    `REG` or `DISP`, then the mask, then the `COND`; addresses must fit
    the instruction width and 16 bits. Each entry is a run of
    `registers` and `offsets` that selects one clause, with the clause's
    name and undefined flag; `index` says what it selects: the
    `offset` or the whole one-word `displacement`, less `minus`.
  - `register_7` (derived): the one-word modes of the register whose
    QADCM1 entry is QADPDL, compared with the microcode's tests: the
    offset QADPDL1 pops at (`CALL-NOT-EQUAL`), the bit QADPDLT sends to
    the mapped block on (`mapped_from` is 2**bit) and the bound from which
    QADPDLT-MAPPED traps. Only the bounds are compared: the index a mode
    gives (the mapped modes' offset - 40 octal) is the disassembler's.
    Unverified when they differ.
  - `extended_address`: the `(UNLESS test (SETQ REG ... DISP (DPB ...)))`
    in the clause on `ILEN`: `when` (the `ILEN` condition and the negated
    test, on the narrow opcode, as it precedes the widening), the
    second-halfword `register` field and the `offset` fields, each placed
    at `offset_position`, and `pc_advance` from the clause's `(INCF PC)`.
  - `long_branch` (derived): the `(IF (NEQ DISP marker) short long...)`:
    the one-word `displacement` that marks a long branch (`value`, and
    `sign_extended` as written), the `second_word` taken whole and its
    sign extension, and each form's target, `PC + pc_advance +
    displacement + addend` with `PC` the instruction's first halfword. It
    is checked against `instruction_length` (a two-halfword clause on that
    displacement) and the microcode: QBRLZ1 compares the branch register
    with a constant, and a branch is long from that constant up; the
    register's field holds the displacement from bit `shift`, so
    `long_from` = constant >> shift (refused when the constant sets bits
    below the displacement). Unverified when they differ; the status
    covers the marker only, not the targets or the sign.

* In the fef table, PCs count halfwords from a FEF's first word.
  `header_words` gives each fixed header word's index; `header_length` is
  the number of fixed header words. An alternating-list entry `%X` whose
  list also defines the byte specifier `%%X` is that field's mask: it has
  `mask_of` naming the field when its value is the field's bits set in
  place, and is marked unverified, with the field in `conflicts_with`,
  when it is not. Each `adl_*` section is the set of values of one
  binding-descriptor (ADL) field, named in `field` (the list `FEF-X` for
  the field `%%FEF-X`); `code` is the field value and `value` the code in
  place, and a section whose `ASSIGN-VALUES` shift is not the field's
  position is marked unverified. `accessors` are the guest's header
  accessors: each reads `field` of header word `word` (`word_name`), with
  the field's `position` and `size` when the constants file defines it; an
  accessor of an undefined field is marked unverified. What the accessor
  macro means (one list per header word, from word 0) is taken from its
  cited definition, not checked. `start_pc`, `instruction_fetch` and
  `limit_pc` say where code starts, how a PC selects a halfword and where
  code ends, each with a `rule`. `microcode_references` lists every symbol
  in the call microcode that names something the table defines, read as
  the isa table reads microcode, with the last microcode `label` before it
  (`null` before the first). A name with no entry has no symbolic
  reference there; a use written as a number is not found.
  `adl_location` gives the units of the two fields of `word_name` that
  locate the ADL: `origin` counts words from the FEF's first word and
  `length` counts entries, not words; `rule` says how a walk steps.
  `derived_from` gives each witness with its `role`: the call microcode
  adds the origin to the FEF's address and counts the length down once
  per entry word it reads (checked: every later write of that counter
  in the file is such a step); the compiler stores a LAP tag's value, which its pass 2
  defines as a halved halfword address, as the origin and the count of
  entries it emits as the length; DESCRIBE-FEF reads the word before the
  ADL at the origin less one.
  `adl_entry_words` gives the words after each ADL entry, in `order`: the
  name word when `name_word.field` holds `code`, then the init word when
  the entry's syntax is one of `init_word.syntaxes` and its init option
  one of `init_word.options`, which says what the word `holds` where the
  table knows. The syntaxes are those the compiler both emits init data
  for and lets take an init form (`derived_from` gives both lists). The
  options are the keys of the guest disassembler's ADL walker;
  the section is unverified, with the other walker's options in
  `conflicts_with`, when DESCRIBE's walker pops a word for other options.
  `name_word.compiler_mentions` lists every place the compiler names the
  name field or its value (none: this compiler emits no name words).
  `adl_dispatch` gives the call microcode's dispatch tables on ADL fields,
  each with `when` it is taken, the `field` its dispatches (`dispatched_at`)
  read, its `bits`, and the `default` flags the microcode assembler adds to
  every entry. Each entry, keyed by field `value` (`value_name` its
  enumeration name, `null` when it has none), gives the `handler` label and
  the entry's own dispatch `flags`; `flags` lists the flag names. A table
  with fewer entries than its field has values is unverified (it covers
  every named value). `boxed_layout` lists, in the compiler's order, the
  parts placing words after the fixed header: the LAP `pseudo_op` that
  emits each, what it holds (`contents`, and `words` when fixed), and
  whether the compiler emits it only under a condition; any part may be
  empty, and the last part is the unboxed code. `fast_fef` gives the
  header types whose names contain FAST-FEF (`types`, codes in `field`)
  and the header fields the constants file defines for them (`fields`).
  Its `use` is `none` (status `derived`) when the storage microcode's
  dispatches D-FSHSH and D-SINFSH on the header type
  (`header_type_dispatches`, each with the item that `dispatched_at` it
  and its entries for those codes) go to ILLOP, the call microcode never
  reads the header type (`call_microcode_header_type_reads` is empty) and
  the compiler's header emitter names only HEADER-TYPE-FEF
  (`compiler_header_types`); otherwise it is `unknown` (status
  `unverified`). Some fields are prose
  written from the cited lines rather than read by the extractor:
  `init_word.options[].holds`, each `adl_dispatch` table's `when`, and each
  `boxed_layout` part's `part`, `contents` and `words`.

* In the frame table, a frame's words are indexed from its frame pointer
  (the microcode's `M-AP`): `call_block`'s `value` is the index of each
  call-block word, and arguments start at `call_block_layout`'s
  `first_argument`. `call_block_layout` (derived) gives the block's `words`,
  the `frame_pointer` word (index 0) and the `lowest_index`; it is
  unverified, with the constant in `conflicts_with`, when `LLPFRM` is not
  the block's length or the first argument does not directly follow the
  block. Each `state_fields` entry names the call-block `word` it is a field
  of, taken from its prefix (`%%LP-CLS-` call state, `%%LP-EXS-` exit
  state, `%%LP-ENS-` entry state, as the list's comments group them); a
  field whose position counts within another field gives that field as
  `within` and its position in the word as `word_position`. Fields of one
  word may share bits: aliases, or one field including another, as the
  source's comments say. `accessors` are the guest's call-block accessors:
  each reads `field` of the `word` its `word_macro` indexes, with the
  field's `position` and `size`; one whose field is undefined, or is a
  field of another word (`conflicts_with`), is unverified. `adi_kinds` and
  `adi_storing_options` give the values of the ADI `field` named, as
  `code`. `micro_stack_fields`, `m_flags_fields` and
  `error_substatus_fields` are each compared with the microcode's own
  definition of those bits in `sys/ucadr/uc-parameters.lisp` (read as the
  isa table reads microcode): the `%%-PPB` data fields for the micro-stack,
  and the `DEF-NEXT-BIT`/`DEF-NEXT-FIELD` fields of the `M-FLAGS` and
  `M-ERROR-SUBSTATUS` registers, placed one after another from bit 0 as
  the microcode assembler places them. Each entry lists in `microcode` the
  microcode fields with its position and size, and is unverified when there
  are none; `microcode_only` lists the microcode fields no entry matches.
  `adi_layout` and `special_pdl_records` are prose written from the
  microcode blocks they cite by `label` (unverified): which words a record
  takes and what each holds. The extractor checks that the labels exist
  and that the `fields` the prose names are defined (a stack-group state
  field is looked up in `SG-STATE-FIELD-VALUES`); `highest_word`, the
  index of the topmost ADI word, is the call block's lowest index less one.
  On the special PDL, which grows upward, a two-word record's `lower` is
  the word pushed first and `upper` the other; a record of varying length
  (`words` null) describes its words in `contents`. `discriminator` says
  how a walker tells records apart, and a binding's `swapped` what its
  words hold while its stack group is switched out with them swapped.
* In the disk table, a label word `w` is word `w` of the label read as
  one array: `label.blocks` lists the disk blocks READ-DISK-LABEL reads,
  and the i-th holds label words from i * `block.words`. `word_encoding`
  says how the disk tools address word `w`: halfwords
  `halfwords_per_word` * w (low) and the next one (`high_halfword`), and
  characters from byte `characters_per_word` * w. `character_order`
  (derived) is the order of a word's characters, from READ-DISK-LABEL's
  tests of the first halfwords against the check word.
  `label.fields` are the words LE-INITIALIZE-LABEL writes: `kind`
  `fixnum` (the whole word) or `string` (`characters` long, trailing NULs
  dropped on read), `written` when it writes an integer literal, and
  `editor_name`, the name PRINT-DISK-LABEL-FROM-RQB shows it under. `field`
  is this table's name for what the word holds: from the editor name, or
  for the three words without one by role (the word WRITE-DISK-LABEL
  checks, the word whose low halfword READ-DISK-LABEL tests against a
  number, the word written as heads times blocks per track). A field the
  printer reads with another kind or size is unverified. `prom_words` is
  the bound SET-CURRENT-BAND puts on a microload's descriptor: the boot
  PROM reads only the label's first block. A partition descriptor starts
  at `partition_table.first_word` and every `words_per_partition` words
  after it, `partition_count` of them; its `fields` are at `offset` words
  in, and a field with `to_end` runs from `from_offset` to the end of the
  descriptor. `geometry` lists the editor's pack types. `band` gives the
  block of a band (from its first block) whose words are the
  system-communication words (`header_block`), the words DESCRIBE-PARTITION
  reads there (`word` is the index in SYSTEM-COMMUNICATION-AREA-QS),
  each as its low halfword or as a page number ((word AND `mask`) shifted
  right by `shift`), the band formats it recognizes by flag, and the
  floor at or below which it treats a valid size as unset.
  `tools/disk-label IMAGE` reads an image's label, partitions and band
  headers with this table alone (evidence/E11.md). The rest of `band` is
  the layout of a band's data, read from the restore microcode
  (DISK-RESTORE in sys/ucadr/uc-cold-disk.lisp) and stated as a format
  in docs/band-format.md: `system_communication_address`, the address the
  restore reads the header words at; `layouts`, the format values the
  restore compares the whole word with and the routine each selects
  (`regionwise`, `incremental`; any other value is a page image), each
  also one of `formats`; `low_pages`, the blocks holding virtual pages 0
  up to it; `first_region`, where the restore's region walk starts;
  `page_field` (VMA-PAGE-ADDR-PART) and `page_round`, which turn a region
  origin into its first page and a free pointer into its page count;
  `pointer_field` (%%Q-POINTER), through which table pointers are read;
  `table_window`, the virtual pages the restore reads the region tables
  from, page v at block `low_pages` + v - `first_page`; `areas`, the
  region number (AREA-LIST position) of the areas the layout names, by
  `role`; `origin_pointer`, the header word holding the REGION-ORIGIN
  table's address; `space_type`, the REGION-BITS field the walk tests,
  its `free` value and the space-type codes (`kinds`); and
  `incremental`, the blocks and word of an incremental band's base-band
  data, check page and bitmap. The extractor refuses a layout value that
  disagrees with another source (a format DESCRIBE-PARTITION does not
  test, a rounding that is not one page). `tools/band-decode IMAGE
  [BAND]` decodes a band with this table alone (evidence/E11.md part 2).
* The sg table:
  - `leader`, `regular_pdl_leader`, `special_pdl_leader`: a leader word's
    `code` is its leader index (each list must be numbered 0, 1, 2, ...).
  - `structure`, `regular_pdl_structure`, `special_pdl_structure`: the
    guest's DEFSTRUCT of that leader. An unnamed `:ARRAY-LEADER` structure
    keeps slot i in leader word i, and the accessor is its `:CONC-NAME`
    (empty by default) followed by the slot name (sys/sys2/struct.lisp). A
    word with byte fields lists them in `fields`, each with `position` and
    `size`, and `byte_specifier` when the source names one.
  - Disagreements: each structure is compared word by word with its leader
    list, and the state word's fields with `state_fields` by position and
    size; each side names its counterpart (`accessor`, `field`). A word or
    field whose name differs or that has no counterpart is unverified on
    each side that has it, with the other side's name and citation in
    `conflicts_with` (the other list's own when it has no such word).
  - `states`, `inst_dispatches`: each names the state `field` its values
    are stored in.
  - `saved_block` (derived): the `first` through `last` leader words the
    switch microcode writes and reads as one block, `words` long. Leader
    word i of a stack group at address a is at a - (`leader_offset` + i).
  - `saved_state`: what each word of the saved block holds, and the
    micro-stack state kept outside it. Each entry gives its `leader_words`
    (from `list` when given), whether it is `microcode` state, what it
    `holds` (prose written from the cited lines) and the `sites` that set,
    save or restore it, each the one instruction under `label` containing
    `symbols`. The entries' leader words are the block's words, each once.
  - `microcode_references`: as in the fef table, every symbol in the
    stack-group microcode and the trap entry naming something the table
    defines.

* In the layout table, addresses and sizes count words. `constants` are
  the integer `DEFCONST`s it uses; one written as feature conditionals
  takes its `#+CADR` value. `address_space` (derived) numbers virtual
  pages by the page hash table's `PHT1-VIRTUAL-PAGE-NUMBER`, which starts
  at log2 of `PAGE-SIZE`: `mapped_bits` is where it ends, `pages` the
  number of page numbers, and pointer bits from `mapped_bits` up (bit 24
  of the 25-bit pointer) are not part of a page number. `areas` is
  `AREA-LIST` in order (the index is the area number), each with its
  cold-load size in `pages` (`COLD-LOAD-AREA-SIZES`; null when unlisted,
  which the cold-load builder treats as one page), `region_size`
  (`COLD-LOAD-REGION-SIZES`, null when unlisted), `fixed` (up to
  `last_fixed`, the area the builder's `CREATE-AREAS` starts quantum
  alignment at) and its membership of the cold-load lists named in `sets`.
  `area_layout` (derived) places the fixed areas as `CREATE-AREAS` does:
  from 0 in order, each its pages of `PAGE-SIZE` words, the last padded so
  that the first dynamic area starts at `dynamic_origin`, a multiple of
  `%ADDRESS-SPACE-QUANTUM-SIZE`. It is unverified when the builder writes
  a system-communication word's address as a number from another origin.
  A band built from an earlier cold load may place them otherwise (E6).
  `system_communication` gives each word's index in that area as `code`.
  `scratch_pad` (derived) places the pointers at their index in
  `SCRATCH-PAD-INIT-AREA` and the parameters from
  `SCRATCH-PAD-PARAMETER-OFFSET`, as `SCRATCH-STORE-Q` does; the temps
  have no placement in the release files and are unverified.
  `page_hash_fields` compares each byte specifier of `PAGE-VALUES` with
  the page-fault microcode's `DEF-DATA-FIELD` of the same name less `%%`
  (unverified when they differ); `microcode_only` lists its `PHT` fields
  the list lacks. `page_hash_table` (derived) has a word per `PHTn` prefix
  (`entry_words`), compared with the constant `probe_stride` the probe
  block `SPHT1` adds to an index; its cold-load size; and the `hash` as
  the byte fields (a size may be `{"name", "minus"}`, the named assembler
  value less `minus`), constants and `A-PHT-` registers of
  `COMPUTE-PAGE-HASH`, combined as its `rule` says (unverified when the
  block lacks that shape). Its `end` (`value` `first-invalid`, the only
  rule the extractor accepts) says where a lookup ends: `SPHT2` first
  returns "page not in PHT" when the entry just read has `PHT1-VALID-BIT`
  clear (its `citation`), so the search stops at the page's entry or at the
  first invalid entry from the hash on, the hole an insert takes, with no
  pass limit; `delete` cites the stop of the delete scan `PHTDEL3`, which
  moves back each later entry that the hole would cut off from its hash
  (Knuth's deletion for linear probing), so no hole splits a probe chain;
  the extractor checks only that this scan stops at the same hole. A
  valid entry whose virtual page is all ones is a dummy that names no page
  but holds a free frame (`%CREATE-PHYSICAL-PAGE`, which places it at the
  first hole from index 0, and `DEALLOCATE-PAGES` in `sys/sys2/gc.lisp`);
  a lookup steps over it and deletion always moves it into the hole. No
  check keeps a hole: `COLD-SWAP-IN` sizes the table
  at four words (two entries) per page of main memory, capped by the space
  from `PAGE-TABLE-AREA` to `PHYSICAL-PAGE-DATA`
  (`sys/ucadr/uc-cold-disk.lisp` lines 584-597; the cold load leaves room
  for 16384 entries against physical-page data for 8192 frames), and a
  frame has at most one entry (its physical-page data word holds one
  index), so the table is at most half full at boot. The size is set only
  at boot; `SET-MEMORY-SIZE` bounds new memory by 4/9 of the words of the
  `PAGE-TABLE-AREA` region, not of the live table (`sys/sys/qmisc.lisp`
  line 33), so memory added after a small boot can take the last hole,
  after which the next lookup of an absent page loops (the hole scan of
  `%CREATE-PHYSICAL-PAGE` halts at the table's end). Its `registers` are the A-memory registers
  that locate and size the table, `A-V-PAGE-TABLE-AREA` (the table's virtual
  address) and the two hash registers, each a `ucadr.sym` symbol as
  `ucode.json` `symbols` records one: `memory` `A-MEM` and `value` its
  A-memory address. `physical_page_data`
  (derived) gives the fields of a frame's word: `pht_index`, the byte field
  `FINDCORE1` reads, `no_entry` its all-ones value that the block compares
  with, and `gc_data`, the other field `PHTDEL6` keeps; the cold-load size
  covers one word per frame. `address_windows` gives each window's lowest
  virtual address: the constant (the byte its PPSS selects of the
  literal, which the release loads from the literal's first bignum
  digit), the microcode's `ASSIGN` of it (`microcode`) and of it below
  `mapped_bits` (`internal`); a window is unverified when they
  disagree. The Multibus window has no microcode counterpart on the CADR.
  `lowest_direct` is `A-LOWEST-DIRECT-VIRTUAL-ADDRESS`, the address from
  which the microcode treats a reference as direct rather than paged: its
  A-memory address (`value`, from `ucadr.sym`) and its initial value.
  `initial_form` is the name in the `(name)` after the variable in
  `uc-parameters.lisp` (`initial_citation`), and `initial` is the value
  of its `ASSIGN` in `uc-cadr.lisp`; a name that is not one of the window
  `ASSIGN`s, or a literal, is refused. The initial value is the `internal` (24-bit) A-memory window
  address, although the comment above the window `ASSIGN`s in
  `uc-cadr.lisp` says the variable normally holds the 25-bit
  `LOWEST-A-MEM-VIRTUAL-ADDRESS`. The address layout generator requires
  `initial` to equal the paged limit it derives from the windows.
  `map_loads` says how the microcode loads the level-2 map.
  `reload`: a map miss on a page whose entry the table search finds with
  a swap status in `swap_statuses` (`D-PGF-PHT` entries 1, normal, and 5,
  wired; flushable, prepaged and age-trap entries first set the status to
  normal and fall into the same block) reaches `PGF-RL`. The block
  dispatches on the entry's map status through `D-SWAPAR`, which halts
  (ILLOP) for the statuses in `verify` `halting_map_statuses` (0, map
  not set up; 1, meta bits only; 7, unused), and otherwise writes the
  entry's second word through `MAP-WRITE-SECOND-LEVEL-MAP` (24 bits from
  bit 0) into the map whole. The map's access, status and meta bits,
  among them the oldspace (bit 19) and extra-PDL (bit 18) meta bits, are
  therefore the entry's `PHT2-ACCESS-STATUS-AND-META-BITS`. This is the
  reload path only: a meta-bit check (`D-GET-MAP-BITS`) on a page whose
  map is not loaded goes to `GET-MAP-BITS` (`uc-page-fault.lisp` lines
  198-224), which reads the region's bits, not the entry's. The two
  agree because swap-in copies the region's map bits into the entry's
  second word (`PAGE-IN-GET-MAP-BITS`, line 1090); nothing in the table
  shows that a later change of the region's bits (a flip, a region freed
  and reused) also updates resident entries. `status` is unverified when
  the entry's and the map's access-status-and-meta fields differ or the
  written field does not cover them. `wired`: at boot `INITIAL-MAP`
  reads `%SYS-COM-WIRED-SIZE` (`wired_size`) and `INIMAP3` maps each page
  below it to the frame of the same number with one constant,
  `map_bits`, decoded from its `BYTE-VALUE`s into the map fields: access
  code 3, status code 4 (read/write; bit 22 is in both fields), meta bits
  64 octal, that is representation type 1 and both the oldspace and
  extra-PDL meta bits set, so neither check applies. Wired pages have no
  page hash table entry (`COLD-REINIT-PPD` gives their frames the
  no-entry index, `uc-cold-disk.lisp` line 630), so no reload changes
  their map.
  `state_registers` are the A-memory registers holding the machine state
  a loaded world resumes from, each a `ucadr.sym` symbol as `registers`
  above: the regular PDL's low and high limits `A-QLPDLO` (462) and
  `A-QLPDLH` (463), the special PDL's `A-QLBNDO` (457) and `A-QLBNDH`
  (460), `A-V-CONSTANTS-AREA` (411), `A-V-NIL` (142), `A-V-TRUE` (143)
  and `A-LOCALP` (433), the PDL-buffer index of the current frame's
  locals (addresses octal). Their words in the two S0.7 version 2
  exports (`s07v2-first`, `s07v2-listener`) are plausible: `A-V-NIL` is
  `DTP-SYMBOL` 0 and `A-V-TRUE` `DTP-SYMBOL` 5 in both;
  `A-V-CONSTANTS-AREA` is `DTP-FIX` 132000, the origin of
  `CONSTANTS-AREA` in `area_layout`; the PDL limits bracket `ap` and `sp`
  (634005-673700 around 634010 at the first instruction, 2651024-2653724
  around 2651106 at the listener); the special-PDL limits bracket `sb`
  (674005-677700 with `sb` 674004, one below the low limit, an empty
  binding stack since `A-QLBNDP` addresses the highest valid word;
  7745022-7746762 around 7745026 at the listener); `A-LOCALP` is 0 and
  63. The PDL and special-PDL limits are untyped words.

* The objects table says how to find an area's regions, where each object
  in a region ends, and how a symbol and its print name are laid out, so
  that a band can be read object by object (`tools/object-walk`).
  - `region_lists`: `area_table` and `thread_table` name the two tables
    (with their area numbers in `AREA-LIST`) that chain an area's regions:
    the area table's entry for an area holds its first region, the thread
    table's entry for a region the next region of the same area. A word
    whose `end_bit` (`BOXED-SIGN-BIT`, bit 24) is set ends the chain, and
    its `number` field then holds the area number; an area-table word with
    the bit set means an empty area. `sites` are the microcode's two tests
    of the bit while consing. `fixed_areas` cites the cold-load builder
    giving fixed area i the single region i, which is how a reader finds
    the two tables. The constants file's comments on `REGION-LIST-THREAD`
    (qcom.lisp line 241) and the microcode's on `A-V-REGION-LIST-THREAD`
    (uc-parameters.lisp line 1062) put the end bit at bit 23, from the
    24-bit pointer of earlier systems; the code (the tests above, and
    `MAKE-AREA`'s store in sys/sys/qfctns.lisp line 2980) uses bit 24.
  - The size dispatches of the microcode's `STRUCTURE-INFO`, which the
    scavenger steps through a structure region with: `representation`
    (on the region's representation type), `list_words` (on a word's CDR
    code), `first_word` (on a structure's first word's data type),
    `header_types` and `array_types`. Each entry gives the value, its
    `name` (null for a code past the named ones, which the table's
    `REPEAT` fills), its `action` (`go` to `target`, `return`, or
    `illegal` for ILLOP) and `executes_next` (whether the instruction
    after the `DISPATCH` runs first). An `array_types` entry adds whether
    its data `words` are boxed and its `ARRAY-ELEMENTS-PER-Q` count n: n
    elements per word (rounded up) when positive, -n words per element
    when negative; types sharing a target must share n.
  - `sizes`: the size `kind` of every target and return the dispatches
    reach, with the prose `rule` written from the cited instructions and
    the values the kind needs (`words`, `boxed`, `unboxed`, `pc_field`,
    `length_word`, `length_field`, `size_word`, `plus`,
    `forward_words`). `words`, `boxed`, `unboxed` and `plus` are read from
    the label's instructions (a symbol's `words` must also equal
    `LENGTH-OF-ATOM-HEAD`), the fields and word offsets from the constants
    and data fields the label is checked to name, and the entries sized
    by the instruction after the dispatch must run it. Asserted by hand
    from the cited lines, not checked: `forward_words`, an array target's
    boxed or unboxed `words`, and that its element count is
    `ARRAY-ELEMENTS-PER-Q`'s. A structure object's size is the sum of its
    boxed and unboxed words; a list object runs to the first word whose
    CDR code ends it, and a header-forward word in a list counts
    `forward_words`. The scavenger itself needs no boundaries in a list
    region (it scans every word); the fixed list-represented areas hold
    tables, not lists.
  - `symbol`: its `words` (`LENGTH-OF-ATOM-HEAD`) and each cell's `word`:
    the print name is word 0, whose pointer field is the address of an
    `ART-STRING` array header (`GET-PNAME`); the value, function,
    property-list and package cells are the words the cell-location
    entries add. `strings`: a string's characters are packed
    `elements_per_q` to a word from the least significant byte
    (`STORE-STRING`).
  - `numbers`: the `fields` of a bignum header (sign, length), a
    flonum's header and second word (exponent, high and low mantissa)
    and a small flonum's pointer (exponent, mantissa), and the exponent
    `constants` (`FLONUM-EXPONENT-EXCESS`, `SMALL-FLONUM-EXPONENT-OFFSET`,
    `SMALL-FLONUM-MAX-EXPONENT`), each the arithmetic file's
    `DEF-DATA-FIELD` or `ASSIGN` with its citation
    (`docs/microcode-notes/numbers-contract.md` section 2).

* The ucode table gives the microcode variables Lisp reaches, the
  microcode's meters, the microcode symbols the profile names and the
  error table. A-memory indexes are word addresses in A memory; a
  `virtual_address` is `a_memory_virtual_address.value` plus the index.
  `microcode` lists, as a cross-reference only, the microcode symbols the
  symbol file places at that index (a symbol there is not evidence that it
  holds the variable; the microcode reuses some locations as scratch).
  - `version`: the microcode's `VERSION-NUMBER` and the error table's
    version; unverified when they differ.
  - `symbol_file`: the assembled symbol file (`sys/ubin/ucadr.sym`) as the
    guest's loader reads it (`reader`; `base_citation` for its base 8): a
    `-4` header and the assembler state, a `-2` header and
    (name memory value) triples, then `-1` (`blocks`), with the count of
    `symbols` and of each memory's (`memories`). A symbol's memory is
    `I-MEM`, `D-MEM`, `A-MEM`, `M-MEM` (its value an address within that
    memory, sized for the CADR by the constants file's
    `SIZE-OF-HARDWARE-*`) or `NUMBER` (a plain value).
  - `a_memory_virtual_address` (derived): the microcode's
    `LOWEST-A-MEM-VIRTUAL-ADDRESS`. The constants file writes
    `A-MEMORY-VIRTUAL-ADDRESS` as the low 25 bits of a `literal`;
    unverified, with the constant in `conflicts_with`, when those bits
    differ from the microcode's value.
  - `forwarding`: how the cold-load builder (`sys/cold/coldut.lisp`)
    forwards a variable's value cell: the `forward` data type it stores,
    `a_memory_first`, the A-memory index of the first listed A-memory
    variable, and `m_memory_property`, the property holding each M-memory
    variable's virtual address. Every forwarding store of the cold load is
    one of these loops or an `other_forwarded` store; any other is refused.
  - `a_memory_variables` and `m_memory_variables` (derived): the forwarded
    variables, each with its `a_memory` index (`first` plus its position;
    for M memory, from its property, cited) and `virtual_address`; the
    M-memory entries list both the M- and A-memory symbols at the index.
  - `other_forwarded`: the cold load's other forwarded names, each at
    `origin` plus the value (`index`) of a system-communication-area
    `word` (`word_citation`).
  - `meters` (derived): the counter-block names. They are not forwarded:
    the guest reads them at the A-memory index the A-memory variable
    `pointer` (at `pointer_a_memory`) holds plus their position, as untyped
    32-bit words (the microcode's comment on its counter area,
    `sys/ucadr/uc-parameters.lisp`). `first` is the microcode's `A-COUNTER-BLOCK-BASE`
    (`first_symbol`), which that variable is assembled to hold.
  - `symbols`: the symbols the table names: `trace` labels (the
    macroinstruction loop) and every symbol an error-table argument
    mentions that the symbol file defines (`error_table`). The match is by
    name only. A `RESTART` entry's name is not looked up, but the same name
    may appear as another entry's argument, so a restart name that is also
    a label is listed with the label's address, not the restart's.
  - `continuation_tokens`: the one registry of the micro-stack return
    addresses the contracts resume from or name (design 5.4 at 52fa4de): the misc
    destination tokens, `XUWR1+1` of the nonlocal contract, `UAPLY4R+1`
    of the callee contract (12.4), `M-T-TO-CPDL` and `POP-PP-J` of the
    numbers contract (6.5, pushed by name rather than by a call), and the
    EQUAL tokens of instruction contract 17.
    Each is an I-memory label plus an offset in microinstructions, named
    `LABEL` or `LABEL+offset` (octal). The labels, offsets, stated
    addresses and contract sections are kept in
    `tools/lib/lm/profile/ucode.rb`, the offsets counted from the cited
    microcode (a `CALL` returns to the instruction after it, a
    `CALL-XCT-NEXT` to the one after that); the extractor checks that
    each label is an I-memory symbol, that label plus offset is the
    address the contracts state (`value`), that each address lies in
    I-memory and that no two tokens share one. `contract` names the file
    and section that give the token's continuation. A contract that
    names a new token adds it here.
  - `microloads`: the microload records of docs/microcode-engine.md 3.6,
    one per microload (`name` is its partition). `control_store_sha256`
    is the record's key, formed as `key` says; it is the SHA-256 that
    `sources.lock` (`lock`) records for the committed control-store
    contents (`contents`). `boundary`
    is the dispatch table whose DISPATCH is a macroinstruction boundary,
    and `registers` are the A-memory and M-memory registers the boundary
    record reads, each with the values it `gives` (`definitions` names
    where those are defined). Each is a `ucadr.sym` symbol in the memory
    stated, as `symbols` records one. The symbol file and the contents
    are separate artifacts, so the extractor reads the contents file and
    writes the record only if the file has the SHA-256 the lock records,
    holds the whole control store, and has at least one DISPATCH through
    `boundary`, every one of them taking a halfword of `M-INST-BUFFER`
    chosen by LC (that M source, miscellaneous function 3, rotation bit 4
    set). `evidence/H9.md` section 5 gives the field set's reasons.
  - `error_table`: every entry of `sys/ubin/ucadr.tbl` (`list`, written in
    base 8 by `WRITE-ERROR-TABLE`, `writer`), with `confirm` for E7. An
    entry's `address` is what the table's `address` key says (from the
    assembler's comment on the error table in `sys/sys/cadrlp.lisp`); its
    `name`; `kind`, `annotation` for the names the error handler files in
    lists of its own (`annotations`, each with what it keeps, prose written
    from the function `annotations_source` names, which the reader cannot
    read whole) and `error` otherwise; `arguments` as data, a symbol as its
    name, an integer as a number and a list as an array; and, for a
    `RESTART`, `restart_address`, the address its first argument names
    (the entry's address plus one).

* The state table is the register classification of
  `docs/state-contract.md` sections 1.1-1.2 and the A-memory exclusions
  of its section 5, and is authoritative for them. The classification
  (which set each word is in, the `lm_state_t` field or device model of a
  hidden word, the X2 words, the provisional rows) is kept by hand in
  `tools/lib/lm/profile/state.rb` as rows of consecutive words named by
  their first and last microcode symbol; the contract gives each row's
  rationale. Addresses, names and citations come from the sources, and
  the extractor refuses rows that do not cover each named word exactly
  once. It also reads `ucode.json` and `layout.json` (extracted before
  it): a word is Lisp-visible, or marked `lisp_named`, exactly when the
  ucode table names it (`lisp_name`), and each A-memory array's location
  in `layout.json` must equal its `ASSIGN` in `uc-parameters.lisp`.
  - `contract` and `sets`: the contract sections the table settles, and
    each set: `lisp_visible`, `hidden`, `device_model`, `derived` (not
    held by the runtime, computed from state it holds) and
    `not_modelled`.
  - `registers`: `m_ap`, M-AP's M-memory index (the symbol file);
    `pdl_buffer_words`, `SIZE-OF-HARDWARE-PDL-BUFFER`; `x1`, the M-memory
    word and the bit (`%%M-FLAGS-PGF-WRITE` of `M-FLAGS-FIELDS-VALUES`)
    exclusion X1 leaves out.
  - `m_memory` and `a_memory`: `size` (the constants file) and `entries`
    in address order. A named word has `address`, its symbols (`names`,
    aliases included), `definition` (the line of `uc-parameters.lisp`
    that defines it, `NAME (value)`), `lisp_name`, `set`, `field` (with
    `field_index` within a field of several words) or `device`,
    `lisp_named`, `exclusion` and `reason`; a provisional row's words are
    `unverified` with the experiment in `confirm`. An unnamed block
    (`first`, `last`, `what`) is the M constants, the A-constant pool
    (from the symbol file's assembler state, cited in `header`), an
    A-memory array (length from the comment on its `ASSIGN`, kept with
    the classification) or unused. `exclusion` is `X2` where the
    classification says so, otherwise `X5` for every word that is neither
    Lisp-visible nor device-model, and absent on the rest. A-memory
    words below the M-memory size are the M words (`shadow`); `a_memory`
    lists the words from there on.
  - `memory_exclusions`: X3, the physical system-communication words of
    the reverse level-1 map (440-477), cited from the comment that says
    so in the constants file. The disk command lists (700-777) are not
    excluded: the pager writes them (`docs/state-contract.md` section 5).

* The transport table reads the transporter's dispatches the way the
  microcode assembler does (base 8, `#+CADR`): a `(REPEAT count item...)`
  inside a dispatch table stands for count copies of its items
  (`CONS-LAP-REPEAT-1`, `sys/sys/cadrlp.lisp`), count being a number or
  `NQZUSD` (`unused_data_types`). The microcode transports a word it has
  read, and checks a word it stores, by one dispatch on six bits: the data
  type and, below it, a map meta bit of the page the word points to
  (`dispatch_index`, `map_bits`). Map bit 19 set means the page is not old
  space; map bit 18 set means it is not in the extra-PDL area. So the
  entry for a word is code * 2 + map bit; `data_type` is null for an
  unused code.
  - `access_kinds`: the microcode's names for a transport or write test,
    each an `ASSIGN` of the dispatch (`name`, `dispatch` table, `map_bit`,
    `word` `read` or `written`) with its `i_arg` and the bits set in it
    (`i_arg_bits`).
  - `i_arg_bits`: what each bit asks of the handlers of a `family`:
    `transport` (`D-TRANSPORT`, `D-TRANSPORT-NO-EVCP`) or `write_test`
    (`D-GC-WRITE-TEST`), and the handlers that test it (`tested_by`). An
    access kind may only set bits its family defines. The PDL-buffer
    dumper's write test adds I-ARG bit 0 at its own site
    (`sys/ucadr/uc-page-fault.lisp`), so it is not an access kind.
  - `dispatches`: the three tables on data type and map bit. An entry's
    `target` is the handler it goes to, or null when the entry is the
    flags `P-BIT` and `R-BIT` (with the table's `default`): the dispatch
    drops through and the word is used as read.
  - `handlers`: each target and the labels its rules reach. `rules` are
    the handler's tests in order, of an I-ARG bit (`i_arg_bit`) or of a
    named field of the word (`word_field`), the first whose bit is in the
    state `when` names deciding (`then`); `otherwise` is what follows when
    none does: a `label` to go on to, or an outcome. `continues_at` names
    the shared code an outcome is reached through (`TRANS-INVZ`, which
    follows the external-value-cell, one-Q and header forwards alike);
    null when the outcome is the handler's own code. These are written in
    the extractor from the cited blocks and checked against them: the
    rules against the block's tests up to its last I-ARG test (a later
    test of the word belongs to an `otherwise` that depends on the word)
    and against every instruction there that reads the I-ARG, and the
    `otherwise` or `continues_at` label against the block's last
    unconditional jump, or without one the labels it falls through to.
    `depends_on_word` marks a handler whose outcome also depends on the
    word or the addresses involved, which the I-ARG alone does not decide;
    its `otherwise` names that outcome, and a test of the word reached
    before any I-ARG rule holds leaves the outcome to it. `TRANS-SRP` tests
    the word's `%%SELF-REF-MONITOR-FLAG` before its I-ARG bit 0, so no
    access kind decides a self-reference pointer by I-ARG: a monitor
    pointer goes to `TRANS-MONITOR` (an I-ARG test that traps, then in
    either case read the following word); any other is returned through `TRANS-EVCP-1` by a
    kind without I-ARG bit 0 (`ILLOP` with bit 2) and resolved as an
    instance variable by a kind with it. `TRANS-MONITOR`'s test names the
    A-constant 40 where the others name a bit field; the assembled
    instruction tests I-ARG bit 0, not the bit 5 its comment's intent (trap
    on a write) suggests, so the extractor reads such a test as one of bit
    0 and cites the disassembly (`evidence`,
    `profiles/100/evidence/trans-monitor.md`). `trap_restart` states what
    a restarted trap does: every handler calls `TRANS-REALLY-TRAP`, so it
    continues after its test with its `otherwise` (`TRANS-MONITOR` reads
    the following word); the extractor refuses a jump to the trap.
  - Outcomes (`action`): `return` the word; `transport`, the object is
    moved out of old space, the new pointer stored back and the word
    dispatched again; `forward` (`forward`: `external_value_cell`,
    `one_q`, `header`, `body`), the read moves to a new address and what
    it reaches is dispatched again (`forward_addresses`); `trap`, the
    error-table entry `error` is signalled, and the word the error
    handler supplies is returned; `illegal`, the microcode halts
    (`ILLOP`); and the unverified `self_reference` (`TRANS-SRP`, which
    the word decides, as above), `extra_pdl_check` and
    `stack_closure_check` (a stored pointer is copied out first when it
    would leave a temporary object referenced from elsewhere).
  - `old_space`: the dispatches the transport makes on the word it finds
    in old space (`D-TRANS-OLD`, by data type: `copy` the object, `snap`
    a GC-forward to its copy, `snap_through_header` for a body-forward,
    `by_representation` for a header-forward) and on the representation
    type of the region that header-forward points to
    (`D-TRANS-OLD-HDR-FWD`: a list region is copied, a structure region
    snapped).
  - `data_type_classes` (derived): `read_barrier` gives, for each
    transport table, whether its entry for map bit clear goes to an
    old-space handler and differs from the one for map bit set. `class`
    follows `D-TRANSPORT`: `pointer` under the barrier, `returned` when
    both entries drop through (immediates, but also headers and microcode
    entries, whose pointer field the transport ignores), else `other`,
    with its `handlers`.
  - `forward_addresses`: for each `forward`, the `handlers` that forward
    so and the new `address`: `pointer`, the forwarding word's pointer
    (`TRANS-INVZ`, for external-value-cell, one-Q and header forwards);
    `through_header`, for a body-forward: its pointer is the object's old
    header, which must hold a header-forward (else `ILLOP`), and the new
    address is that header-forward's pointer plus the word's offset from
    the old header, modulo 2^25 (`TRANS-BFWD`; the header is read without
    a transport); `next`, the address plus one (`TRANS-MONITOR`'s
    `following_word`). The handler starts the read and returns to the
    dispatch, which dispatches the word found there by the same access
    kind. `steps` cite the instructions that compute the address, each
    found as the one instruction of its block that names given symbols.
  - `actions` (derived): for each access kind and data type, the outcome
    for each map bit, with the `handler` the entry goes to.
  - `direct_addresses` (derived): a word pointing at or above
    `A-LOWEST-DIRECT-VIRTUAL-ADDRESS` in its 24-bit form (the windows and
    their 24-bit forms) takes its kind's outcome for map bit set (`outcome`). Such an
    address has no region: `GET-MAP-BITS` gives it both meta bits set and
    writes them to the map, and a page fault at an X-bus or Unibus
    address (`PGF-MM0`, whose constant is checked to set both) maps it
    with both set (an A-memory window fault writes no map); a map miss
    reads them clear (`PGF-L1A` fills a new second-level block with only
    the write enable). The extractor checks against `actions` that each
    outcome for map bit clear equals the one for map bit set or validates
    the bits first (`transport` at `TRANS-OLD0`, `extra_pdl_check` at
    `EXTRA-PDL-TRAP-1`) and then acts on them set. The gap (pointers
    100000000-176775777) is outside the rule: the map ignores pointer
    bit 24, so a gap pointer reads the map entry of the ordinary page
    2^24 below it, and its outcome depends on the map's history.
  - Not read: `D-PB-TRANS`, the PDL-buffer refill's dispatch, whose
    handler restores the refill and transports as `TRANSPORT-NO-EVCP`;
    `D-ILLOP-IF-BAD-DATA-TYPE`, which no instruction dispatches on (its one
    use is commented out); and `D-TRANS-COPY`, which picks how a copy is
    allocated. No handler tests I-ARG bit 5. `self_reference` stays
    unverified until the lockstep differential settles it.

## Processor table

`cadr.json` (hand-written, not produced by `extract`) holds the CADR
processor facts the microinstruction emulator is built from
(docs/microcode-engine.md 3.3 and 4.1): the 48-bit microinstruction word,
its four classes and their fields, the M functional sources, the
functional destinations, the output-bus and Q controls, the ALU and
conditional-ALU functions, the byte modes and mask rule, the jump
conditions, the transfer types, dispatch and the dispatch-memory entry,
sequencing (POPJ, OA modification, pass-around), the SPC stack, the PDL
buffer, OPC and the instruction-stream rules that affect decoding; the
memory interface (VMA, MD, cycle timing, page faults) and the two-level
map; the physical bus address space, the Unibus map, the bus-interface
registers and the diagnostic (spy) registers; the interrupt-control
register, interrupts, bus reset, machine reset and boot; and the
microload (MCR) and PROM image formats as the PROM reads them.

Devices appear only as address ranges (`xbus_io_devices`,
`unibus_addresses`). Their register semantics belong to `devices.json`, a separate
hand-written device table in this table's conventions, written with H11.
`io.json` is not that table: `extract` derives it from the microcode and
Lisp sources, and it records what the guest software expects (virtual
device addresses, windows, channel words, CSR bits). Each address the
device table and `cadr.json` give must agree with `io.json`'s derived
placement.

It differs from the extracted tables in three ways:

* `documents` names every source the entries cite: the release copy of AI
  Memo 528 (`memo`), the release microassembler, its symbols and its MCR
  writer (`cadrlp`, `cadsym`, `qwmcr`), each with its archive path and digest, and usim at the commit
  `reference/usim.pin` pins. Each entry's `sources` lists citations
  `{"doc", "lines": [first, last]}`, with `section` for the memo and `file`
  for usim. A document marked `binary` (the PROM image) is cited by
  0-based byte offsets, `"bytes": [first, last]`, instead of lines. No
  source text is copied; values are stated as facts.
* Codes are decimal; the memo and the assembler write them in octal. Bus
  addresses are octal strings, as the memo writes them: `"octal": [first,
  last]` for a range, `"address"` for one register.
* `status` is absent when the documents state the fact and usim agrees or
  is silent; `"unverified"` when sources disagree or none settles it, with
  `discrepancy` describing the disagreement; `"oracle-only"` when usim is
  the only source. Both carry `confirm`, the experiment that closes the
  entry (the register IDs of docs/microcode-engine.md 4.5 where one fits),
  and `default`, what the engine does until it is closed. An unproven
  entry whose form no control-store word of the PROM or `MCR1` has also
  carries `census`, pointing at the H12 census
  (`evidence/H12-census.md`, generated by `tools/ucode-census`, which
  fails unless `census` marks exactly those entries); the entry's default
  then only ever meets a word built at run time.
* Where the documents and usim disagree, `default` is usim's behaviour
  with a usim citation in `sources`, and `discrepancy` gives the
  documents' version (docs/microcode-engine.md 4.2); under `deviation`
  and `safety` the default departs from usim and `discrepancy` gives
  usim's behaviour beside the documents'. Every entry with a
  `discrepancy` names the basis of its default in `default_basis`:
  `usim`; `safety`, when usim's behaviour would be unsafe in the runtime
  and the default is a stop or a safe value, with the reason in `safety`;
  `deviation`, a departure from usim that the reference fork is to adopt,
  where `discrepancy` gives usim's behaviour and a `TODO.md` item names the
  entry for the fork change; `unused`, when the entry
  carries `census` and keeps a stop; or `documents_agree`.

A field's `bits` is `[high, low]` inside 0-47. Fields of one class do not
overlap unless both name each other in `shares` (a field and its sub-fields,
or the A source and the dispatch constant). Every field has
`default_value`, its value in a word that does not set it as the release
assembler (`cadrlp`) fills it, 0 where neither the hardware nor the
assembler supplies another; `class_default_values` overrides it for the
classes it names, and `default_note` says where the assembler's rule is
richer than one value. Fields that share bits agree on their defaults
there. A field whose values are codes has `table`, a list of links
`{"name": TABLE}`, each with `when` when other fields' values select that
table (`{"m_functional": 1}`). A code table is a list section whose
entries carry `code`; every coded entry has a symbol-like `name`, the
assembler's mnemonic where it has one, else a stable lower-case name
(`reserved_13` for a reserved or unlisted code, `illegal_4` for one the
memo marks illegal, `unnamed_16` for a defined but unnamed one). The
byte modes and transfer types carry `code` beside their bit values, MR
and R the high bit; a code with a class-specific meaning lists `classes`.
`sizes` gives each memory's `words` and `word_bits` (control store,
dispatch memory, A and M memory, PDL buffer, SPC stack, both map levels
and the physical word space), and `dispatch_memory.parity` the bit, the
bits it covers and its sense. A register entry with `width`
lists every bit in `bit_fields`, unused ones included, so its fields tile
the register. The ranges of `bus_address_space` tile the 22-bit physical
word addresses; device ranges lie inside their window and do not overlap.
`tests/tools/test_profile_cadr.rb` checks these rules, the citations and
the status fields.

## Operation catalog

`catalog/` holds the operation catalog (design.md 3.1). It is not a table
of facts read from the release but the coverage report built from the
tables, so it lives apart from them:

* `catalog/catalog.json` (generated by `tools/gen-catalog profiles/100`):
  one row per macroinstruction form and per misc number.
  - Rows: every distinct result of decoding all 65536 instruction words
    with the isa table. The opcode is read and widened as
    `operations.opcode` says; the first clause of `operations` whose
    conditions hold is taken, and a nested case the same way. Only the
    first halfword is read.
  - Undefined words: the clause or case taken is marked undefined, it
    names nothing (the zero word), or the microcode's dispatch entry for
    the word's `M-INST-OP` is `TRAP`. So is a misc number the misc table
    does not define. The reason gives both the disassembler's and the
    microcode dispatch's view, so a disagreement between the two shows.
  - A form's `name` is the first name list of its clause not indexed by
    `DEST` (destination lists are operands), else the case's `name`; its
    `id` is the microcode dispatch target and the name (`QIND3 POP`).
  - A misc instruction's number is `DISP` plus the misc extension
    (`misc_encoding`). Each number the misc table defines is one row,
    `MISC n`, named by its first entry, with all its `names` (aliases),
    `arguments` and `rest_arguments` (aliases must agree), any
    `conflicts_with` from the misc table, and `call_entry` when a DEFMIC
    for it has lisp-function-p: the cold load gives that function a
    `DTP-U-ENTRY` function cell whose microcode-entry word is the misc
    number less 200 octal, so a CALL of the function reaches the misc
    instruction's microcode (sys/cold/coldut.lisp,
    `MISC-STORE-MICRO-ENTRY`). Numbers below the misc table's lowest are
    grouped by the disassembler case that names them (`MISC AR-1`, ...).
  - `encoding`: the opcode as the disassembler reads it, the field values
    (`index`) and case conditions (`when`) that select the row, and
    `variants` when the misc case names variants of the instruction by
    `DEST` (FLOOR, CEILING, ... for `MISC 304`).
  - `operands`: what the clause says the word also carries: `address`,
    `destination`, `displacement` (the clause sets `DISP` outside the misc
    clause) and `index`.
  - `evidence`: the citations of the disassembler case (or clause) taken
    and of the misc entries.
  - The fields design 3.2 at 52fa4de lists that no table states: `contract`,
    `stack_effect`, `state_read`, `state_written`, `traps`, `allocates`,
    `external_effects`, `handler`, `test` (null until written) and
    `status` (`unverified` until written).
  - `counts`: the row's instructions executed in each phase of the
    traced run. The top-level `counts` gives the run's totals, the count
    at which the Listener phase starts, its last digest line, and every
    executed word in no row (`undecoded`). `inputs` lists the SHA-256 of
    every file read.
  - The JSON layout is the generator's own (two-space indent, empty
    containers on one line), independent of the json gem's version.
* `catalog/contracts.json` (hand-written): `rows` maps a row id to the
  hand fields above; any other field, an unknown id or a status other than
  `unverified`, `specified`, `implemented` or `reference-tested` is
  refused.
  - `allocates` says whether the row, as its contract specifies it, can
    allocate guest storage before it completes, directly or through
    anything it runs: a cons (`lm_alloc`, `lm_cons`), a make-list
    receiver's conses, the write test that copies an extra-PDL object
    out (`lm_alloc_write_test`, which every tested or typed write runs:
    `lm_write_tested`, `lm_write_typed`), stack cleaning
    (`lm_alloc_clean_pdl`) and a shrinking cons (`lm_alloc_uncons`). It
    is transitive because it serves the rule of design section 7 at 52fa4de that a
    handler holds no guest pointer in a C local across an allocation. A
    path on which the contract stops does not allocate, and a trap's
    switch to the error handler is not counted: the instruction has
    ended at the trap (design 5.4 at 52fa4de). Nor is the delivery to `D-LAST` or
    `D-RETURN`, or a call's activation: they run the call and return
    operations (instruction contract 14.8, 15.9; nonlocal contract 8.2),
    which can allocate, whatever the callee, on every row that delivers
    there (a make-list receiver's conses, the write test on a bound
    argument, a stack group's call cleaning and testing the outgoing
    stack group: stack-group contract 8.3); a handler treats that
    hand-over as an allocation point, and a row that activates a call
    itself (as `INTERNAL-APPLY` does) says so after its `no`. The text
    starts with `yes` or `no` (or is `false`) and names the paths.
* `catalog/frequency.txt` (generated by `tools/gen-catalog --frequency`):
  the rows by total count, most executed first, ties and rows never
  executed (rank `-`) by id.

The counts come from `evidence/S0.11-histogram.txt`, written by
`tools/trace-histogram` from a reference trace (evidence/S0.11.md).

## Tables

| Table | Source | Content |
|---|---|---|
| `disk.json` | `sys/cold/qcom.lisp`, `sys/io/disk.lisp`, `sys/io/dledit.lisp`, `sys/ucadr/uc-cold-disk.lisp`, `sys/ucadr/uc-parameters.lisp`, `sys/ucadr/uc-page-fault.lisp` | block size, label word encoding and character order (derived), pack geometry, label blocks, check word, validity tests and PROM bound, label fields, partition descriptor layout, band header block, system-communication words and band formats, page-number rule, valid-size floor; band data layout: format dispatch, low pages, region tables and walk, incremental-band blocks |
| `fef.json` | `sys/cold/qcom.lisp`, `sys/sys2/sgdefs.lisp`, `sys/sys/qfasl.lisp`, `sys/ucadr/uc-call-return.lisp`, `sys/ucadr/uc-parameters.lisp`, `sys/sys/qclap.lisp`, `sys/sys/qcp1.lisp`, `sys/sys2/disass.lisp`, `sys/sys2/describe.lisp`, `sys/ucadr/uc-storage-allocation.lisp` | header word indexes and length (derived), header fields, header word fields, header accessors, start PC (derived), halfword fetch, limit PC, argument descriptor fields, fast argument option (derived), ADL fields and their values, ADL origin and length units (derived), words after each ADL entry, ADL dispatch tables, boxed-part order, fast-FEF header types (unused), call-microcode references |
| `frame.json` | `sys/cold/qcom.lisp`, `sys/sys2/sgdefs.lisp`, `sys/ucadr/uc-parameters.lisp`, `sys/ucadr/uc-call-return.lisp`, `sys/ucadr/uc-macrocode.lisp`, `sys/ucadr/uc-stack-groups.lisp` | call-block words and layout (derived), call, exit and entry state fields, call-block accessors, ADI kinds, storing options, fields and layout, special-PDL fields and records, micro-stack, M-FLAGS and error-substatus fields compared with the microcode |
| `devices.json` | hand-written: `sys/doc/cadr.text`, `sys/doc/disk.text`, `sys/ucadr/promh.text`, `sys/ucadr/uc-cadr.lisp`, `sys/ucadr/uc-disk.lisp`, `sys/ucadr/uc-interrupt.lisp`, `sys/ucadr/uc-cold-disk.lisp`, usim | device register semantics (read, write, power-on, bus reset, interrupts) and the device record's (DEVS) framing and fields, with status, discrepancy and default per disputed fact; addresses checked against `io.json` and `cadr.json` |
| `io.json` | `sys/cold/qcom.lisp`, `sys/ucadr/uc-cadr.lisp`, `sys/ucadr/uc-interrupt.lisp`, `sys/window/cold.lisp`, `sys/window/tvdefs.lisp` | microcode device assigns, Xbus I/O and Unibus windows (derived) with Lisp's window definitions, device addresses placed in their windows (derived), Unibus channel words and CSR bits, the keyboard's wired channel and CSR modes, keyboard field names (values in `word`), interrupt-status fields, Unibus vector handlers, TV flag, frame-clock calls and disk request bit, Chaosnet CSR fields, register offsets and buffer leader, display depth (geometry unverified), device input paths (E12, derived) |
| `isa.json` | `sys/ucadr/uc-parameters.lisp`, `sys/ucadr/uc-macrocode.lisp`, `sys/cold/defmic.lisp`, `sys/sys/qclap.lisp`, `sys/sys2/disass.lisp`, `sys/sys/qfasl.lisp` | instruction width (derived), instruction fields, opcode, register and branch dispatch, LAP symbol values, destination field, branch conditions, instruction length, displacement sign extension, microcode branch and register-7 tests, branch displacement sign (derived), misc-number encoding (derived), misc-instruction required destinations, operation names, operand modes, register 7 bounds (derived), extended-address and long-branch layouts (long branch derived) |
| `layout.json` | `sys/cold/qcom.lisp`, `sys/cold/qdefs.lisp`, `sys/cold/coldut.lisp`, `sys/ucadr/uc-page-fault.lisp`, `sys/ucadr/uc-cadr.lisp`, `sys/ucadr/uc-parameters.lisp`, `sys/ucadr/uc-cold-disk.lisp`, `sys/ubin/ucadr.sym` | integer and hardware-size constants, address space (derived), areas with cold-load sizes and sets, fixed-area layout (derived), system-communication words, scratch-pad words (derived), region bits, page hash table fields compared with the microcode, page hash table geometry, hash (derived) and A-memory registers, physical-page data (derived), map reload and wired map bits (derived), direct address windows and the lowest direct address, state registers, A-memory arrays |
| `objects.json` | `sys/cold/qcom.lisp`, `sys/cold/coldut.lisp`, `sys/ucadr/uc-parameters.lisp`, `sys/ucadr/uc-storage-allocation.lisp`, `sys/ucadr/uc-fctns.lisp`, `sys/ucadr/uc-arith.lisp` | region-list encoding and the fixed areas' regions, the size dispatches of STRUCTURE-INFO with each target's size kind and values, array element counts, symbol words and cells, print-name reading, string packing, the bignum, flonum and small-flonum fields and exponent constants |
| `misc.json` | `sys/cold/defmic.lisp` | miscellaneous instructions: number, function and instruction names, argument counts, Lisp-function and QINTCMP flags |
| `sg.json` | `sys/cold/qcom.lisp`, `sys/sys2/sgdefs.lisp`, `sys/ucadr/uc-stack-groups.lisp`, `sys/ucadr/uc-interrupt.lisp`, `sys/ucadr/uc-call-return.lisp` | stack-group, regular-PDL and special-PDL leader words and structures, state-word fields, state codes, instruction dispatches, saved block (derived), what the saved state holds (microcode state marked), stack-group microcode references |
| `state-image.json` | `docs/state-contract.md` 2 and 3 (no release source: the image is the project's format) | the fixed layouts of state image version 3: every field's offset, width, element count and kind (value with its mask, reserved, checked with its rule, or any), the section order; `tools/gen-state-layout` checks it against the contract's tables and writes `include/lm/state_layout.h` |
| `transport.json` | `sys/cold/qcom.lisp`, `sys/ucadr/uc-parameters.lisp`, `sys/ucadr/uc-transporter.lisp`, `sys/ucadr/uc-page-fault.lisp`, `sys/ucadr/uc-stack-closure.lisp`, `sys/ucadr/uc-cadr.lisp` | transport dispatch index (derived), unused data-type count (derived), map meta bits, I-ARG bits, access kinds, the dispatches on data type and map bit, handler rules and continuations, forward addresses, old-space dispatches, data-type classes (derived), outcome of every access kind for every data type (derived), direct-address outcome (derived) |
| `ucode.json` | `sys/ubin/ucadr.sym`, `sys/ubin/ucadr.tbl`, `sys/cold/qcom.lisp`, `sys/cold/coldut.lisp`, `sys/sys2/usymld.lisp`, `sys/sys/cadrlp.lisp`; `sources.lock` (the committed `MCR1` control-store contents' digest) | microcode and error-table versions, symbol-file layout, A-memory virtual address (derived), value-cell forwarding, A- and M-memory variables and meters with their indexes and virtual addresses (derived), other forwarded names, named microcode symbols, the `MCR1` microload record, error-table entries with restart addresses |
| `word.json` | `sys/cold/qcom.lisp` | data types, CDR codes, word fields, fixnum range (derived), header types and fields, array types, array header and leader fields, array element sizes |
