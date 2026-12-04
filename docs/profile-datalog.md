# Profile tables as Datalog facts

The validation-heavy profile tables (design.md 3.1) are written as Datalog
facts and checked by Datalog constraints, run by the vendored awklog
interpreter (`vendor/awklog/`, BSD-2-Clause, [build](build.md) `AWKLOG`).
A table's facts say what the sources say; its rule file says what must
hold of them: fields that do not overlap, widths that sum to a word,
masks that equal the OR of their fields, codes that cover a range. The
Ruby loaders read the checked relations back and build the same models
they build from JSON, so the generators, the generated headers and
the C runtime do not change.

This replaces hand-written Ruby checks (coverage loops, overlap scans,
reference lookups) with declarations and labelled constraints that state
the property once, next to the data, and report every violating row.
Reference data that nothing checks beyond its shape stays JSON (section
10).

## 1. Files and roles

A converted table `T` is two files in `profiles/100/`:

| File | Holds | Written by |
|---|---|---|
| `T.dl` | facts only: one fact per line, citations and marks | by hand for a hand-maintained table (`state-image`, `devices`, `cadr`); by the extractor (`profiles/100/extract`) for an extracted one |
| `rules/T.dl` | `#decl` declarations, derived relations, labelled constraints | by hand; part of the profile's contract |

The facts file holds no rule, constraint or declaration, and the rules file
no fact about the machine, only closed vocabularies (the integer types and
their widths, the citation bases). A table whose checks read another
table's facts names both facts files on the command line (section 4): the
files of one run are one program, so relation names are unique across the
profile. A collision is a `declared twice` error the first time two
tables meet in one run.

`profiles/100/README.md` describes the facts format for readers of the
data; this document is the design.

## 2. Writing a table as facts

**One fact per line**, ending in `.`, in the order the JSON lists entries
(awklog ignores the order; reviewers read it). Where list order carries
meaning (state-image's section order, the word a device-record field
starts at), the order is a column of its own, an ordinal or the word
itself, and a constraint requires it dense from 0; nothing depends on the
order of lines. A long string stays
on its line; awklog strings cannot span lines. `%` comments may head a
group of facts and carry no data.

**Relations mirror the JSON sections.** A JSON list of records becomes one
relation whose columns are the record's scalar keys, in a fixed order the
declaration names. A key most records carry is a column, written out
even where JSON leaves its default (`count`, 1 unless stated). A key only
some records carry is a relation of its own, keyed like the record, so
that absence is a missing row and not a null: the byte count of a
byte-string field is `byte_string(Layout, Name, Bytes)`. A JSON enumeration of kinds
(`"kind": "value"` with `mask`, `"checked"` with `rule`) becomes one
relation per kind carrying that kind's own columns; a derived
`kind(Layout, Name, Kind)` unites them, and a constraint requires exactly
one kind per field.

```prolog
field(cpu, flags, 64, u32, 1).
value(cpu, flags, 0o1).
field(cpu, md_due, 109, u8, 1).
checked(cpu, md_due, "C1").
nested(idnt, band, 64, partition).
```

**Values.**

* Integers are written in the base the source uses: octal sources as
  `0o766042`, decimal as decimal, a mask the contract states in octal as
  `0o37777777777`. awklog reads every base as the same integer and writes
  decimal; the generators choose the base of what they emit. An integer is
  exact within +-(2^53 - 1). A value wider than 53 bits is written as two
  facts of named halves, or as a string the generator parses, and the
  table's declaration says which; no current state-image mask needs either
  (the widest is 48 bits).
* Names the sources or contracts spell (`"ALU"`, `"IDNT"`, rule ids such as
  `"F3"`, register names) are strings, exactly as spelt. awklog symbols
  must start with a lowercase letter, so making source names symbols would
  need case rules; strings need none.
* Symbols are the project's own vocabulary: fact ids, layout and field
  names the project defines, kinds, integer types (`u8` to `u64`), status
  marks and citation bases.

