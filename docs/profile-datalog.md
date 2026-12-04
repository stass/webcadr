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

[Strata](ruby-datalog.md) is the design of an in-process Ruby engine,
with a language of its own, that replaces awklog if its experiment passes.

## 1. Files and roles

A converted table `T` is two files in `profiles/100/`:

| File | Holds | Written by |
|---|---|---|
| `T.dl` | facts only, with their citations and marks, in the layout of section 2 | by hand for a hand-maintained table (`state-image`, `devices`, `cadr`); by the extractor (`profiles/100/extract`) for an extracted one |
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

**Facts in the order the JSON lists entries** (awklog ignores the
order; reviewers read it); nothing depends on the order of facts. Where list order carries meaning, it is a column of its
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
converter against.

**The layout.** Every facts file, extracted or hand-written, has the
layout `LM::Profile::Facts` writes, in awklog's syntax for facts
(`vendor/awklog/README`: named arguments, blocks, adjacent strings):

```prolog
fef_code(id: fef_header_words_entries0, section: fef_header_words, ordinal: 0,
    name: "%FEFHI-IPC", code: 0, value: 0o0) {
  cite_line(file: "sys/cold/qcom.lisp", line: 761).
}
```

* Each fact names its arguments, in its declaration's column order.
* A fact whose relation's first column is `id` is an entity. The facts
  directly after it whose first value is that id, and that are no
  entity themselves (its citations, its marks, its other rows by id),
  stand in a block under it, each indented two columns and without
  the id, which the block gives. A block only regroups adjacent facts,
  so the file states the same rows in the same order as it would with
  one fact per line; facts of one id that are not adjacent stay
  outside the block.
* A fact keeps to 80 columns where it can. One that does not fit
  fills its arguments into lines indented four columns more than the
  fact; a string too long for a line of its own is cut after a space
  into adjacent literals, which awklog joins, each on a line indented
  two columns more, and the next argument starts a line of its own. A
  word is never cut, so a value with no space within reach (a long id)
  runs past the width.
* A comment is a line of its own; `%` comments may head a group of
  facts and carry no data.

A hand-written table is maintained in the same layout, with each
value as its author wrote it (an address in octal, say).
`LM::Datalog::FactsText` (`tools/lib/lm/datalog/facts_text.rb`) reads
every facts file back: `LM::Datalog.load` refuses a facts file that
holds anything but facts of its stated relations, and the rule tests
edit a table through `FactText.flatten` (`tests/tools/fact_text.rb`),
the same facts one per line, positional, with every comment in place.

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

* An integer is written in the base its column declares, so the base is
  a function of the column, never of the value or of how a source spelt
  it. A column of bit patterns is octal: an address (`0o766042`), a mask
  (`0o37777777777`), a byte specifier (PPSS, `0o3602`), a map or word
  value, and a release list's constants where these are most of the list
  (word's `named_value`, whose bits, masks and shifts the release writes
  in octal too). Every other integer column is decimal, a column whose
  values are of both kinds included unless bit patterns are most of
  them (layout's `layout_value`, a probe stride and the all-ones no-entry
  index; `layout_region_bit`, whose region codes outnumber its byte
  specifiers): counts, sizes,
  bit positions and widths, ordinals, indexes, codes (a map field's
  value, such as an access code) and line numbers. An
  extracted table's schema states each column's base (`Integer` decimal,
  `LM::Datalog::Octal` octal; "The writer" below), so the writer applies
  it; a hand-written table (devices, state-image) follows the same rule
  by hand. awklog reads every base as the same integer and writes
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
over `document`. An extracted table cites release files by line instead
(`cite_line`, "Extracted tables" below).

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
| `"conflicts_with"` | `conflicts_with(Id, Other)` per conflicting fact, `Other` typed by `fact`; each element of an extracted table's list names a source or a part of the fact ("Extracted tables" below) |
| `"statement"`, `"doc"`, `"note"` prose | `statement(Id, "text")`, `note(Id, "text")` |

A mark is never inferred from the absence of another. Every metadata rule
the JSON tables enforce (`tests/tools/test_profile_cadr.rb`,
profiles/100/README.md) has one home after conversion:

