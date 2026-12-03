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
  empty, and the last part is the unboxed code. Some fields are prose
  written from the cited lines rather than read by the extractor:
  `init_word.options[].holds`, each `adl_dispatch` table's `when`, and each
  `boxed_layout` part's `part`, `contents` and `words`.

## Tables

| Table | Source | Content |
|---|---|---|
| `fef.json` | `sys/cold/qcom.lisp`, `sys/sys2/sgdefs.lisp`, `sys/sys/qfasl.lisp`, `sys/ucadr/uc-call-return.lisp`, `sys/ucadr/uc-parameters.lisp`, `sys/sys/qclap.lisp`, `sys/sys/qcp1.lisp`, `sys/sys2/disass.lisp`, `sys/sys2/describe.lisp` | header word indexes and length (derived), header fields, header word fields, header accessors, start PC (derived), halfword fetch, limit PC, argument descriptor fields, fast argument option (derived), ADL fields and their values, words after each ADL entry, ADL dispatch tables, boxed-part order, call-microcode references |
| `isa.json` | `sys/ucadr/uc-parameters.lisp`, `sys/ucadr/uc-macrocode.lisp`, `sys/cold/defmic.lisp`, `sys/sys/qclap.lisp`, `sys/sys2/disass.lisp`, `sys/sys/qfasl.lisp` | instruction width (derived), instruction fields, opcode, register and branch dispatch, LAP symbol values, destination field, branch conditions, instruction length, displacement sign extension, microcode branch and register-7 tests, branch displacement sign (derived), misc-number encoding (derived), misc-instruction required destinations, operation names, operand modes, register 7 bounds (derived), extended-address and long-branch layouts (long branch derived) |
| `misc.json` | `sys/cold/defmic.lisp` | miscellaneous instructions: number, function and instruction names, argument counts, Lisp-function and QINTCMP flags |
| `word.json` | `sys/cold/qcom.lisp` | data types, CDR codes, word fields, fixnum range (derived), header types and fields, array types, array header and leader fields, array element sizes |