**Fact ids.** A relation whose rows are cited or marked has an `id` first
column, a symbol unique across the table, so citations and marks are
relations joined by id rather than one citation relation per fact
relation. Uniqueness is a declaration: every id-bearing relation feeds
`fact(Id, Relation)`, declared `lone per id`. A relation keyed by a
natural key that nothing cites (state-image's `(layout, name)`) has no id
column.

**Citations** are relations joined by fact id. The documents a table cites
are declared once, with the digest, instead of on every citation:

```prolog
document(memo, "AI Memo 528, The CADR Microprocessor (release copy)", "sys/doc/cadr.text", "31b3...").
cite_section(cs_size, memo, "Overview", 82, 82).
cite_file(cs_size, usim, "uexec.c", 52, 52).
```

A JSON `lines` pair is the `first` and `last` columns; a citation of a
release file by line and digest (README.md's `citation` form) is
`cite_line(Id, File, Line)` with the file's digest in `document`. The rule
file requires every id-bearing fact to have at least one citation unless a
mark explains why not.

**Marks** are relations joined by fact id:

| JSON | Facts |
|---|---|
| `"status": "unverified"`, `"confirm"` | `unverified(Id, "confirm text")` |
| `"status": "oracle-only"`, `"confirm"` | `oracle_only(Id, "confirm text")` |
| `"status": "derived"`, `"rule"`, `"derived_from"` | `derived(Id, "rule text")`, `derived_from(Id, OtherId)` per source fact |
| `"default"`, `"default_basis"` | `default(Id, "default text", Basis)`, `Basis` a declared symbol (`safety`, `usim`, ...) |
| `"discrepancy"` | `discrepancy(Id, "text")` |
| `"conflicts_with"` | `conflicts_with(Id, OtherId)` |
| `"statement"`, `"doc"`, `"note"` prose | `statement(Id, "text")`, `note(Id, "text")` |

The marks' rules become constraints: an unverified or oracle-only fact has
a confirm text and a default with a basis; a derived fact names at least
one source fact, each of which exists; a conflict names a fact of the
table. A mark is never inferred from the absence of another.

## 3. Checks as declarations and constraints

Shape checks are declarations: column types, intervals
(`offset: 0..1000000`), domains (a column typed by a relation holds only
that relation's values, so a field's layout must be a declared layout),
and multiplicity (`lone per`, `one per`). Every other check is a labelled
constraint, `label :: :- body.`, whose label names the property in the
violation report. The catalogue below uses state-image's derived
relations: `size(L, N, Bytes)` is an element's width from its type,
`top(L, N, Offset, Bytes)` a top-level field or nested layout with its
whole extent, `lsize(L, Bytes)` a layout's stated size and `type(T,
Bytes)` the closed table of integer types; `word` and `bits` are cadr's
words and their bit fields.

| Property | Constraint (state-image spelling) |
|---|---|
| no two fields overlap | `no_overlap :: :- top(L, A, OA, BA), top(L, B, OB, _), A != B, OA <= OB, OB < OA + BA.` |
| no byte is in no field | `no_gap :: :- top(L, _, O, B), E = O + B, lsize(L, S), E < S, not top(L, _, E, _).` with `starts_at_zero` and `fills` for the two ends |
| widths sum to the word | a stated size per layout or word (`lsize(L, Bytes) one per layout`, `word_bits`) and `fills`: the last field ends there |
| alignment | `aligned :: :- field(L, N, O, T, _), type(T, S), O mod S != 0.` |
| a mask fits its type | `mask_fits :: :- value(L, N, M), size(L, N, S), S <= 4, M >= shl(1, 8 * S).` (a u64 mask is bounded by its declared interval) |
| a device block is an even number of u32 | `devs_even :: :- devs_block(T, _), W = sum(C) { devs_field(T, _, _, C) }, W mod 2 != 0.` |
| a mask is the OR of its fields | `mask_or :: :- word(W, M), M != bor(F) { bits(W, _, F) }.` |
| a code range is covered once | a declared range relation (`code(0..N-1)`, derived by a bounded recursive rule) and `#decl entry(code: code, ...) one per code` |
| a reference resolves | a domain-typed column, or `known :: :- ref(_, X), not entry(X, _).` across tables |
| exactly one kind | `one_kind :: :- field(L, N, _, _, _), K = count { kind(L, N, _) }, K != 1.` |

Checks that need the layout's expansion (a nested layout's fields carry
its name as prefix and its offset added) are derived relations, so the
generators read the expansion instead of computing it again. Expanded
names are strings, and the recursion is guarded, since a layout that
contains itself would otherwise build ever longer names until awklog's
string limit stops the run with no constraint reported:

```prolog
contains(L, Sub) :- nested(L, _, _, Sub).
contains(L, Sub) :- contains(L, M), nested(M, _, _, Sub).
no_cycle :: :- contains(L, L).
flat(L, cat(N), O, S, C) :- field(L, N, O, _, C), size(L, N, S).
flat(L, cat(N, "_", M), O + P, S, C) :-
    nested(L, N, O, Sub), not contains(Sub, Sub), flat(Sub, M, P, S, C).
```

A check against prose stays in Ruby: state-image's comparison of its
layouts with the layout tables of [state contract](state-contract.md)
sections 2 and 3 parses Markdown, which is not Datalog's job. The loader
runs it on the model the Datalog run returns.

## 4. How generators consume a table