| Rule | Home |
|---|---|
| every id-bearing fact cites at least one source | constraint `cited`: `:- fact(Id, _), not evidenced(Id).`, `evidenced` holding of a fact with a `cites` or `cite_line` row and, recursively, of a derived fact (`status` `derived`) that derives from an evidenced fact, so a derived fact rests on its sources and a derivation that only loops has none; a table whose unverified facts may have no source adds an `evidenced` rule over its own facts |
| a citation names a known document, in its declared form, `First <= Last`, lines from 1 and bytes from 0 | domain-typed `Doc` column, `cites_form`, intervals, and `range_order :: :- cites(Id, _, _, A, B), A > B.` |
| a citation by line names a release file with its digest, lines from 1 | `cite_line`'s `File` typed by `cited_file`, `cited_file` `lone per file`, `Line` declared `1..10000000` |
| every document but usim names a release file under `sys/` and a 64-digit hex digest, and so does every file an extracted table cites | `release_file` and `commit` each `lone per doc`; `two_sources :: :- release_file(D, _, _), commit(D, _).` and `no_source :: :- document(D, _), not release_file(D, _, _), not commit(D, _).`; over `digested(F, S)`, which unites `release_file` and `cited_file`: `release_path :: :- digested(F, _), substr(F, 1, 4) != "sys/".`, and `digest_length` (64) and `digest_hex`, every byte, through a `byte_position` relation of 1 to 64, in a closed `hex_digit` vocabulary |
| an extracted table comes from the release the documents cite | the `archive` row its facts state, under `archive`'s `one` |
| usim's commit is `reference/usim.pin`'s | Ruby, on the exported metadata: the pin is a file outside the profile |
| names are unique within each list | `lone per` on the list's key (`lone per (device, name)`) |
| a status is one of the table's statuses | `status`'s domain-typed column |
| cadr and devices have no derived facts | `no_derived :: :- status(Id, derived), hand_fact(Id).` in `rules/metadata.dl`, over `hand_fact(Id)`, the facts of the hand-maintained tables, which each such table's rules file feeds (`hand_fact(I) :- devices_fact(I, _).`, and the same from `cadr_fact`) |
| every fact with a status has a confirm | `confirm_needed :: :- status(Id, _), not confirm(Id, _).` |
| an unverified or oracle-only fact has a default | hand-written tables only, since an extracted table guesses no value: `default_needed :: :- status(Id, _), hand_fact(Id), not default(Id, _).` |
| every unproven fact names the basis of its default | devices only, in `rules/devices.dl`: `basis_needed :: :- status(Id, _), devices_fact(Id, _), not default_basis(Id, _).`; cadr has oracle-only entries without a basis |
| a disputed fact (a discrepancy or a basis) has a basis in the closed set | `disputed_basis :: :- discrepancy(Id, _), not default_basis(Id, _).`; the set is `default_basis`'s domain |
| a derived fact has a rule and at least one source fact, each of which exists | `derived_rule :: :- status(Id, derived), not rule(Id, _).`, `derived_sources` the same for `derived_from`, and `derived_from`'s second column typed by `fact` |
| a settled fact (no status) carries no confirm, default, basis, discrepancy or safety | `settled_default :: :- default(Id, _), not status(Id, _).` and one per relation (`settled_basis`, ...); `settled_confirm` over `hand_fact`, since an extracted table's settled fact may name the experiment that checks it |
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
| every required text (confirm, default, rule, safety, census, discrepancy, a named source's name, and a table's own, such as a device record field's rule) is not blank | `text(Owner, T)` unites them, a table's rules file adding its own; `blank :: :- text(Id, T), length(T) = 0.` and `blank_start :: :- text(Id, T), E = substr(T, 1, 1), blank_byte(E).` with `blank_end` for the last byte, `blank_byte` the closed set `" "`, `"\t"`, `"\n"`, `"\r"`; so a text is non-empty and trimmed, which is stricter than Ruby's `strip.empty?` and implies it |

A JSON key that has no row in this mapping makes the converter fail, so no
metadata is dropped in silence.

### Extracted tables

The tables `profiles/100/extract` writes (`word`, `disk`, `layout`,
`fef`, `objects`, `transport`, `isa`) share three things beyond the
pilots': one writer, citations by line, and named sources. Each is
settled here once, so a table's conversion adds only its own relations,
rules and loader.

**The writer.** An extractor does not format facts. It builds
`LM::Profile::Facts::Fact` values (a relation and its values by column
name), groups them in `Section`s (facts under an optional one-line
comment), and passes them to `LM::Profile::Facts.write`
(`tools/lib/lm/profile/facts.rb`) with the table's schema, the archive
and the digest of every release file it read. The schema has the shape
of the `columns` a loader passes `LM::Datalog.load`: `Facts::METADATA`
(the shared relations below and the marks, `LM::Datalog::MARKS`) merged
with the table's own. The extractor and the loader use the same
constant, so a column is named in the declaration and in that one Ruby
list. The writer:

* writes a fixed header comment naming `profiles/100/extract`, the
  file's writer (a stage-A converter, section 9, writes the extractor's
  bytes, so it writes the same header), `archive(Name, Sha256)`, one
  `cited_file(File, Sha256)` per release file a `cite_line` names, sorted
  by path, then the sections in the order given, in the layout above,
  each fact's arguments named in the schema's column order. The text is a function of
  the arguments alone; the extractor's walk of the release fixes the
  order, as it fixes the JSON's.
