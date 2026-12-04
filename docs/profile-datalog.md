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
their widths, the citation forms and the bases of defaults). A table whose checks read another
table's facts names both facts files on the command line (section 4): the
files of one run are one program, so relation names are unique across the
profile. A collision is a `declared twice` error the first time two
tables meet in one run.

`profiles/100/README.md` describes the facts format for readers of the
data; this document is the design.

## 2. Writing a table as facts

**One fact per line**, ending in `.`, in the order the JSON lists entries
(awklog ignores the order; reviewers read it); nothing depends on the
order of lines. Where list order carries meaning, it is a column of its
own: an ordinal, dense from 0, which a constraint requires, so it
preserves the list's order and nothing more (state-image's section
order, a device record's fields). A position that is a quantity is
never stored as an ordinal: the word a device-record field starts at is
not dense, since a field of `count` words starting at word `W` occupies
`W` to `W + count - 1`, so a four-word buffer at word 1 puts the next
field at word 5. The device table states only the order and the counts,
so the facts do the same, and the start words are a derived relation,
contiguous extents by construction:
`devs_start(D, 0, 0) :- devs_block(D, _, _).` and
`devs_start(D, I + 1, W + C) :- devs_start(D, I, W), devs_field(D, I, _, C, _, _, _).` Nothing the sources never stated, such as a
block's size, is written as a fact for a constraint to check the
converter against. A long string stays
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
  marks, citation forms and the bases of defaults.