One awklog run per loader call checks the table and exports it:

```sh
$(AWKLOG) -T -E -F tsv profiles/100/T.dl profiles/100/rules/T.dl [U.dl rules/U.dl ...]
```

A table whose checks read table `U` names both of `U`'s files, so `U`'s
declarations type its facts and `U`'s constraints run in this run too.

* `-T` requires a declaration for every relation a fact states, so a
  misspelt relation is an error, not an empty relation. (`-W` adds
  nothing here: under `-E` every declared relation counts as read.)
* `-E` writes every declared relation, sorted by value, as count-headed
  tsv blocks (name and arity with the row count, then the column names,
  then the rows). A run that fails any declaration or constraint writes no
  export at all, so a loader never sees partly checked data.
* The rows of each relation come out sorted as `-s` sorts them, on every
  awk, so the export is a pure function of the files.

`tools/lib/lm/datalog.rb` (one small module) runs the wrapper with
`Open3.capture3` and an environment it sets itself: `AWK` from the
build, `AWKLOG_AWK` the vendored `awklog.awk`, and `AWKLOG_LIBEXEC` and
`AWKLOG_STDERR` removed, so the ambient environment cannot substitute an
unpinned engine. It raises `LM::Datalog::Error` with awklog's standard error
when the status is not 0, and parses the export into relations. A loader
names the columns it expects for each relation it reads, with their Ruby
type (`Integer`, `String`, `Symbol`); the reader checks the exported
header row against those names, so a renamed or reordered column fails
loudly, and converts each cell (tsv unescaping: `\\`, `\t`, `\n`, `\r`,
`\e`). The loader then builds the same `Data` model it builds from JSON
(`LM::StateLayout::Model` for state-image), and every consumer of
the model, the generator, the Ruby validator and the sample builder, is
unchanged. The generators keep emitting C; the generated headers stay
byte-identical, which `make check-generated` enforces against the
committed copies.

Ad-hoc questions use the same files: `$(AWKLOG) -s -q 'flat(L, N, O, S, C)?'
profiles/100/state-image.dl profiles/100/rules/state-image.dl`.

The Makefile rule of each generated header lists the facts and rules files
it reads; the rules always run (`FORCE`), like every generated file's.

## 5. Reproducibility

The export depends only on the files: awklog sorts every block, runs awk
with `LC_ALL=C`, and evaluates without clock, environment or file system
access beyond the files named. The pilot export (section 8) is
byte-identical under BWK awk 20200816, mawk 1.3.4 and gawk; CI's Ubuntu
awk is mawk. The vendored copy is pinned by commit and SHA-256
(`vendor/awklog/README`, checked by `tests/tools/test_awklog.rb`), and an
update is a commit that changes the files and the digests together.

Extracted tables stay reproducible from the pinned sources: the extractor
writes `T.dl` deterministically, as it writes JSON, with one fact per
line in a fixed order.

## 6. Error reporting

Every error names a file, a line and the property:

* A fact of the wrong type or outside its interval is reported at the
  fact: `state-image.dl:41:1: error: field(cpu, q, 72, u32, 0): 0 is
  outside 1..65536 (column count)`. Every such fact is reported before the
  run stops.
* A violated constraint is reported once per violating row, at its label's
  line, with the row's variables:
  `rules/state-image.dl:35:1: error: constraint no_overlap violated:
  L=cpu, A=bits, OA=68, BA=4, B=q, OB=70`. Every constraint runs and every
  violation is listed.
* awklog writes integers in decimal. A constraint over a mask binds the
  octal spelling as a variable of its own (`MO = oct(M, 1)`), so the report
  shows the value as the source wrote it.
* A broken multiplicity names the key and quotes the rows:
  `fact: 2 rows for id=cs_size (lone per id): ...`.

Standard error is printable ASCII (awklog escapes every other byte as
`\xHH`), so a hostile string in a fact cannot drive the terminal. The Ruby
reader raises with that text verbatim; it never parses diagnostics.

## 7. Trust

awklog is a build tool like Ruby: it decides whether a table is accepted
and what the loaders see, never what the runtime does except through the
generated headers. An engine bug can do two things, and each has a guard:

1. **Accept a bad table** (a constraint that should fire does not). Every
   negative test of the Ruby checks a conversion replaces is kept as a
   tool test that feeds a broken copy of the facts and asserts the
   violation's label (for state-image, `test_state_layout.rb`'s overlap,
   gap and odd device block cases; its contract-table cases stay with the
   Ruby check of section 3), plus a case per new constraint. Section 8
   lists the violations a scratch conversion's constraints draw on
   hand-broken copies.