* refuses a relation the schema lacks, a missing or extra column, and a
  value whose Ruby type is not its column's.
* writes an `Integer` in its column's base ("Values" above): decimal in
  a column of type `Integer`, `0o...` in one of type `LM::Datalog::Octal`
  (which the loader reads as an `Integer`), and refuses either outside
  +-(2^53 - 1); a wider value is the table's to split or carry as a
  string.
* writes a `String` quoted, with `\`, `"`, newline, tab and carriage
  return escaped, so a literal stays on one line, and refuses any other
  control byte, DEL and any byte outside ASCII: awklog refuses the
  first two, `check-ascii` the third.
* writes a `Symbol` bare and refuses one that is not a lowercase letter
  followed by lowercase letters, digits and underscores, or that is
  `not`, awklog's one keyword. `Facts.id(prefix, name, ...)` builds an id
  from release names: each part lower-cased, each run of other bytes made
  one `_`, the parts joined by `_` (`Facts.id(:word, "%%Q-POINTER")` is
  `word_q_pointer`). Two names that differ only in punctuation give one
  id, which `lone per id` refuses; the table's conversion then names
  them apart.

Only the writer writes the syntax (`format_lines`, `format_fact` and
`format_value` the facts, `header` and `section_lines` the comments), so
a change to the layout is a change there and in no extractor. An
extractor writes one record's facts together (its row, its citations,
its marks), so each record is one block.

**Citations by line.** An extracted table cites release files, not
documents. README.md's `citation`, `{file, line, sha256}`, is
`cite_line(Fact, File, Line)`, `Line` from 1 and `File` typed by
`cited_file(File, Sha256)`, `lone per file`, so a digest is stated once
per file rather than per citation. `Facts.cite(id, citation)` makes the
fact from the hash `LM::Profile::SourceFile#cite` returns, and the
writer adds the `cited_file` rows. `cited_file` joins `release_file` in
`digested(File, Sha256)`, over which `release_path`, `digest_length`
and `digest_hex` run, so a cited file lies under `sys/` and has a
64-digit hex digest like a document's. The `archive` row meets
documents.dl's under `archive`'s `one`, so a table extracted from
another release fails, and two tables of one run that give one file two
digests fail `lone per file`; `digested` is `lone per file` too, so a
file cited by line has the digest documents.dl gives it. `cited`
accepts either form of citation.

A record with a second citation for one of its keys (layout's
`initial_citation`, disk's `word_citation`, objects' `words_citation`)
is two facts: each citation cites one fact, so a reader knows which
value it supports. The second
citation and the keys it cites become a fact of their own, by the rows
below.