**Fact ids.** A relation whose rows are cited or marked has an `id` first
column, a symbol unique across the table, so citations and marks are
relations joined by id rather than one citation relation per fact
relation. The prefix says which list an id comes from (devices'
`reg_`, `beh_`, `irq_` and `rst_`, then the device and the entry's
name), since one device may have a register and a behaviour of one
name. Uniqueness is two declarations. Each id-bearing relation
declares its own id column unique (`#decl register(id: symbol, ...) lone
per id`), so two rows of one relation with one id fail. Every id-bearing
relation also feeds `fact(Name, Relation)`, declared `lone per name`, so
one id in two relations fails. The projection alone is not enough: two
rows `register(irq, ...)` project to the one row `fact(irq, register)`,
which `lone per name` accepts. Each table's rules file feeds its id-bearing
relations once into a relation of its own, `devices_fact(Id, Relation)`
for devices, and derives `fact(I, R) :- devices_fact(I, R).`; a rule
that holds for one table only ranges over that table's relation. Which
relations feed it is a list a maintainer writes, so the loader checks it
by construction: every row `(Id)` of every exported relation `R` whose
first column is named `id` must have the row `fact(Id, R)`, or the load
fails, so a new id-bearing relation left out, or fed only in part,
cannot pass `cited` or a table-only rule unseen; an empty relation
needs no row. Mark and citation relations are joined by id but are not
facts: their first column is named `fact` and typed by `fact`
(`#decl status(fact: fact, status: status_kind) lone per fact`), so the
check passes over them; `fact` and `devices_fact` name theirs `name`,
and a derived relation keyed by a fact (`register_range`) names its key
after the relation (`register`), for the same reason. A relation keyed by a natural key that nothing
cites (state-image's `(layout, name)`) has no id column; its key is
declared unique the same way (`lone per (layout, name)`).

**Citations** are relations joined by fact id. The documents a table cites
are declared once, with the digest or commit, instead of on every
citation. A document also declares the one form its citations take, which
replaces the JSON `binary` flag and the per-document key rules:

```prolog
document(memo, "AI Memo 528, The CADR Microprocessor (release copy)").
release_file(memo, "sys/doc/cadr.text", "31b3...").
cites_by(memo, section).
document(prom_image, "Assembled PROM microload").
release_file(prom_image, "sys/ubin/promh.mcr", "2c66...").
cites_by(prom_image, bytes).
document(usim, "usim").
commit(usim, "9f0c...").
cites_by(usim, file).
cite_section(cs_size, memo, "Overview", 82, 82).
cite_file(cs_size, usim, "uexec.c", 52, 52).
cite_bytes(boot_entry, prom_image, 0, 11).
```

| Form | Relation | Range |
|---|---|---|
| `lines` | `cite_lines(Id, Doc, First, Last)` | 1-based lines, `First` and `Last` declared `1..10000000` |
| `section` (the memo) | `cite_section(Id, Doc, Section, First, Last)` | 1-based lines, with the section's title |
| `file` (usim) | `cite_file(Id, Doc, File, First, Last)` | 1-based lines of the named source file |
| `bytes` (a binary document, the PROM image) | `cite_bytes(Id, Doc, First, Last)` | 0-based byte offsets, declared `0..10000000` |

A derived `cites(Id, Doc, Form, First, Last)` unites the four, and the
rules require `First <= Last` and the document's declared form
(`cites_form :: :- cites(_, D, F, _, _), not cites_by(D, F).`), so a
memo citation without a section, a usim citation without a file and a
byte citation of a text document all fail. `cites_by` is `one per doc`
over `document`. A citation of a release file by line and digest
(README.md's `citation` form, in the extracted tables) is
`cite_line(Id, File, Line)`, its `File` typed by a relation of the
release files the table cites, each with its digest.

A document's other keys: `pin` (the file that pins usim's commit) is
`pin(Doc, "reference/usim.pin")`, `lone per doc`; `note` is
`document_note(Doc, "text")`.

**Shared metadata.** The documents, the metadata relations and their
constraints are the same for every table, so they are not repeated per
table: `profiles/100/documents.dl` holds every document once, and
`rules/metadata.dl` declares the citation and mark relations, `fact`,
the `status_kind` and `basis` vocabularies and the constraints of the
table below. Every run names both once, whatever tables it holds, so a
two-table run (devices with cadr) declares nothing twice. Fact ids are
unique across the profile, which `fact`'s `lone per name` checks in every
run that holds two tables; a table whose natural names could collide
prefixes its ids (`cadr_`, `dev_`). A rule that holds for one table only
(devices' basis on every unproven entry) lives in that table's rules
file and names that table's relations.

**Marks** are relations joined by fact id, one relation per JSON key, so
no key is folded into another and each can be checked on its own:

| JSON | Facts |
|---|---|
| `"status"` | `status(Id, S)`, `lone per fact`; `S` typed by the shared `status_kind` (`unverified`, `oracle_only`, `derived`); a table that admits fewer forbids the rest in its own rules |
| `"confirm"` | `confirm(Id, "text")`, `lone per fact` |
| a derived fact's `"rule"`, `"derived_from"` | `rule(Id, "text")`, `lone per fact`; `derived_from(Id, OtherId)` per source fact. A `rule` key that is not a derivation is data of its record, not a mark: a device field's prose rule is a column of `devs_field`'s row, state-image's checked-kind rule id is `checked`'s column |
| `"default"` | `default(Id, "text")`, `lone per fact` |
| `"default_basis"` | `default_basis(Id, Basis)`, `lone per fact`; `Basis` typed by the closed `basis` (`usim`, `unused`, `safety`, `deviation`, `documents_agree`). A relation of its own, since cadr has unproven entries with a default and no basis (`tape_controller`) |
| `"safety"` | `safety(Id, "reason")`, `lone per fact` |
| `"census"` | `census(Id, "text")`, `lone per fact` |
| `"discrepancy"` | `discrepancy(Id, "text")`, `lone per fact` |
| `"conflicts_with"` | neither pilot has one; an extracted table's names an entry with a line or a citation (`fef.json`), and its relation is designed when that table converts |
| `"statement"`, `"doc"`, `"note"` prose | `statement(Id, "text")`, `note(Id, "text")` |

A mark is never inferred from the absence of another. Every metadata rule
the JSON tables enforce (`tests/tools/test_profile_cadr.rb`,
profiles/100/README.md) has one home after conversion:

| Rule | Home |
|---|---|
| every id-bearing fact cites at least one source | constraint `cited`: `:- fact(Id, _), not cites(Id, _, _, _, _).`; the first extracted table adds `not cite_line(Id, _, _)` with `cite_line` |
| a citation names a known document, in its declared form, `First <= Last`, lines from 1 and bytes from 0 | domain-typed `Doc` column, `cites_form`, intervals, and `range_order :: :- cites(Id, _, _, A, B), A > B.` |
| every document but usim names a release file under `sys/` and a 64-digit hex digest | `release_file` and `commit` each `lone per doc`; `two_sources :: :- release_file(D, _, _), commit(D, _).` and `no_source :: :- document(D, _), not release_file(D, _, _), not commit(D, _).`; `release_path :: :- release_file(_, F, _), substr(F, 1, 4) != "sys/".`, and `digest_length` (64) and `digest_hex`, every byte, through a `byte_position` relation of 1 to 64, in a closed `hex_digit` vocabulary |
| usim's commit is `reference/usim.pin`'s | Ruby, on the exported metadata: the pin is a file outside the profile |
| names are unique within each list | `lone per` on the list's key (`lone per (device, name)`) |
| a status is one of the table's statuses | `status`'s domain-typed column |
| cadr and devices have no derived facts | `no_derived :: :- status(Id, derived), devices_fact(Id, _).` in `rules/devices.dl`, and the same over `cadr_fact` in cadr's |
| every fact with a status has a confirm | `confirm_needed :: :- status(Id, _), not confirm(Id, _).` |
| an unverified or oracle-only fact has a default | `default_needed :: :- status(Id, S), S != derived, not default(Id, _).` |
| every unproven fact names the basis of its default | devices only, in `rules/devices.dl`: `basis_needed :: :- status(Id, _), devices_fact(Id, _), not default_basis(Id, _).`; cadr has oracle-only entries without a basis |
| a disputed fact (a discrepancy or a basis) has a basis in the closed set | `disputed_basis :: :- discrepancy(Id, _), not default_basis(Id, _).`; the set is `default_basis`'s domain |
| a derived fact has a rule and at least one source fact, each of which exists | `derived_rule :: :- status(Id, derived), not rule(Id, _).`, `derived_sources` the same for `derived_from`, and `derived_from`'s second column typed by `fact` |
| a settled fact (no status) carries no confirm, default, basis, discrepancy or safety | `settled_confirm :: :- confirm(Id, _), not status(Id, _).` and one per relation (`settled_default`, ...) |
| every discrepancy is on an unverified fact | `disputed :: :- discrepancy(Id, _), not status(Id, unverified).` devices' rule; cadr's data meets it and adopts it |
| a safety reason goes with the safety basis, and only with it | `safety_basis :: :- default_basis(Id, safety), not safety(Id, _).` and its converse `safety_reason` |
| a usim-based default has a usim citation | `usim_basis :: :- default_basis(Id, usim), not cite_file(Id, usim, _, _, _).` |
| an unused-based default has a census | `unused_basis :: :- default_basis(Id, unused), not census(Id, _).` |
| `documents_agree` has no discrepancy | `agree_basis :: :- default_basis(Id, documents_agree), discrepancy(Id, _).` |
| a deviation gives usim's behaviour as its discrepancy | `deviation_basis :: :- default_basis(Id, deviation), not discrepancy(Id, _).` |
| a deviation's entry is named by a `TODO.md` line | Ruby, on the exported metadata: `TODO.md` is prose |
| an oracle-only fact cites usim | `oracle_usim :: :- status(Id, oracle_only), not cite_file(Id, usim, _, _, _).` |
| an oracle-only fact is named in `docs/compatibility.md` | Ruby, on the exported metadata: prose |
| `census` marks exactly the entries whose form no loaded word has | `tools/ucode-census`, reading the exported `census` and `status` relations once cadr converts (section 9) |
| a conflict names a fact of the table | `conflicts_with`'s second column typed by `fact` |
| every required text (confirm, default, rule, safety, census, discrepancy, and a table's own, such as a device record field's rule) is not blank | `text(Owner, T)` unites them, a table's rules file adding its own; `blank :: :- text(Id, T), length(T) = 0.` and `blank_start :: :- text(Id, T), E = substr(T, 1, 1), blank_byte(E).` with `blank_end` for the last byte, `blank_byte` the closed set `" "`, `"\t"`, `"\n"`, `"\r"`; so a text is non-empty and trimmed, which is stricter than Ruby's `strip.empty?` and implies it |

A JSON key that has no row in this mapping makes the converter fail, so no
metadata is dropped in silence.

## 3. Checks as declarations and constraints

Shape checks are declarations: column types, intervals
(`offset: 0..1000000`), domains (a column typed by a relation holds only
that relation's values, so a field's layout must be a declared layout),
and multiplicity (`lone per`, `one per`). Every other check is a labelled
constraint, `label :: :- body.`, whose label names the property in the
violation report. The catalogue below uses state-image's derived
relations: `size(L, N, Bytes)` is an element's width from its type,
`top(L, N, Offset, Bytes)` a top-level field or nested layout with its
whole extent, `lsize(L, Bytes)` a layout's size (its records' offset,
or else its fields' furthest end, since state-image states no size) and
`width(T, Bytes)` the closed table of integer types; `word` and `bits`
are cadr's words and their bit fields.

| Property | Constraint (state-image spelling) |
|---|---|
| an id or key names one row | `lone per id` on each id-bearing relation and on `fact(Id, Relation)` (section 2); `lone per (layout, name)` on a natural key |
| no two fields overlap | `no_overlap :: :- top(L, A, OA, BA), top(L, B, OB, _), A != B, OA <= OB, OB < OA + BA.` |
| no byte is in no field | `starts_at_zero`, `no_gap` and `fills`, defined in the example below |
| widths sum to the word | a size per layout or word (`lsize(L, Bytes) one per layout`, `word_bits`) and `fills`: the last field ends there |
| alignment | `aligned :: :- flat(L, N, O, Leaf, F), field(Leaf, F, _, T, _), width(T, S), O mod S != 0.`, over the expansion, so a nested layout at an odd offset fails too |
| a mask fits its type | `mask_fits :: :- value(L, N, M), size(L, N, S), shr(M, min(8 * S, 53)) != 0, MO = oct(M, 1).` (`shr` counts at most 53 bits, so a u64 mask is bounded by its declared interval) |
| a device block is an even number of u32 | `devs_even :: :- devs_block(D, T, _), W = sum(C) { devs_field(D, _, _, C, _, _, _) }, W mod 2 != 0.` |
| a mask is the OR of its fields | `mask_or :: :- word(W, M), M != bor(F) { bits(W, _, F) }.` |
| a code range is covered once | a declared range relation (`code(0..N-1)`, derived by a bounded recursive rule) and `#decl entry(code: code, ...) one per code` |
| a reference resolves | a domain-typed column, or `known :: :- ref(_, X), not entry(X, _).` across tables |
| exactly one kind | `one_kind :: :- field(L, N, _, _, _), K = count { kind(L, N, _) }, K != 1.` |

**Worked example: a layout is tiled.** Every helper a constraint above
names is an ordinary derived relation or labelled constraint in the rules
file; nothing is built in. This complete program checks that each
layout's members cover its bytes exactly; it runs as is under the
standard invocation (section 4):

```prolog
#decl layout(name: symbol).
#decl lsize(layout: layout, bytes: 1..65536) one per layout.
#decl top(layout: layout, name: symbol, offset: 0..65535, bytes: 1..65536)
    lone per (layout, name).

layout(ok).
lsize(ok, 8).
layout(gap).
lsize(gap, 8).
layout(late).
lsize(late, 8).
layout(short).
lsize(short, 8).
top(ok, a, 0, 4).
top(ok, b, 4, 4).
top(gap, a, 0, 2).
top(gap, b, 4, 4).
top(late, a, 2, 6).
top(short, a, 0, 4).

% end(L, E): some member of L ends just before byte E.
end(L, E) :- top(L, _, O, B), E = O + B.

% The first member starts at byte 0.
starts_at_zero :: :- lsize(L, _), not top(L, _, 0, _).
% Every member that ends inside the layout is followed by one at that byte.
no_gap :: :- end(L, E), lsize(L, S), E < S, not top(L, _, E, _).
% The last member ends at the stated size.
fills :: :- lsize(L, S), M = max(E) { end(L, E) }, M != S.
```

With `no_overlap`, the three constraints say the members tile `0` to
`S - 1`: the first starts at 0, each member that ends early is followed
by one starting where it ends, and the furthest end is the size. The run
reports every violating row, each prefixed with the file and line of
the constraint, and exports nothing:

```text
error: constraint starts_at_zero violated: L=late
error: constraint no_gap violated: L=gap, E=2, S=8
error: constraint no_gap violated: L=short, E=4, S=8
error: constraint fills violated: L=short, S=8, M=4
```

A layout with no members has no `end` row, so `max` has no group and
`fills` draws nothing; `starts_at_zero` reports it.

Checks that need the layout's expansion (a nested layout's fields carry
its name as prefix and its offset added) are derived relations, so the
generators read the expansion instead of computing it again. A row of
`flat(L, Name, Offset, Leaf, Field)` places field `Field` of layout
`Leaf` at `Offset` of `L` under its expanded name, so the loader takes
the field's type, size, kind and mask from the leaf's own rows and the
expansion carries only what nesting changes. Expanded names are strings,
and the recursion is guarded, since a layout that contains itself would
otherwise build ever longer names until awklog's string limit stops the
run with no constraint reported:

```prolog
contains(L, Sub) :- nested(L, _, _, Sub).
contains(L, Sub) :- contains(L, M), nested(M, _, _, Sub).
no_cycle :: :- contains(L, L).
flat(L, cat(N), O, L, N) :- field(L, N, O, _, _).
flat(L, cat(N, "_", M), O + P, Leaf, F) :-
    nested(L, N, O, Sub), not contains(Sub, Sub), flat(Sub, M, P, Leaf, F).
```

A check against prose stays in Ruby: state-image's comparison of its
layouts with the layout tables of [state contract](state-contract.md)
sections 2 and 3 parses Markdown, which is not Datalog's job. The loader
runs it on the model the Datalog run returns.

## 4. How generators consume a table

One awklog run per loader call checks the table and exports it:

```sh
vendor/awklog/awklog -T -W -E -F tsv profiles/100/T.dl profiles/100/rules/T.dl [U.dl rules/U.dl ...]
```

A table whose checks read table `U` names both of `U`'s files, so `U`'s
declarations type its facts and `U`'s constraints run in this run too. A
table with citations or marks also names `profiles/100/documents.dl` and
`profiles/100/rules/metadata.dl`, once per run (section 2).

* `-T` requires a declaration for every relation a fact states, so a
  misspelt fact relation is an error, not an empty relation.
* `-W` makes every warning an error. Without it a rule or constraint
  that reads an undefined predicate (a misspelt `feild/3`) draws only a
  warning and reads it as empty, so the constraint can never fire and
  the run passes with the check silently gone. `-W` also refuses a
  literal whose constant can only make it always true or always false.
`tests/tools/test_awklog.rb` keeps the misspelt-predicate case.
* `-E` writes every declared relation, sorted by value, as count-headed
  tsv blocks (name and arity with the row count, then the column names,
  then the rows). A run that fails any declaration or constraint writes no
  export at all, so a loader never sees partly checked data.
* The rows of each relation come out sorted as `-s` sorts them, on every
  awk, so the export is a pure function of the files.

`tools/lib/lm/datalog.rb` (one small module) runs the vendored wrapper
by its path in the tree, resolved from the module's own location, never
from an `AWKLOG` variable or a `PATH` lookup, so the file it runs is the
one whose digest `tests/tools/test_awklog.rb` checks. The Makefile sets
`override AWKLOG := $(CURDIR)/vendor/awklog/awklog` for its own uses, so
neither the environment nor `MAKEFLAGS=-e` can replace it, and passes
only `AWK` to the tools. The module runs the wrapper with
`Open3.capture3` and an environment it sets itself: `AWK` from the
build, `AWKLOG_AWK` the vendored `awklog.awk`, and `AWKLOG_LIBEXEC`,
`AWKLOG_STDERR` and `AWKLOG_DUMP` (a test switch of the engine's that
turns the export into a dump) removed, so the ambient environment cannot
substitute an unpinned engine or change its output. A loader names its
facts files apart from its rules files, and the relations its facts may
state, and the module refuses a facts file with a line that is not
blank, a comment or one ground fact of those relations: a rule, or a row
of a derived relation, there could add rows to a relation the rules
negate (`section_body`, `top`) and switch a constraint off unseen. It raises `LM::Datalog::Error` with awklog's standard error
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

Ad-hoc questions use the same files without `-W`, which would refuse every
derived relation the query leaves unread: `vendor/awklog/awklog -s -q 'flat(L, N, O, Leaf, F)?'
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
  fact: `state-image.dl:129:1: error: field(cpu, q, 72, u32, 0): 0 is
  outside 1..16777215 (column count)`. Every such fact is reported before the
  run stops.
* A violated constraint is reported once per violating row, at its label's
  line, with the row's variables:
  `rules/state-image.dl:161:1: error: constraint no_overlap violated:
  L=cpu, A=bits, OA=68, BA=4, B=q, OB=70`. Every constraint runs and every
  violation is listed, once the declarations of the derived relations
  hold: a derived row that breaks one stops the run at its stratum, before
  the constraints, and that declaration's report stands alone.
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
generated headers. The vendored files are pinned (section 5); the awk
that runs them (`AWK`), the `PATH` that resolves it and the `/bin/sh`
that runs the wrapper are trusted toolchain inputs, like `CC` and
`RUBY`: the build names them and does not verify them, and a faulty awk
is one more way to the engine bugs below. An engine bug can do two
things, and each has a guard:

1. **Accept a bad table** (a constraint that should fire does not). Every
   negative test of the Ruby checks a conversion replaces is kept as a
   tool test that feeds a broken copy of the facts and asserts the
   violation's label (for state-image, `test_state_layout.rb`'s overlap,
   gap and odd device block cases; its contract-table cases stay with the
   Ruby check of section 3; for devices, `test_device_rules.rb`), plus a
   case per new constraint. Section 8
   lists the violations a scratch conversion's constraints draw on
   hand-broken copies.
2. **Return wrong rows.** At conversion the loader's model and the
   complete metadata are compared with the JSON loader's (section 9),
   and the generated headers must stay byte-identical. After conversion
   `check-generated` keeps unchanged inputs producing unchanged headers,
   so an engine change that alters the rows of an unchanged table fails.

The tool tests also run each converted table under `-D naive` and `-I`,
awklog's reference evaluator and unindexed joins, and require the same
export; that costs about 0.7 s for state-image under BWK awk. awklog's own suite checks the two
evaluators against each other under four awks.

**Residual.** Neither guard establishes that new rows are right. Once
`make generate` rewrites a header for an edited table, `check-generated`
shows only that the header is reproducible from the facts, not that the
engine read them correctly, and the header and every Ruby consumer of the
model (the sample builder included) see the same rows, so they agree
with each other whatever the engine did. The engine-mode comparison
shares the parser, the store, the declaration checks and the export
between its runs, so it covers the join and fixpoint code only. An engine
error that touches a value no test fixes, such as a mask no negative case
or vector states, can therefore reach a header unnoticed.

What closes that residual is checks whose expected values come from the
sources or another program, not from the facts through awklog. These
stay after conversion:

* the reference lockstep (`check-micro-lockstep`, gate G1p): the PROM's
  run on T0 against usim running the original microcode, which diverges
  when a `cadr` field or code table T0 decodes by is wrong; it needs
  `LM_REF` and is not part of `check`;
* the Ruby checks against other files, which read the model awklog
  returns but compare it with text awklog never sees: state-image's
  layouts against the [state contract](state-contract.md) tables;
  devices' register addresses against `io.json`'s placement and, until
  `cadr` converts, against `cadr.json`'s ranges; the usim commit against
  `reference/usim.pin`; deviations against `TODO.md` and oracle-only
  entries against `docs/compatibility.md`; and `tools/ucode-census`,
  which recomputes the census marks from the microload fixtures;
* the C unit tests that state expected values of their own and run
  the code compiled against the headers;
* the negative cases of the first guard above, whose expected
  violations are written by hand.

A table edit that changes a header is reviewed as a header change, with
those checks run, not accepted because `check-generated` passes.

awklog's licence is BSD-2-Clause by the project's author; the vendored
files keep their notice (`vendor/awklog/LICENSE`).

## 8. Performance

Measured on macOS (Apple silicon) with the committed
`profiles/100/state-image.dl` and `rules/state-image.dl` (204 facts, 22
declarations, 18 rules, 17 constraints; 477 derived rows, the 81
expanded fields among them), wall time, median of five runs:

| Run | BWK awk 20200816 | mawk 1.3.4 | gawk |
|---|---|---|---|
| check and `-T -W -E -F tsv` export | 0.21 s | 0.12 s | 0.17 s |
| the export under `-D naive` | 0.22 s | 0.12 s | 0.17 s |
| the export under `-I` | 0.45 s | 0.28 s | 0.32 s |
| check and export, the facts repeated 25 times (5,076 facts, 11,925 derived) | 4.3 s | 2.4 s | 2.9 s |

`LM::StateLayout.load`, Ruby start-up and the BWK awk run included,
takes 0.29 s; Ruby alone starts in 0.08 s. The export is byte-identical
under the three awks, `-D naive` and `-I`, which
`tests/tools/test_state_layout.rb` checks with every awk on `PATH`. The
single table uses 2,139 of awklog's default 2,097,152 cells and 5,267
steps; the 25-fold copy (every layout, tag, table and ordinal renamed
per copy, the ordinal intervals widened) uses 51,315 cells and 186,666
steps, so the default limits hold with a wide margin. Each constraint
has a hand-broken copy of the facts in `tests/tools/test_state_layout.rb`
that draws its label.

The device table (`devices.dl` with `documents.dl`, 1,010 facts;
`rules/metadata.dl` and `rules/devices.dl`, 52 declarations, 25 rules,
55 constraints) and the two-table run state-image's loader makes, wall
time, median of five runs:

| Run | BWK awk 20200816 | mawk 1.3.4 | gawk |
|---|---|---|---|
| devices: check and export | 0.65 s | 0.33 s | 0.46 s |
| state-image with devices: check and export | 0.84 s | 0.44 s | 0.61 s |
| the two-table export under `-D naive` | 2.5 s | | |
| the two-table export under `-I` | 1.2 s | | |

`LM::Devices.load` takes 0.73 s and `LM::StateLayout.load` 0.92 s, Ruby
start-up included, far inside the 5 s budget, so no loader caches its
export. If a table takes more than about 5 s, its loader caches the
export under `$(BUILD)` keyed by the digests of its input files, and
nothing else changes. The device table's 61 negative cases take 7 s of
wall time run in parallel (58 s of CPU).

## 9. Conversion and pilot order

Each table converts in its own change:

1. A converter (a one-off Ruby script, kept only in the commit that uses
   it) writes `T.dl` from `T.json`; the rules file is written by hand from
   the loader's checks and the table's prose rules.
2. A transitional test loads the model both ways and requires them equal
   (`==` on the `Data` values), and the generated headers are byte-identical.
   The model holds only what the generators read; the loader also returns
the exported metadata relations, which the Ruby checks section 2 keeps
read. The test compares the complete metadata: it maps every JSON entry's citations
   and marks to the rows section 2 gives them, independently of the
   converter, and requires that set equal to the export's citation and
   mark relations, so a dropped `safety`, `census`, `confirm` or byte
   citation fails. Every Ruby metadata check the JSON tests make is
   matched to its home in section 2's table, and each Datalog home has a
   negative case.
3. Only once the transitional test and those negative cases pass are the
   JSON file, its Ruby checks and the transitional test deleted, in the
   same change; the negative tests move to the facts form (section 7) and
   the checks section 2 leaves in Ruby read the exported metadata. Every
   other reader of the JSON file moves to the loader in the same change;
   for `cadr` those are `tools/ucode-census`, `tools/lib/lm/micro_census.rb`,
   `tools/lib/lm/microload.rb` and `tools/uasm`.
   The three pilot tables have no extractor; for a later, extracted table
   the extractor writes `T.dl`.

The order:

1. **`state-image`.** Small, no citations, the clearest set of layout
   checks (coverage, overlap, kinds, masks), one generator
   (`gen-state-layout`) and two Ruby consumers. It tests the wiring: the
   reader, the Makefile rules and the error path. It decides nothing
   about the move, since a table this small cannot show the cost of
   metadata at scale.
2. **`devices`.** The device registers and the device record's fields:
   citations and marks at scale (67 marked entries), masks, the `devs`
   fields state-image reads, so it also proves a two-table run. This is
   the decision point (section 10): the move goes on only if this
   conversion removes more mechanism than it adds.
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
| Datalog: the pilots, in order (`cadr` only past the decision point) | `state-image`, `devices`, `cadr` |
| Datalog after the pilots, if `devices` passes the decision point, each on its own merit | `word`, `disk`, `layout`, `fef`, `objects`, `transport`, `isa` |
| JSON: reference data | `io`, `misc`, `ucode` |

A conversion is weighed by the whole mechanism it adds against the whole
mechanism it removes (CLAUDE.md, "Weigh mechanism against what it
buys"), not by Ruby lines against rules. It adds the declarations; the
normalised relations (one per optional key and per kind, section 2);
the loader's column lists and the export parsing; the metadata joins
and their constraints; the cross-table ownership a two-table run brings
(which rules file declares a shared relation, which runs name both
tables); and a cache under `$(BUILD)` if the run exceeds its budget
(section 8). It removes the Ruby checks and their helpers, the JSON
loader's validation and the lookups the checks build. A maintainer's
model is the measure: concepts, files and obligations before and after,
stated in the conversion's commit message.

The decision point is the `devices` conversion. `state-image` tests the
wiring and settles nothing. `devices` carries the metadata that makes
most of the cost, so the move to `cadr` and the later tables proceeds
only if the `devices` change removes more mechanism than it adds by
that comparison. If it does not, `devices` stays JSON, the move stops
there, this document records the stop, and the owner decides whether
`state-image` keeps its conversion. Each later table is weighed the same
way on its own; `transport` and `isa` first need the question whether
their kept consumers outlive the macro-level code (`TODO.md`).

**The devices pilot.** Before and after, across the whole system
(code lines are non-blank, non-comment lines):

| | JSON form | Datalog form |
|---|---|---|
| data | `devices.json`, 4,254 lines, nested lists with optional keys | `devices.dl` (963 facts) and `documents.dl` (47 facts), one fact per line |
| checks of the table itself | 15 of 22 Ruby tests, 219 code lines with the other 7 and the helpers | 55 labelled constraints and 52 declarations: `rules/metadata.dl` 104 lines (shared by every cited table), `rules/devices.dl` 70 lines |
| checks against other files | 7 of the same Ruby tests | 7 Ruby tests, 78 code lines, on the loaded model (io.json, cadr.json, the usim pin, `TODO.md`, compatibility) |
| loading | none for the tests (they read the JSON); 20 lines in `LM::StateLayout` | `LM::Devices`, 90 lines (four `Data` types, the column lists); `LM::StateLayout` reads the record from the same run; `LM::Datalog`'s id-to-fact check, 10 lines |
| negative cases | none | 61 tests, about 190 code lines |
| run time | Ruby only | 0.65 s per load of the table (BWK awk), state-image's load 0.29 s to 0.92 s |

What it adds to a maintainer's model: fact ids with a prefix per list,
the `fact` feed and the loader's check of it, the convention that only
an id-bearing relation's first column is named `id`, the split between
shared and table rules, the two-table run's file lists, and for each new
column three places to name it (the facts, the declaration and, when a
loader reads it, its column list) plus a negative case per new
constraint. What it removes: the JSON's optional keys and nesting, the
hand-written traversals (`entries`, `registers_of`, the octal parsing)
and the Ruby odd-block check. What it gains that is not mechanism:
every violation is reported, labelled, with its row, rather than the
first failed assertion; eleven checks are stricter than the Ruby ones
(trimmed texts, a register range that ends before it starts, dense
field order, flag bits, bounds and reserved marks that name no field,
the tag's letters byte by byte); and the metadata rules are stated once
for every table that converts later.

awklog needed three workarounds, none a defect: a `lone per` that names
every column is refused (a relation never holds a row twice), so
`devs_reserved` has no multiplicity; there are no regular expressions,
so the tag and digest checks go byte by byte through `byte_position`,
and the bound rule's wording through `index(lower(R), ...)`; and the
reference evaluator (`-D naive`) is three times slower than the default
on the two-table run, which the equivalence test pays.

By section 10's measure the devices conversion does not remove more
mechanism than it adds: the 141 code lines of Ruby checks it deletes
become 174 lines of Datalog, and the loader, the id
conventions and the negative cases come on top. Its gains are in the
quality of checking, and the shared metadata rules pay back only for
tables that convert later. Recommendation: stop the move here and
convert neither `cadr` nor the later tables. The rule above sends
`devices` back to JSON; the recommendation is instead that `devices` and
`state-image` keep their conversion, since its checks are stricter and
each further table, not these two, is where the cost recurs. The owner
decides, and this section then states the decision.

## 11. Limits

* Integers are exact within +-(2^53 - 1); wider values are split or
  written as strings (section 2).
* No compound terms: a record with nested structure is several relations
  joined by id.
* A string is one line; prose with line breaks uses `\n`.
* awklog's defaults bound a run at 2,097,152 cells, enough for every
  table by the measurements above; the loader passes no `-L` or `-S`.