2. **Return wrong rows.** The generated headers must stay byte-identical
   (`check-generated`), the C unit tests consume those headers, and the
   loader's model is compared with the JSON loader's model at conversion
   (section 9). After conversion the headers are the guard.

The tool tests also run each converted table under `-D naive` and `-I`,
awklog's reference evaluator and unindexed joins, and require the same
export; that costs under 0.3 s for state-image. awklog's own suite checks the two
evaluators against each other under four awks. Its licence is BSD-2-Clause
by the project's author; the vendored files keep their notice
(`vendor/awklog/LICENSE`).

## 8. Performance

Provisional: measured once, on macOS, with a scratch conversion of
`state-image.json` that is not committed (208 facts, 17 declarations, 11
rules, 14 constraints; the query or export of the 81 expanded fields).
The state-image pilot commits its facts and rules and replaces these
figures with reproducible ones.

| Run | BWK awk | mawk | gawk |
|---|---|---|---|
| check and `-s -F tsv` query, the table as is | 0.16 s | 0.10 s | 0.13 s |
| check and `-T -W -E -F tsv` export | 0.17 s | | |
| the export under `-D naive`; under `-I` | 0.17 s; 0.29 s | | |
| check and query, the same facts repeated 25 times (4,850 facts, 9,225 derived) | 3.2 s | 1.9 s | 2.1 s |

The query output is byte-identical under the three awks, and the export
under the default engine, `-D naive` and `-I`. The 81 expanded fields
equal the Ruby loader's, which takes 0.12 s, Ruby start-up included.
Broken copies of the facts (a field moved onto its neighbour, a mask
wider than its type, a field narrowed to leave a gap) draw `no_overlap`,
`no_gap`, `aligned`, `mask_fits` and `fills`, and nothing else. The
25-fold run used 26,833 of awklog's default 2,097,152 cells and 91,079
steps, so the default limits hold with a wide margin.

Provisional: `devices.json` (4,198 JSON lines) and `cadr.json` (1,327
lines, but dense) are expected to land between the two rows, a second or
two each under BWK awk, so `make generate` grows by a few seconds. The
devices pilot measures it; if a table takes more than about 5 s, its
loader caches the export under `$(BUILD)` keyed by the digests of its
input files, and nothing else changes.

## 9. Conversion and pilot order

Each table converts in its own change:

1. A converter (a one-off Ruby script, kept only in the commit that uses
   it) writes `T.dl` from `T.json`; the rules file is written by hand from
   the loader's checks and the table's prose rules.
2. A transitional test loads the model both ways and requires them equal
   (`==` on the `Data` values), and the generated headers are byte-identical.
3. The JSON file, its Ruby checks and the transitional test are deleted in
   the same change; the negative tests move to the facts form (section 7).
   The three pilot tables have no extractor; for a later, extracted table
   the extractor writes `T.dl`.

The order:

1. **`state-image`.** Small, no citations, the clearest set of layout
   checks (coverage, overlap, kinds, masks), one generator
   (`gen-state-layout`) and two Ruby consumers. It proves the reader, the
   Makefile wiring and the error path.
2. **`devices`.** The device registers and the device record's fields:
   citations and marks at scale (67 marked entries), masks, the `devs`
   fields state-image reads, so it also proves a two-table run.
3. **`cadr`.** Microinstruction fields, bit ranges, functional sources
   and destinations, the ALU table: the bit-field width and OR checks,
   code coverage, and three generator outputs (`cadr_table.h`,
   `alu_table.h`, the ALU vectors).

## 10. What stays JSON

A table converts when a generator or a test checks structure in it
(overlap, tiling, widths, coverage, cross-table references); it stays
JSON when its checks are no more than its shape, since Datalog would then
add a second format without removing a check. A table no kept code reads
after the move to the [microinstruction emulator](microcode-engine.md)
is deleted, not converted.

| Class | Tables |
|---|---|
| Datalog: the pilots, in order | `state-image`, `devices`, `cadr` |
| Datalog after the pilots, each on its own measured merit | `word`, `disk`, `layout`, `fef`, `objects`, `transport`, `isa` |
| JSON: reference data | `io`, `misc`, `ucode` |

Each later table converts only if its pilot-style change deletes more
Ruby checking than it adds rules; `transport` and `isa` first need the
question whether their kept consumers outlive the macro-level code
(`TODO.md`).

## 11. Limits

* Integers are exact within +-(2^53 - 1); wider values are split or
  written as strings (section 2).
* No compound terms: a record with nested structure is several relations
  joined by id.
* A string is one line; prose with line breaks uses `\n`.
* awklog's defaults bound a run at 2,097,152 cells, enough for every
  table by the measurements above; the loader passes no `-L` or `-S`.