**Named sources.** Most keys of an extracted table that name something
name a symbol, list, routine or table of the release, with its
citation: a `derived_from` element (`{"name": "PAGE-SIZE", citation}`),
a section's header (`{"list": "AREA-LIST", citation, "entries": ...}`),
a sub-object (layout's `"hash": {"block": "COMPUTE-PAGE-HASH",
citation}`), a conflict. Each is one fact of the shared relation
`source(Id, Kind, "NAME")`, cited by `cite_line`. `Kind` is the JSON key
the name is under, in rules/metadata.dl's closed `source_kind`: `name`
(a symbol a form defines or uses), `list` (a list a DEFCONST quotes),
`block` (a microcode routine by its first label), `dispatch` (a
microcode dispatch table), `label` (a microcode label), `variable` (a
variable of a release function) and `form` (a top-level form by its
head); a table whose sources need another kind adds it there. An
element that carries two of these keys (fef's `name` with the `label`
it is used at) takes the first in that order as its kind, and the other
is an annotation of the source (below). The name
is a required text. rules/metadata.dl feeds `source` into `fact` itself,
so `cited`, `derived_from` and `conflicts_with` cover sources unchanged,
and a table relation that names one types that column by `source`.

A source is identified by where it is named, not by its name: a name
cited at one line and used by three derived facts is three `source`
rows. An id therefore never depends on a release name, and the writer
needs no table of names. Ids extend the id of the fact `F` that holds
the key:

| Where the source is named | Id |
|---|---|
| element `k` of `F`'s `derived_from` (from 0) | `F_from<k>` |
| element `k` of `F`'s `conflicts_with` | `F_conflict<k>` |
| key `J` of `F` (a sub-object, a second citation) | `F_J` |
| element `k` of a list under key `J` of `F` | `F_J<k>` |
| the header of a section `S` | the section's id, `<table>_<S>` |

Every key of a cited record maps to facts by one of these rows; a
converter or extractor that meets a key no row covers fails:

| JSON | Facts |
|---|---|
| a `derived_from` element `{K: "NAME", citation}`, `K` in `source_kind` | `source(F_from<k>, K, "NAME")`, its `cite_line`, and `derived_from(F, F_from<k>)` |
| further keys of such an element (fef's `role`, `syntaxes`, and `label` beside `name`; isa's `tested`, `mask` and `added`) | relations of the table keyed by the source, first column `source` typed by `source`: `fef_source_role(Source, "text")` |
| a `derived_from` element that is a string (transport's `"access_kinds"`, `"Q-DATA-TYPE"`; layout's map reload's `"dispatch"`) | `derived_from(F, Id)`, `Id` the fact of this table the string names: a key of `F` that holds a sub-object (the reload's cited parts `dispatch`, `verify`, `word`, `map_bits`, `entry_bits`), whose fact is `F_J`; an entry's id; or a section's facts: its header source when the header is cited, else one row per fact the section's rows introduce (transport's `"map_bits"` and `"dispatches"`, lists; `"handlers"`, an object with `trap_restart` and `entries`; `"access_kinds"`, whose header `form` is uncited data); a string that names none fails |
| a `derived_from` element that cites a value, not a name (disk's `{"halfword": 0, citation}`, isa's `{"opcode": 13, citation}`) | a row of a table relation with id `F_from<k>`, its `cite_line`, and `derived_from(F, F_from<k>)` |
| a section header `{K: "NAME", citation, ...}` | `source(S, K, "NAME")` and its `cite_line`; the section's marks (`status`, `confirm`) are on `S`; its other scalar keys (`assignment`, `bits`, `default`) are table relations keyed by `S`; each entry names `S` in a column typed by `source` |
| a section without a header that carries marks (layout's `address_space`, `address_windows`) | a fact: a row of a table relation with id `<table>_<S>`, with its marks and its uncited values. It has no citation of its own, so its evidence is its sources': a derived section's by `derived_from`; a section whose mark covers its entries alike (`address_windows`' `confirm`, E4 for every window) by its entries', through an `evidenced` rule in the table's rules file. A mark that concerns one entry is that entry's (the map reload's `confirm`, not `map_loads`') |
| a section without a header that carries only uncited values (layout's `constants` and its `form`) | a one-row table relation without an id: nothing cites or marks it, so it is no fact. A section that carries neither (`map_loads`, `state_registers`) has no row |
| a sub-object `{K: "NAME", citation}` under key `J` of `F` (layout's `hash`, `dispatch`, `verify`) | `source(F_J, K, "NAME")`, its `cite_line`, and a table relation that joins `F` to `F_J` |
| a cited sub-object under key `J` of `F` that carries values (layout's `microcode`, `{name, position, size, citation}`; `internal`, `{name, value, citation}`; `probe_stride`, `{value, citation}`) | a row of a table relation with id `F_J`, its name a column, and its `cite_line`; a table relation joins `F` to it, or, when `F` is a section that is no fact (objects' `region_lists`), names `J` and the part alone (`objects_region_part(Key, Part)`). A `null` sub-object is a missing row |
| a second citation of `F` (`initial_citation` with `initial_form`) | the cited key is the fact `F_J` (`J` the key without `_citation`, here `F_initial`): `source(F_initial, name, "NAME")` when it names a release name, else a table row, with the second citation; the value it supports (`initial`) stays a column of `F` |
| a `conflicts_with` element `{name, line}` (fef: the line where the table cites that name, in `F`'s own file or another: an ADL dispatch table in the call microcode conflicts with its field in the constants file) | `source(F_conflict<k>, name, "NAME")`, `cite_line` at that line of the one file in which the table cites `NAME` at that line (more or fewer fails), and `conflicts_with(F, F_conflict<k>)`; further keys of the element (fef's `options`, the other walker's) are relations keyed by the source |
| a `conflicts_with` element `{K: "NAME", citation}` or `{K: "NAME", citation, value}`, `K` in `source_kind`: a cited name, with the value it gives when the table holds the source nowhere else (isa's `M-INST-DEST` of `destination_field`; layout's builder origin of an area) | `source(F_conflict<k>, K, "NAME")`, its `cite_line` and `conflicts_with(F, F_conflict<k>)`; the value is a relation of the table keyed by the source (`layout_source_value(Source, Value)`) |
| a `conflicts_with` element that is a string naming a key of `F` that holds a cited sub-object (layout's page value `"microcode"`, window `"internal"`, page hash table `"probe_stride"`) | `conflicts_with(F, F_J)`: the sub-object is already the fact `F_J`, so a conflict with it is not written twice |
| a list under key `J` of `F` whose elements are cited sub-objects (fef's `dispatched_at`, `{label, citation}`; objects' `sites`) | each element by the two sub-object rows above, with id `F_J<k>` |
| a derived record that names no `derived_from` (isa's `register_7` and `long_branch`, layout's map reload) | `derived_from(F, P)` for each cited part `P` joined to `F`: the derivation compares its parts |
| a list of bare citations under key `citations` of `F` (isa's `register_7.microcode.citations`, where `F` is the sub-object's fact) | one `cite_line` row on `F` per citation: each supports the whole record |
| a list of bare citations under another key `J` of `F` (isa's `instruction_length` of `long_branch`), or one bare citation (objects' `builder` of `symbol`) | they cite the value of `J`: a fact `F_J`, a row of a table relation, with one `cite_line` per citation; `F` names it in a table relation |
| a list of uncited strings or integers under key `J` (transport's `tested_by`) | a relation of the table, `T_J(F, Value)`, with an ordinal column when the order carries meaning (section 2) |
| a JSON key that is itself a release name (transport's `D-TRANSPORT`, isa's `M-INST-ADR`) | a table relation with the name as a string column and the key's value beside it: a release name is never a symbol or a column name |
| an uncited sub-object under key `J` of `F` that carries marks (transport's handler `otherwise` and action `map_bit_set`, each with `status` and `confirm`) | a fact `F_J`, a row of a table relation with its values, with its own marks |
| an uncited, unmarked sub-object under key `J` of `F` (isa's `registers`, `{from, to}`; `index`, `{of, minus}`) | data of `F`, not a fact: its scalar keys are columns of a table relation keyed by `F` and named after `J`, or of `F`'s own relation when every record has it (isa's `registers` are the `registers_from` and `registers_to` columns of `isa_address_mode`); its nested keys map by these rows |
| any other scalar key of a record: data, not a name the release cites (layout's `literal`, `memory`, `window`) | a column of the record's table relation, or a relation of its own when only some records carry it ("Relations mirror the JSON sections" above). A list or object key that no row above covers fails |

Table relations live in the table's own rules file; only `source`,
`cited_file`, `cite_line` and `conflicts_with` are shared. A relation
that introduces facts, its first column `id` (layout's microcode rows),
feeds `T_fact`; an annotation of a fact that exists, its first column
named after what it annotates (`fef_source_role(source: source, ...)`),
does not, since its id is already a fact of `source` and a second row
of `fact` would fail `lone per name`.

The extracted tables keep README.md's marks: a derived fact has a rule,
its `derived_from` and a `confirm`, and no citation of its own, so
`cited` accepts a derived fact whose sources are evidenced; an
unverified fact names its experiment and has no default, since no value
is guessed, and may cite nothing, being a value no source settles (28
in transport, one in isa), so such a table's rules add
`evidenced(I) :- status(I, unverified), transport_fact(I, _).`; a settled fact may carry a `confirm` (objects' `strings`).
So `default_needed` and `settled_confirm` hold of the hand-written
tables' facts only, `hand_fact`, which their rules files feed.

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
writes `T.dl` through `LM::Profile::Facts` (section 2), whose text is a
function of the facts it is given, in the order the extractor walks the
release.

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
  devices' register addresses against `io.json`'s placement and
  `cadr.dl`'s address ranges; the usim commit against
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
   for `cadr` those are `tools/gen-cadr-tables`, `tools/ucode-census`,
   `tools/lib/lm/micro_census.rb`, `tools/lib/lm/microload.rb`,
   `tools/uasm` with `tools/lib/lm/uasm/instruction_set.rb`, and the tests
   that read `cadr.json` (`test_profile_devices`, `test_profile_ucode`,
   `test_gen_cadr_tables`, `test_micro_census`, `test_uasm`).
   The three pilot tables have no extractor; an extracted table adds the
   extractor's step below.

The order:

1. **`state-image`.** Small, no citations, the clearest set of layout
   checks (coverage, overlap, kinds, masks), one generator
   (`gen-state-layout`) and two Ruby consumers. It tests the wiring: the
   reader, the Makefile rules and the error path. It decides nothing
   about the move, since a table this small cannot show the cost of
   metadata at scale.
2. **`devices`.** The device registers and the device record's fields:
   citations and marks at scale (67 marked entries), masks, the `devs`
   fields state-image reads, so it also proves a two-table run. It was
   the decision point (section 10), which the owner settled for going on.
3. **`cadr`.** Microinstruction fields, bit ranges, functional sources
   and destinations, the ALU table: the bit-field width and OR checks,
   code coverage, and three generator outputs (`cadr_table.h`,
   `alu_table.h`, the ALU vectors).

The extracted tables follow, in the order `word`, `disk`, `layout`,
`fef`, `objects`, `transport`, `isa`: the small tables first, so the
writer and the named-source mapping (section 2, "Extracted tables") meet
real data before `layout`, the first large one; `transport` once its kept
consumer is settled (section 10). `cadr` is
hand-maintained and takes the pilots' steps above, after `isa` or
wherever its turn comes; nothing in the extracted tables waits for it.
Its many readers split it like a large table: stage A writes `cadr.dl`
with `tools/convert-cadr-dl`, `rules/cadr.dl`, the loader and the
transitional test while `cadr.json` stays authoritative; stage B moves
the readers and deletes the JSON, its checks, the converter and the
transitional test together.

An extracted table `T` converts by these steps:

1. **Facts, rules and loader.** A converter writes `T.dl` from `T.json`
   through `LM::Profile::Facts`, the writer the extractor will use, by
   section 2's mapping; it fails on a key no row covers.
   `rules/T.dl` declares the table's relations, feeds `T_fact` and states
   the checks of `T`'s Ruby loader and tests. The loader reads `T.dl`
   with `documents.dl`, `rules/metadata.dl` and `rules/T.dl` and builds
   the model the JSON loader builds; its column lists, `Facts::METADATA`
   merged with the table's own, are the writer's schema too.
2. **Transitional test.** As for the pilots (step 2 above): the model
   both ways, the complete metadata (every citation, `derived_from`
   element, source and mark of the JSON mapped independently of the
   converter) and the generated headers compared; every Ruby check has
   its home and every Datalog home a negative case.
3. **Extractor.** The extractor writes `T.dl` through the writer instead
   of `T.json` (`profiles/100/extract`, `Facts.write` in place of
   `LM::Profile.document` and `dump`), and its output from the pinned
   archive must equal the converter's `T.dl` byte for byte, which retires
   the converter. `make check-profile-tables` (`extract --check`) holds
   the committed `T.dl` to what the extractor writes from the archive.
4. **Switch-over.** As step 3 above: `T.json`, its JSON loader, its Ruby
   checks, the transitional test and the converter are deleted together;
   every other reader moves to the loader.

A small table (`word`, `disk`) is one change of the four steps. A large
one (`layout`, and likewise `fef`, `transport`, `isa`) splits so each
part is one reviewed commit that leaves the tree working:

* **A1**: `T.dl` from the converter, `rules/T.dl`, the loader and the
  transitional test; `T.json` stays authoritative and the generators
  still read it.
* **A2**: the generators and other readers move to the loader, the
  headers byte-identical; the negative cases of the Ruby checks section
  2 moves to Datalog are written against the facts.
* **A3**: the extractor writes `T.dl` through the writer, equal to A1's
  `T.dl` (or to it with only what A3 settles changed, such as a column's
  base); the converter is retired.
* **B**: the switch-over: `T.json`, its Ruby checks, the JSON loader and
  the transitional test are deleted.

Until B, a change to the extraction regenerates both files, and the
transitional test fails if they disagree.

## 10. What stays JSON

A table converts when a generator or a test checks structure in it
(overlap, tiling, widths, coverage, cross-table references); it stays
JSON when its checks are no more than its shape, since Datalog would then
add a second format without removing a check. A table no kept code reads
after the move to the [microinstruction emulator](microcode-engine.md)
is deleted, not converted.

| Class | Tables |
|---|---|
| Datalog: the pilots | `state-image`, `devices`, `cadr` |
| Datalog after the pilots, in section 9's order | `word`, `disk`, `layout`, `fef`, `objects`, `transport`, `isa` |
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

The decision point is the `devices` conversion: `state-image` tests the
wiring and settles nothing, and `devices` carries the metadata that
makes most of the cost. Each later table is weighed the same way in its
commit message; `transport` first needs the question whether its kept
consumer outlives the macro-level code (`TODO.md`). `isa`'s consumers
are the tool code the [engine design](microcode-engine.md) A.2 keeps:
the decode tables of `lm disasm`, `lm census` and the divergence report,
and the catalog.

**The devices pilot.** Before and after, across the whole system
(code lines are non-blank, non-comment lines):

| | JSON form | Datalog form |
|---|---|---|
| data | `devices.json`, 4,254 lines, nested lists with optional keys | `devices.dl` (963 facts) and `documents.dl` (47 facts) |
| checks of the table itself | 15 of 22 Ruby tests, 219 code lines with the other 7 and the helpers | 55 labelled constraints and 52 declarations: `rules/metadata.dl` 104 lines (shared by every cited table), `rules/devices.dl` 70 lines |
| checks against other files | 7 of the same Ruby tests | 7 Ruby tests, 78 code lines, on the loaded model (io.json, the cadr table's ranges, the usim pin, `TODO.md`, compatibility) |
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
tables that convert later. The owner's decision: `devices` and
`state-image` keep their conversion, and the move goes on to `cadr` and
the extracted tables (section 9). The per-table cost is held down by
settling what every extracted table needs once (section 2, "Extracted
tables"); each conversion still states its before and after in its
commit message by the measure above.

**Each conversion, measured.** Code lines as above, counted once the
table's switch-over has landed; the shared `rules/metadata.dl` is counted
with `devices`, the first table to use it; load times are one load of the
table under BWK awk.

| Table | Ruby removed | Datalog added | Loader | Negative cases | Load |
|---|---|---|---|---|---|
| `devices` | 141 lines of checks | 174 lines: 55 constraints, 52 declarations | `LM::Devices`, 90 lines | 61 tests, about 190 lines | 0.65 s |
| `word` | `LM::Gen::WordTable` from 146 lines (reading and checking the JSON) to 77 (emitting the checked model); 12 of its 25 tests | `rules/word.dl`, 109 lines: 35 constraints, 23 declarations | `LM::Word`, 82 lines | 44 tests, 107 lines | 0.37 s |
| `layout` | `LM::Gen::AddressLayout` from 576 lines (reading and checking the JSON) to 428, `LM::Gen::ObjectsTable` from 212 to 206; 16 of `test_gen_address_layout.rb`'s 32 tests; `layout.json` (2,943 lines) becomes `layout.dl` (806 facts) | `rules/layout.dl`, 299 lines: 84 constraints, 70 declarations | `LM::Layout`, 290 lines; `LM::Profile::LayoutFacts`, 352 lines, the extractor's mapping, which fails on a key no fact holds | 115 tests, 382 lines | 0.66 s |
| `cadr` | `test_profile_cadr.rb` from 277 lines to 35 (the four checks against other files: the usim pin, `TODO.md`, two `docs/compatibility.md` tables); the generator's eight checks of the table (`LM::Gen::CadrTables` 283 to 252 lines, keeping its checks of what it emits); `LM::Uasm::InstructionSet` from 111 to 60 (keeping its checks against the microload writer's widths and of the class codes against the opcode field); `cadr.json`, 1,327 lines, becomes `cadr.dl`, 2,282 facts | `rules/cadr.dl`, 196 lines: 86 constraints, 50 declarations | `LM::Cadr`, 207 lines (14 `Data` types, deeply frozen and loaded once per profile and process), the one model the generator, the census, the assembler and `LM::Microload` read | 78 tests, 244 lines | 2.2 s |
| `objects` | `LM::Gen::ObjectsTable` from 206 lines (reading and checking the JSON) to 131 (emitting the checked model, keeping its checks against the layout table); `LM::Objects::Layout`'s checks of the table (`tools/lib/lm/objects.rb` 216 to 197 lines); 5 of `test_gen_objects_table.rb`'s 9 tests; `objects.json` (1,836 lines) becomes `objects.dl` (526 facts) | `rules/objects.dl`, 255 lines: 44 constraints, 54 declarations | `LM::ObjectsTable`, 187 lines (the record's String-keyed Hash the generator and the walker read, deeply frozen, built only through `load`); `LM::Profile::ObjectsFacts`, 187 lines, the extractor's mapping, which fails on a key no rule takes | 67 tests, 259 lines | 0.58 s |
| `isa` | `LM::DecodeTables` from 487 lines to 426 and `LM::Catalog::Decoder` from 127 to 119 (reading and checking the JSON; each keeps its recognition of the disassembler's clause forms, its dispatch sizes against the fields the C indexes them by and its checks against `misc.json`); 2 of `test_decode_tables.rb`'s 13 tests (with one added, 169 lines to 157) and 1 of `test_catalog.rb`'s 30; `isa.json` (3,589 lines) becomes `isa.dl` (1,248 facts) | `rules/isa.dl`, 418 lines: 132 constraints, 102 declarations | `LM::Isa`, 356 lines (the record's String-keyed Hash the decode tables and the catalog read, deeply frozen, built only through `load`); `LM::Profile::IsaFacts`, 411 lines, the extractor's mapping, which fails on a key no rule takes | 147 tests, 502 lines | 0.95 s |
| `fef` | `LM::Gen::FefLayout` from 255 lines to 196 (reading and checking the JSON; it keeps its checks of the table against what `src/isa/fef.c` implements and of the C it writes); `test_gen_fef_layout.rb` from 16 tests to 13 (126 lines to 104); `fef.json` (3,055 lines) becomes `fef.dl` (908 facts) | `rules/fef.dl`, 405 lines: 108 constraints, 87 declarations | `LM::Fef`, 305 lines (the record's String-keyed Hash the generators and the object walker read, deeply frozen, built only through `load`); `LM::Profile::FefFacts`, 337 lines, the extractor's mapping, which fails on a key no rule takes | 125 tests, 420 lines | 0.81 s |

**The disk table.** Measured the same way:

| | JSON form | Datalog form |
|---|---|---|
| data | `disk.json`, 850 lines, nested sections with second citations (`halfword_citation`, `word_citation`, `free_citation`) | `disk.dl`, 223 facts |
| checks of the table itself | 34 `raise` checks in `tools/gen-disk-layout`, 279 code lines with the writing | 64 labelled constraints and 57 declarations, `rules/disk.dl` 402 lines; the generator keeps 163 code lines that write the header, every C string literal through one check |
| checks the readers keep | `LM::DiskLabel::Layout` and `LM::Band::Layout` check the Hash they are given | unchanged; each of their table checks also has a home in `rules/disk.dl` |
| loading | `JSON.parse` in each reader | `LM::Disk`, 164 code lines (the constants by path, the column lists, the Hash the readers take); `LM::Profile::DiskFacts`, 197 code lines, the extractor's mapping, which fails on a key no fact holds |
| negative cases | none | 83 tests, 220 code lines |
| run time | Ruby only | 2.0 s per load with `documents.dl` (BWK awk), inside the 5 s budget |

The readers keep the JSON's shape: the loader rebuilds it without the
citations, so the readers changed only where they read the table. What
the move gains: every value cites its line by `cite_line`, checked
against the digests `documents.dl` gives the release files both name;
the check word's halfword tests are compared with its characters by
code (`character_code`); and the checks the generator made only while
writing the header run on every load, for every reader.

**The facts layout.** Named arguments, blocks and cut strings (section
2) trade lines for width. Lines of each facts file, one fact per line
against the layout, and its longest line:

| Table | Lines | Longest line |
|---|---|---|
| `cadr` | 2,370 to 4,057 | 964 to 87 |
| `devices` | 1,114 to 2,124 | 1,641 to 80 |
| `documents` | 111 to 144 | 240 to 80 |
| `state-image` | 244 to 244 | 79 to 79 |
| `word` | 402 to 745 | 137 to 80 |
| `disk` | 242 to 404 | 147 to 80 |
| `layout` | 841 to 1,552 | 680 to 80 |
| `fef` | 963 to 1,667 | 297 to 80 |
| `objects` | 551 to 943 | 465 to 80 |
| `isa` | 1,295 to 1,682 | 393 to 80 |
| all | 8,133 to 13,562 | |

One line in all the tables passes 80 columns: it holds a `cadr` id of 78
characters. A block costs a line for its `}`, and a fact with a single
citation takes three lines where it took two; in return no line needs
horizontal scrolling and every value stands next to its column's name.

## 11. Limits

* Integers are exact within +-(2^53 - 1); wider values are split or
  written as strings (section 2).
* No compound terms: a record with nested structure is several relations
  joined by id.
* A string is one line; prose with line breaks uses `\n`.
* awklog's defaults bound a run at 2,097,152 cells, enough for every
  table by the measurements above; the loader passes no `-L` or `-S`.
