# Profile tables as Datalog facts

The validation-heavy profile tables (design.md 3.1) are written as Datalog
facts and checked by Datalog declarations and constraints, in the language
of Strata, an in-process Ruby engine vendored in `vendor/strata/` (MIT;
its language reference is `vendor/strata/LANGUAGE.md`, cited below by rule
number, R1 to R61). A table's facts say what the sources say; its rules
file says what must hold of them: fields that do not overlap, widths that
sum to a word, codes that cover a range, citations that name a known
document. A Ruby loader per table checks the facts and builds a model
from the checked rows, which the generators, the tools and the tests
read. The generators emit C; the C runtime never sees a table.

A declaration or a labelled constraint states a property once, next to
the data, and a check reports every row that breaks it. Every profile
table is written this way (section 10).

## 1. Files and roles

A table `T` is two files in `profiles/100/strata/`:

| File | Holds | Written by |
|---|---|---|
| `strata/T.dl` | facts only, with their citations and marks, in the layout of section 2 | by hand for a hand-maintained table (`state-image`, `devices`, `cadr`, `keyboard`); by the extractor (`profiles/100/extract`) for an extracted one (`word`, `disk`, `layout`, `fef`, `objects`, `isa`, `io`, `misc`, `ucode`) |
| `strata/rules/T.dl` | `relation` declarations, rules that derive relations, `forbid` constraints | by hand; part of the profile's contract |

Three more files are shared (section 2, "Shared metadata"):
`strata/documents.dl`, the documents the tables cite;
`strata/rules/metadata.dl`, the citation and mark relations with their
constraints; and `strata/rules/extracted.dl`, what only an extracted
table states.

The split is enforced, not a convention. Strata builds a *program* from
rules files and a *database* from facts files. A facts file may hold only
facts and blocks (R2), and only of relations that no rules file states
and no rule derives (R23), so a facts file cannot add a row to a derived
relation and switch a constraint off unseen, and cannot state a relation
its program does not declare (R12). A rules file states no fact about the
machine, only closed vocabularies: the integer types and their widths,
the citation forms, the bases of defaults.

A table whose checks read another table's facts loads both tables' files
into one program and one database (section 4). Relation names are unique
across a program: a second declaration of a name is refused when the
program is built (R12).

`profiles/100/README.md` describes the facts for readers of the data;
this document is the design.

## 2. Writing a table as facts

**Facts stand in the order a reader expects**, an entry's facts
together and the entries in their source's order; nothing depends on the
order of facts (R46). Where list order carries meaning, it is a column of
its own: an ordinal, dense from 0, which a constraint requires, so it
preserves the list's order and nothing more (state-image's section
order, a device record's fields). A position that is a quantity is never
stored as an ordinal: the word a device-record field starts at is not
dense, since a field of `count` words starting at word `W` occupies `W`
to `W + count - 1`, so a four-word buffer at word 1 puts the next field
at word 5. The device table states only the order and the counts, and
the start words are a derived relation, contiguous extents by
construction:

```text
devs_start(device: d, ordinal: 0, word: 0) if devs_block(device: d).
devs_start(device: d, ordinal: i + 1, word: w + c) if devs_start(device: d, ordinal: i, word: w),
    devs_field(device: d, ordinal: i, count: c).
```

Nothing the sources never stated, such as a block's size, is written as a
fact for a constraint to check against.

**The layout.** Every facts file, extracted or hand-written, has the
layout `LM::Profile::Facts` writes (`tools/lib/lm/profile/facts.rb`):

```text
fef_code(id: :fef_header_words_entries0, section: :fef_header_words, ordinal: 0,
    name: "%FEFHI-IPC", code: 0, value: 0o0) {
  cite_line(file: "sys/cold/qcom.lisp", line: 761).
}
```

* Each fact names every column of its relation (R19), in the
  declaration's column order.
* A fact whose relation's first column is `id` is an entity. The facts
  directly after it whose first value is that id, and that are no entity
  themselves (its citations, its marks, its other rows by id), stand in a
  block under it (R21), each indented two columns and without its first
  column, which the block's head gives. An inner fact with no other
  column is written with empty parentheses (`layout_fixed_area().`). A
  block only regroups adjacent facts, so the file states the same rows in
  the same order as it would with one fact per line; facts of one id that
  are not adjacent stay outside the block.
* A fact keeps to 80 columns where it can. One that does not fit fills
  its arguments into lines indented four columns more than the fact; a
  string too long for a line of its own is cut after a space into
  adjacent literals, which Strata joins (R8), each on a line indented two
  columns more, and the next argument starts a line of its own. A word is
  never cut, so a value with no space within reach (a long id) runs past
  the width.
* A comment starts with `#` and is a line of its own; comments may head a
  group of facts and carry no data.

A hand-written table is maintained in the same layout, with each value
as its author wrote it (an address in octal, say).

**Relations mirror the records.** A list of records becomes one relation
whose columns are the record's scalar keys, in a fixed order the
declaration names. A key most records carry is a column, written out even
where a default would do (`count`, 1 unless stated). A key only some
records carry is a relation of its own, keyed like the record, so that
absence is a missing row and not a null (Strata has no null, R10): the
byte count of a byte-string field is `byte_string(layout:, name:,
bytes:)`. An enumeration of kinds (a value with its mask, a checked field
with its rule) becomes one relation per kind carrying that kind's own
columns; a derived `kind(layout:, name:, kind:)` unites them, and a
constraint requires exactly one kind per field.

```text
field(layout: :cpu, name: :flags, offset: 64, type: :u32, count: 1).
value(layout: :cpu, name: :flags, mask: 0o1).
field(layout: :cpu, name: :md_due, offset: 109, type: :u8, count: 1).
checked(layout: :cpu, name: :md_due, rule: "C1").
nested(layout: :idnt, name: :band, offset: 64, sub: :partition).
```

**Values.** A value is an integer, a symbol or a string (R10).

* An integer is written in the base its column declares, so the base is a
  function of the column, never of the value or of how a source spelt it.
  A column whose interval is declared in octal holds bit patterns and is
  written in octal: an address (`register`'s `address: 0..0o77777777`,
  written `0o766040`), a mask (`devs_field`'s `mask: 0..0o37777777777`),
  a byte specifier, a map or word value, and a release list's constants
  where these are most of the list (word's `named_value`, whose bits,
  masks and shifts the release writes in octal too). Every other integer
  column is decimal: counts, sizes, bit positions and widths, ordinals,
  indexes, codes and line numbers, and a column whose values are of both
  kinds unless bit patterns are most of them (layout's `layout_value` and
  `layout_region_bit`). The declaration is the one place that states the
  base: the extractor's writer takes it from there ("The writer" below),
  a hand-written table follows it by hand, and Strata prints a value in
  its column's base in every finding and dump (R61). The generators
  choose the base of what they emit. An integer `n` has
  `|n| <= 2^64 - 1` (R10); a table's intervals narrow that to what its
  consumers hold (a state-image mask to 53 bits).
* Names the sources or contracts spell (`"ALU"`, `"IDNT"`, rule ids such
  as `"F3"`, register names) are strings, exactly as spelt. A Strata name
  is lower-case (R4), so source names could be symbols only under case
  rules; strings need none.
* Symbols (`:iob`, R7) are the project's own vocabulary: fact ids, layout
  and field names the project defines, kinds, integer types (`:u8` to
  `:u64`), status marks, citation forms and the bases of defaults.

**Fact ids.** A relation whose rows are cited or marked has an `id` first
column, a symbol unique across the table, so citations and marks are
relations joined by id rather than one citation relation per fact
relation. The prefix says which list an id comes from (devices' `reg_`,
`beh_`, `irq_` and `rst_`, then the device and the entry's name), since
one device may have a register and a behaviour of one name. Uniqueness
is two declarations. Each id-bearing relation declares its own id column
unique (`relation register(id: symbol, ...) lone per id`), so two rows of
one relation with one id fail. Every id-bearing relation also feeds
`fact(name:, relation:)`, declared `lone per name`, so one id in two
relations fails. Each table's rules file feeds its id-bearing relations
once into a relation of its own, `devices_fact(name:, relation:)` for
devices, and derives `fact(name:, relation:) if devices_fact(name:,
relation:).`; a rule that holds for one table only ranges over that
table's relation.

Which relations feed `fact` is a list a maintainer writes, so the loader
checks it by construction (`LM::StrataTable.check_ids_are_facts`,
`tools/lib/lm/strata_table.rb`): every row of every relation of the
program whose first column is named `id` must have its row
`fact(name: id, relation:)`, or the load fails. A new id-bearing relation
left out, or fed only in part, therefore cannot pass `cited` or a
table-only rule unseen; an empty relation needs no row. Mark and citation
relations are joined by id but are not facts: their first column is named
`fact` and typed by `fact` (`relation status(fact: fact, status:
status_kind) lone per fact`), so the check passes over them. `fact` and
`devices_fact` name theirs `name`, and a derived relation keyed by a fact
(`register_range`) names its key after the relation (`register`), for the
same reason. A relation keyed by a natural key that nothing cites
(state-image's `(layout, name)`) has no id column; its key is declared
unique the same way (`lone per (layout, name)`).

**Citations** are relations joined by fact id. The documents a table
cites are declared once, with the digest or commit, instead of on every
citation. A document also declares the one form its citations take:

```text
document(doc: :memo,
    title: "AI Memo 528, The CADR Microprocessor (release copy)").
release_file(doc: :memo, file: "sys/doc/cadr.text",
    sha256: "31b3788fe5a0c468ae058232b03d5c75f2d543ab7986038f5693e75e1e5152c1").
cites_by(doc: :memo, form: :section).

document(doc: :usim, title: "usim, the reference simulator (project fork)").
commit(doc: :usim, commit: "b4a398729e707b208cfda540f0dc0f20f5bd3d92").
pin(doc: :usim, file: "reference/usim.pin").
cites_by(doc: :usim, form: :file).
```

and, in a register's block of the device table:

```text
  cite_section(doc: :memo, section: "The Bus Interface", first: 1455,
      last: 1499).
```

| Form | Relation | Range |
|---|---|---|
| `:lines` | `cite_lines(fact:, doc:, first:, last:)` | 1-based lines, `first` and `last` declared `1..10000000` |
| `:section` (the memo) | `cite_section(fact:, doc:, section:, first:, last:)` | 1-based lines, with the section's title |
| `:file` (usim) | `cite_file(fact:, doc:, file:, first:, last:)` | 1-based lines of the named source file |
| `:bytes` (a binary document, the PROM image) | `cite_bytes(fact:, doc:, first:, last:)` | 0-based byte offsets, declared `0..10000000` |

A derived `cites(fact:, doc:, form:, first:, last:)` unites the four, and
the rules require `first <= last` and the document's declared form
(`forbid cites_form if cites(fact: i, doc: d, form: f), not cites_by(doc:
d, form: f).`), so a memo citation without a section, a usim citation
without a file and a byte citation of a text document all fail.
`cites_by` is `one per doc` over `document`. An extracted table cites
release files by line instead (`cite_line`, "Extracted tables" below).

A document's other facts: `pin(doc:, file:)` names the file that pins
usim's commit and `document_note(doc:, note:)` holds a note, each `lone
per doc`.

**Shared metadata.** The documents, the metadata relations and their
constraints are the same for every table, so they are not repeated per
table:

* `strata/documents.dl` holds every document once, and `archive(name:,
  sha256:)`, the release archive the release files come from. Every
  database loads it.
* `strata/rules/metadata.dl` declares the document, citation and mark
  relations, `fact`, `hand_fact`, the `form`, `status_kind` and `basis`
  vocabularies and the constraints of the table below. Every program of
  a cited table loads it.
* `strata/rules/extracted.dl` declares what only an extracted table
  states (`extracted_from`, `cited_file`, `cite_line`, `source` with its
  `source_kind`, `conflicts_with`) with their constraints. An extracted
  table's program loads it; a hand-maintained table's does not, so that
  table's facts cannot state these relations at all (R12).

A program names each rules file once, whatever tables it holds, so a
two-table program (state-image with devices) declares nothing twice.
Fact ids are unique across a program, which `fact`'s `lone per name`
checks; a table whose natural names could collide with another's prefixes
its ids (`cadr_`). A rule that holds for one table only (devices' basis
on every unproven entry) lives in that table's rules file and names that
table's relations.

**Marks** are relations joined by fact id, one relation per mark, so no
mark is folded into another and each can be checked on its own:

| Mark | Facts |
|---|---|
| status | `status(fact:, status:)`, `lone per fact`; `status` typed by the shared `status_kind` (`:unverified`, `:oracle_only`, `:derived`); a table that admits fewer forbids the rest in its own rules |
| the experiment or observation that would settle the fact | `confirm(fact:, text:)`, `lone per fact` |
| a derived fact's rule and sources | `rule(fact:, text:)`, `lone per fact`; `derived_from(fact:, source:)` per source fact. A rule that is not a derivation is data of its record, not a mark: a device field's prose rule is a column of `devs_field`'s row, state-image's checked-kind rule id is `checked`'s column |
| the value assumed while unproven | `default(fact:, text:)`, `lone per fact` |
| why the default is what it is | `default_basis(fact:, basis:)`, `lone per fact`; `basis` typed by the closed `basis` (`:usim`, `:unused`, `:safety`, `:deviation`, `:documents_agree`). A relation of its own, since cadr has unproven entries with a default and no basis |
| a safety reason | `safety(fact:, text:)`, `lone per fact` |
| the census result that shows an entry's form unused by the loaded microcode | `census(fact:, text:)`, `lone per fact` |
| a discrepancy between sources | `discrepancy(fact:, text:)`, `lone per fact` |
| a conflict (extracted tables) | `conflicts_with(fact:, other:)` per conflicting fact, `other` typed by `fact`; each names a source or a part of the fact ("Extracted tables" below) |
| prose | `statement(fact:, text:)`, `note(fact:, text:)`, each `lone per fact` |

A mark is never inferred from the absence of another. Every metadata rule
has one home:

| Rule | Home |
|---|---|
| every id-bearing fact rests on a source | `forbid cited if fact(name: i), not evidenced(fact: i).`, `evidenced` holding of a fact with a `cites` or `cite_line` row and, recursively, of a derived fact (`status` `:derived`) that derives from an evidenced fact, so a derived fact rests on its sources and a derivation that only loops has none; a table whose unverified facts may have no source adds an `evidenced` rule over its own facts |
| a citation names a known document, in its declared form, `first <= last`, lines from 1 and bytes from 0 | the `doc` column typed by `document`, `cites_form`, the intervals, and `forbid range_order if cites(fact: i, doc: d, first: a, last: b), a > b.` |
| a citation by line names a release file with its digest, lines from 1 | `cite_line`'s `file` typed by `cited_file`, `cited_file` `lone per file`, `line` declared `1..10000000` |
| every document but usim names a release file under `sys/` and a 64-digit hex digest, and so does every file an extracted table cites | `release_file` and `commit` each `lone per doc`; `forbid two_sources if release_file(doc: d), commit(doc: d).` and `forbid no_source if document(doc: d), not release_file(doc: d), not commit(doc: d).`; over `digested(file:, sha256:)`, which unites `release_file` and `cited_file`: `forbid release_path if digested(file: f), substr(f, 1, 4) != "sys/".`, and `digest_length` (64) and `digest_hex`, every character, through a `byte_position` relation of 1 to 64, in a closed `hex_digit` vocabulary |
| a file has one digest, whichever table or document names it | `digested` is `lone per file` |
| an extracted table comes from the release the documents cite | `forbid foreign_archive if extracted_from(name: n, sha256: s), not archive(name: n, sha256: s).`, with `extracted_from` and `archive` each declared `one` |
| usim's commit is `reference/usim.pin`'s | Ruby, on the model's metadata: the pin is a file outside the profile |
| names are unique within each list | `lone per` on the list's key (`lone per (device, name)`) |
| a status is one of the shared statuses | `status`'s column typed by `status_kind` |
| a hand-maintained table has no derived facts | `forbid no_derived if status(fact: i, status: :derived), hand_fact(name: i).`, over `hand_fact(name:)`, which each such table's rules file feeds (`hand_fact(name:) if devices_fact(name:).`, and the same from `cadr_fact` and `keyboard_fact`) |
| every fact with a status has a confirm | `forbid confirm_needed if status(fact: i), not confirm(fact: i).` |
| an unverified or oracle-only fact has a default | hand-maintained tables only, since an extracted table guesses no value: `forbid default_needed if status(fact: i), hand_fact(name: i), not default(fact: i).` |
| every unproven fact names the basis of its default | devices only, in `strata/rules/devices.dl`: `forbid basis_needed if status(fact: i), devices_fact(name: i), not default_basis(fact: i).`; cadr has oracle-only entries without a basis |
| a disputed fact has a basis in the closed set | `forbid disputed_basis if discrepancy(fact: i), not default_basis(fact: i).`; the set is `default_basis`'s domain |
| a derived fact has a rule and at least one source fact, each of which exists | `forbid derived_rule if status(fact: i, status: :derived), not rule(fact: i).`, `derived_sources` the same for `derived_from`, and `derived_from`'s `source` typed by `fact` |
| a settled fact (no status) carries no confirm, default, basis, discrepancy or safety | `forbid settled_default if default(fact: i), not status(fact: i).` and one per relation (`settled_basis`, `settled_discrepancy`, `settled_safety`); `settled_confirm` over `hand_fact`, since an extracted table's settled fact may name the experiment that checks it |
| every discrepancy is on an unverified fact | `forbid disputed if discrepancy(fact: i), not status(fact: i, status: :unverified).` |
| a safety reason goes with the safety basis, and only with it | `forbid safety_basis if default_basis(fact: i, basis: :safety), not safety(fact: i).` and its converse `safety_reason` |
| a usim-based default has a usim citation | `forbid usim_basis if default_basis(fact: i, basis: :usim), not cite_file(fact: i, doc: :usim).` |
| an unused-based default has a census | `forbid unused_basis if default_basis(fact: i, basis: :unused), not census(fact: i).` |
| `documents_agree` has no discrepancy | `forbid agree_basis if default_basis(fact: i, basis: :documents_agree), discrepancy(fact: i).` |
| a deviation gives usim's behaviour as its discrepancy | `forbid deviation_basis if default_basis(fact: i, basis: :deviation), not discrepancy(fact: i).` |
| a deviation's entry is named by a `TODO.md` line | Ruby, on the model's metadata: `TODO.md` is prose |
| an oracle-only fact cites usim | `forbid oracle_usim if status(fact: i, status: :oracle_only), not cite_file(fact: i, doc: :usim).` |
| an oracle-only fact is named in `docs/compatibility.md` | Ruby, on the model's metadata: prose |
| `census` marks exactly the entries whose form no loaded word has | `tools/ucode-census`, which reads cadr's `census` and `status` rows and the microload fixtures |
| a conflict names a fact of the table, and the conflicted fact is unverified | `conflicts_with`'s `other` typed by `fact`; `forbid conflicted if conflicts_with(fact: i), not status(fact: i, status: :unverified).` |
| every required text (confirm, default, rule, safety, census, discrepancy, a named source's name, and a table's own, such as a device record field's rule) is not blank | `text(owner:, text:)` unites them, a table's rules file adding its own; `forbid blank if text(owner: i, text: t), length(t) = 0.` and `forbid blank_start if text(owner: i, text: t), e = substr(t, 1, 1), blank_byte(byte: e).` with `blank_end` for the last character, `blank_byte` the closed set `" "`, `"\t"`, `"\n"`, `"\r"`; so a text is non-empty and trimmed |

The rules marked "Ruby" compare the model with a file Strata never
reads; `tests/tools/test_profile_devices.rb` and
`tests/tools/test_profile_cadr.rb` hold them.

### Extracted tables

The tables `profiles/100/extract` writes (`word`, `disk`, `layout`,
`fef`, `objects`, `isa`, `io`, `misc`, `ucode`) share three things beyond the hand-maintained
tables': one writer, citations by line, and named sources. Each is
settled here once, so a table adds only its own relations, rules, loader
and mapping.

**The writer.** An extractor does not format facts. It builds
`LM::Profile::Facts::Fact` values (a relation and its values by column
name), groups them in `Section`s (facts under an optional one-line
comment), and passes them to `LM::Profile::Facts.write`
(`tools/lib/lm/profile/facts.rb`) with the table's schema, the archive
and the digest of every release file it read. The schema is
`LM::StrataTable.schema(program)`: every relation of the table's program
with its columns in declaration order and a Ruby type for each
(`Integer`, `LM::StrataTable::Octal`, `String`, `Symbol`), read from the
declarations, so a column is named in `strata/rules/T.dl` and in no Ruby
list. `Octal` is a marker type: an integer column whose interval's upper
bound is written in octal. The writer:

* writes a fixed header comment (the licence lines and the loader's
  `ABOUT` text, which names `profiles/100/extract` and the rules files),
  `extracted_from(name:, sha256:)` for the archive, one
  `cited_file(file:, sha256:)` per release file a `cite_line` names,
  sorted by path, then the sections in the order given, in the layout
  above, each fact's arguments named in the schema's column order. The
  text is a function of the arguments alone; the extractor's walk of the
  release fixes the order.
* refuses a relation the schema lacks, a missing or extra column, a
  value whose Ruby type is not its column's, and a `cite_line` whose file
  has no digest.
* writes an `Integer` in its column's base ("Values" above): decimal in a
  column of type `Integer`, `0o...` in one of type `Octal`, and refuses
  either outside `+-(2^64 - 1)`, Strata's range (R10).
* writes a `String` quoted, with `\`, `"`, newline, tab and carriage
  return escaped, so a literal stays on one line, and refuses any other
  control byte, DEL, any byte outside ASCII and a string longer than
  65,536 bytes: Strata refuses the control bytes and the length (R8),
  `check-ascii` a byte outside ASCII.
* writes a `Symbol` with its colon and refuses one that is not a
  lowercase letter followed by lowercase letters, digits and underscores
  (R4, R7; Strata's reserved words are valid symbols). `Facts.id(prefix,
  name, ...)` builds an id from release names: each part lower-cased,
  each run of other bytes made one `_`, the parts joined by `_`
  (`Facts.id(:word, "%%Q-POINTER")` is `:word_q_pointer`). Two names that
  differ only in punctuation give one id, which `lone per id` refuses;
  the table's mapping then names them apart.
* refuses a comment that is not one line of printable ASCII.

Only the writer writes the syntax (`format_lines`, `format_fact` and
`format_value` the facts, `header` and `section_lines` the comments), so
a change to the layout is a change there and in no extractor. An
extractor writes one record's facts together (its row, its citations,
its marks), so each record is one block. A value the facts cannot carry
fails at extraction and never reaches a load.

A table's facts come from one of two places: the extractor's own `facts`
(`word`, `layout`, and `io`, whose extractor maps its sections through
`LM::Profile::IoFacts`), or a mapping of the record the extractor builds
(`LM::Profile::DiskFacts`, `FefFacts`, `ObjectsFacts`, `IsaFacts`, in
`tools/lib/lm/profile/`). The record is the nested structure
`profiles/100/README.md` describes, with keys such as `citation`,
`derived_from` and `conflicts_with`; the tables below map each of its
keys to facts.

**Citations by line.** An extracted table cites release files, not
documents. A record's `citation`, `{file, line, sha256}`, is
`cite_line(fact:, file:, line:)`, `line` from 1 and `file` typed by
`cited_file(file:, sha256:)`, `lone per file`, so a digest is stated once
per file rather than per citation. `Facts.cite(id, citation)` makes the
fact from the hash `LM::Profile::SourceFile#cite` returns, and the
writer adds the `cited_file` rows. `cited_file` joins `release_file` in
`digested(file:, sha256:)`, over which `release_path`, `digest_length`
and `digest_hex` run, so a cited file lies under `sys/` and has a
64-digit hex digest like a document's. `digested` is `lone per file`, so
a file cited by line has the digest `documents.dl` gives it, and
`foreign_archive` compares the table's `extracted_from` row with
`documents.dl`'s `archive`, so a table extracted from another release
fails. The table states `extracted_from`, not `archive`, because a row
stated twice is a finding (R22). `cited` accepts either form of
citation.

A record with a second citation for one of its keys (layout's
`initial_citation`, disk's `word_citation`, objects' `words_citation`)
is two facts: each citation cites one fact, so a reader knows which
value it supports. The second citation and the keys it cites become a
fact of their own, by the rows below.

**Named sources.** Most keys of an extracted record that name something
name a symbol, list, routine or table of the release, with its
citation: a `derived_from` element (`{"name": "PAGE-SIZE", citation}`),
a section's header (`{"list": "AREA-LIST", citation, "entries": ...}`),
a sub-object (layout's `"hash": {"block": "COMPUTE-PAGE-HASH",
citation}`), a conflict. Each is one fact of the shared relation
`source(id:, kind:, name:)`, cited by `cite_line`. `kind` is the key the
name is under, in `strata/rules/extracted.dl`'s closed `source_kind`:
`:name` (a symbol a form defines or uses), `:list` (a list a DEFCONST
quotes), `:block` (a microcode routine by its first label), `:dispatch`
(a microcode dispatch table), `:label` (a microcode label), `:variable`
(a variable of a release function) and `:form` (a top-level form by its
head); a table whose sources need another kind adds it there. An element
that carries two of these keys (fef's `name` with the `label` it is used
at) takes the first in that order as its kind, and the other is an
annotation of the source (below); isa and layout refuse an element
that carries two. The name is a required text.
`extracted.dl` feeds `source` into `fact` itself, so `cited`,
`derived_from` and `conflicts_with` cover sources unchanged, and a table
relation that names one types that column by `source`.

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
mapping that meets a key no row covers fails, so nothing is dropped in
silence:

| Record | Facts |
|---|---|
| a `derived_from` element `{K: "NAME", citation}`, `K` in `source_kind` | `source(id: F_from<k>, kind: K, name: "NAME")`, its `cite_line`, and `derived_from(fact: F, source: F_from<k>)` |
| further keys of such an element (fef's `role`, `syntaxes`, and `label` beside `name`; isa's `tested`, `mask` and `added`, one relation) | relations of the table keyed by the source, first column `source` typed by `source`: `fef_source_role(source:, role:)`, `isa_source_test(source:, tested:, mask:, added:)` |
| a `derived_from` element that is a string (layout's map reload's `"dispatch"`) | `derived_from(fact: F, source: F_J)`, `J` the string: a key of `F` that holds a cited sub-object (the reload's parts `dispatch`, `verify`, `word`, `map_bits`, `entry_bits`); a string that names none fails. Fef, isa and disk elements are never strings |
| a `derived_from` element that cites a value, not a name (disk's `{"halfword": 0, citation}` and `{"value": "TEXT", citation}`, isa's `{"opcode": 13, citation}`) | a row of a table relation with id `F_from<k>`, its `cite_line`, and `derived_from(fact: F, source: F_from<k>)` |
| a section header `{K: "NAME", citation, ...}` | `source(id: S, kind: K, name: "NAME")` and its `cite_line`; the section's marks (`status`, `confirm`) are on `S`; its other scalar keys (objects' `bits`, fef's `default`) are table relations keyed by `S`, and a cited `assignment` is a sub-object `S_assignment` (below); each entry names `S` in a column typed by `source` (layout's `list`), by a relation of the table (fef's `section`) or by `fact` (fef's `list`) |
| a section without a header that carries marks (layout's `address_space`, `address_windows`) | a fact: a row of a table relation with id `<table>_<S>`, with its marks and its uncited values. It has no citation of its own, so its evidence is its sources': a derived section's by `derived_from`; a section whose mark covers its entries alike (`address_windows`' `confirm`, E4 for every window) by its entries', through an `evidenced` rule in the table's rules file. A mark that concerns one entry is that entry's (the map reload's `confirm`, not `map_loads`') |
| a section without a header that carries only uncited values (layout's `constants` and its `form`) | a one-row table relation without an id: nothing cites or marks it, so it is no fact. A section that carries neither (`map_loads`, `state_registers`) has no row |
| a sub-object `{K: "NAME", citation}` under key `J` of `F` (layout's `hash`, `dispatch`, `verify`) | `source(id: F_J, kind: K, name: "NAME")`, its `cite_line`, and a table relation that joins `F` to `F_J` |
| a cited sub-object under key `J` of `F` that carries values (layout's page-value `microcode`, `{name, position, size, citation}`; a window's `internal` and `microcode`, `{name, value, citation}`; `probe_stride`, `{value, citation}`) | a row of a table relation with id `F_J`, its name a column, and its `cite_line`; a table relation joins `F` to it, or, when `F` is a section that is no fact (objects' `region_lists`), names `J` and the part alone (`objects_region_part(key:, part:)`). A `null` sub-object is a missing row |
| a second citation of `F` (`initial_citation` with `initial_form`) | the cited key is the fact `F_J` (`J` the key without `_citation`, here `F_initial`): `source(id: F_initial, kind: :name, name: "NAME")` when it names a release name, else a table row, with the second citation; the value it supports (`initial`) stays a column of `F` |
| a `conflicts_with` element `{name, line}` (fef: the line where the table cites that name, in `F`'s own file or another: an ADL dispatch table in the call microcode conflicts with its field in the constants file) | `source(id: F_conflict<k>, kind: :name, name: "NAME")`, `cite_line` at that line of the one file in which the table cites `NAME` at that line (more or fewer fails), and `conflicts_with(fact: F, other: F_conflict<k>)`; further keys of the element (fef's `options`) are relations keyed by the source |
| a `conflicts_with` element `{K: "NAME", citation}` or `{K: "NAME", citation, value}`, `K` in `source_kind`: a cited name, with the value it gives when the table holds the source nowhere else (isa's `M-INST-DEST` of `destination_field`; layout's builder origin of an area) | `source(id: F_conflict<k>, kind: K, name: "NAME")`, its `cite_line` and `conflicts_with(fact: F, other: F_conflict<k>)`; the value is a relation of the table keyed by the source (`layout_source_value(source:, value:)`) |
| a `conflicts_with` element that is a string naming a key of `F` that holds a cited sub-object (layout's page value `"microcode"`, window `"internal"`, page hash table `"probe_stride"`) | `conflicts_with(fact: F, other: F_J)`: the sub-object is already the fact `F_J`, so a conflict with it is not written twice |
| a list under key `J` of `F` whose elements are cited sub-objects (fef's `dispatched_at`, `{label, citation}`; objects' `sites`) | each element by the two sub-object rows above, with id `F_J<k>` |
| a derived record that names no `derived_from` (isa's `register_7`, `long_branch` and `branch_displacement`; fef's `fast_fef`) | `derived_from(fact: F, source: P)` for each cited part `P` joined to `F` (each element of `fast_fef`'s parts): the derivation compares its parts |
| a list of bare citations under key `citations` of `F` (isa's `register_7.microcode.citations`, where `F` is the sub-object's fact) | one `cite_line` row on `F` per citation: each supports the whole record |
| a list of bare citations under another key `J` of `F` (isa's `instruction_length` of `long_branch`), or one bare citation (objects' `builder` of `symbol`) | they cite the value of `J`: a fact `F_J`, a row of a table relation, with one `cite_line` per citation; `F` names it in a table relation where `F` is a fact (isa's `isa_part`); objects' `symbol` is no fact, so nothing joins its `builder` row |
| a key that is itself a release name (isa's `M-INST-ADR` and `M-INST-SUB-OPCODE`) | a table relation with the name as a string column and the key's value beside it: a release name is never a symbol or a column name |
| an uncited sub-object under key `J` of `F` that carries marks (a `derived_from`, `status` or `confirm`: fef's `name_word`) | a fact `F_J`, a row of a table relation with its values, with its own marks |
| an uncited, unmarked sub-object under key `J` of `F` (isa's `registers`, `{from, to}`; `index`, `{of, minus}`) | data of `F`, not a fact: its scalar keys are columns of a table relation keyed by `F` and named after `J`, or of `F`'s own relation when every record has it (isa's `registers` are the `registers_from` and `registers_to` columns of `isa_address_mode`); its nested keys map by these rows |
| any other scalar key of a record: data, not a name the release cites (layout's `literal`, `memory`, `window`) | a column of the record's table relation, or a relation of its own when only some records carry it ("Relations mirror the records" above). A list or object key that no row above covers fails |

Table relations live in the table's own rules file; only the relations
of `metadata.dl` and `extracted.dl` are shared. A relation that
introduces facts, its first column `id` (layout's microcode rows), feeds
`T_fact` and through it `fact` (disk's rules feed `fact`
directly); an annotation of a fact that exists, its first column named
after what it annotates (`fef_source_role(source: source, ...)`), does
not, since its id is already a fact of `source` and a second row of
`fact` would fail `lone per name`.

The extracted tables keep README.md's marks: a derived fact has a rule,
its `derived_from` and a `confirm`, and no citation of its own, so
`cited` accepts a derived fact whose sources are evidenced; an
unverified fact names its experiment and has no default, since no value
is guessed, and may cite nothing, being a value no source settles (one
in isa), so such a table's rules add `evidenced(fact: i) if status(fact:
i, status: :unverified), isa_fact(name: i).`; a settled fact may carry a
`confirm` (objects' `strings`). So `default_needed` and
`settled_confirm` hold of the hand-maintained tables' facts only,
`hand_fact`, which their rules files feed.

## 3. Checks as declarations and constraints

Shape checks are declarations (R12 to R18): column types, intervals
(`offset: 0..16777215`), domains (a column typed by a relation holds only
values of that relation's first column, so a field's layout must be a
declared layout), and clauses (`lone per`, `some per`, `one per`, and
`lone`, `some`, `one` over the whole relation). Every other check is a
labelled constraint, `forbid label if body.`, whose label names the
property in the finding. A rule, `head if body.`, derives a relation the
constraints and the loader read. In a body, `layout:` alone binds a
variable of the column's name, `layout: l` a named one, and a column an
atom does not mention is not constrained (R25).

The catalogue below uses state-image's relations: `size(layout:, name:,
bytes:)` is an element's width from its type, `top(layout:, name:,
offset:, bytes:)` a top-level field or nested layout with its whole
extent, `lsize(layout:, bytes:)` a layout's size (its records' offset, or
else its fields' furthest end, since state-image states no size) and
`width(type:, bytes:)` the closed table of integer types.

| Property | Declaration or constraint |
|---|---|
| an id or key names one row | `lone per id` on each id-bearing relation and `lone per name` on `fact` (section 2); `lone per (layout, name)` on a natural key |
| list order is kept | `forbid section_order if section(ordinal: i), i > 0, j = i - 1, not section(ordinal: j).` |
| no two fields overlap | `forbid no_overlap if top(layout: l, name: a, offset: oa, bytes: ba), top(layout: l, name: b, offset: ob), a != b, oa <= ob, ob < oa + ba.` |
| no byte is in no field | `starts_at_zero`, `no_gap` and `fills`, in the example below |
| widths sum to the whole | a size per layout (`relation lsize(layout: layout, bytes: 1..16777215) one per layout`) and `fills`: the last field ends there |
| alignment | `forbid aligned if flat(layout: l, name: n, offset: o, leaf:, field: f), field(layout: leaf, name: f, type: t), width(type: t, bytes: s), o mod s != 0.`, over the expansion, so a nested layout at an odd offset fails too |
| a mask fits its type | `forbid mask_fits if value(layout: l, name: n, mask: m), size(layout: l, name: n, bytes: s), shr(m, 8 * s) != 0.` |
| a device block is an even number of u32 | `forbid devs_even if devs_block(device: d, tag: t), w = sum(c) { devs_field(device: d, count: c) }, w mod 2 != 0.` |
| a code range is covered | a range relation derived by a bounded recursive rule (`cadr_five_bit_code(code: 0..31)`) and `forbid alu_codes if cadr_five_bit_code(code: k), not cadr_coded(section: :alu_functions, code: k).`; or `one per c` on a column typed by the range, which requires a row for every value of it (R17, R18) |
| a reference resolves | a domain-typed column, or a constraint with `not` across relations |
| exactly one kind | `forbid one_kind if field(layout: l, name: n), k = count { kind(layout: l, name: n) }, k != 1.` |

**Worked example: a layout is tiled.** Every helper a constraint names
is an ordinary declared relation in the rules file; nothing is built in.
This rules file checks that each layout's members cover its bytes
exactly:

```text
relation layout(name: symbol).
relation lsize(layout: layout, bytes: 1..65536) one per layout.
relation top(layout: layout, name: symbol, offset: 0..65535, bytes: 1..65536)
    lone per (layout, name).

# member_end(layout:, end:): some member of layout ends just before byte end.
relation member_end(layout: layout, end: integer).
member_end(layout:, end: o + b) if top(layout:, offset: o, bytes: b).

# The first member starts at byte 0.
forbid starts_at_zero if lsize(layout: l), not top(layout: l, offset: 0).
# Every member that ends inside the layout is followed by one at that byte.
forbid no_gap if member_end(layout: l, end: e), lsize(layout: l, bytes: s), e < s,
    not top(layout: l, offset: e).
# The last member ends at the stated size.
forbid fills if lsize(layout: l, bytes: s), m = max(e) { member_end(layout: l, end: e) },
    m != s.
```

and this facts file states four layouts, three of them broken:

```text
layout(name: :ok).
lsize(layout: :ok, bytes: 8).
layout(name: :gap).
lsize(layout: :gap, bytes: 8).
layout(name: :late).
lsize(layout: :late, bytes: 8).
layout(name: :short).
lsize(layout: :short, bytes: 8).
top(layout: :ok, name: :a, offset: 0, bytes: 4).
top(layout: :ok, name: :b, offset: 4, bytes: 4).
top(layout: :gap, name: :a, offset: 0, bytes: 2).
top(layout: :gap, name: :b, offset: 4, bytes: 4).
top(layout: :late, name: :a, offset: 2, bytes: 6).
top(layout: :short, name: :a, offset: 0, bytes: 4).
```

With `no_overlap`, the three constraints say the members tile `0` to
`S - 1`: the first starts at 0, each member that ends early is followed
by one starting where it ends, and the furthest end is the size.
`Strata.program(files: [rules]).database(files: [facts]).check` reports
every violating row, each at its constraint's file and line:

```text
rules.dl:11:1: constraint starts_at_zero holds: l: :late
rules.dl:13:1: constraint no_gap holds: l: :gap, e: 2, s: 8
rules.dl:13:1: constraint no_gap holds: l: :short, e: 4, s: 8
rules.dl:16:1: constraint fills holds: l: :short, s: 8, m: 4
```

A layout with no members has no `member_end` row, so `max` has no value
and `fills` draws nothing; `starts_at_zero` reports it.

Checks that need the layout's expansion (a nested layout's fields carry
its name as prefix and its offset added) are derived relations, so the
generators read the expansion instead of computing it again. A row of
`flat(layout:, name:, offset:, leaf:, field:)` places field `field` of
layout `leaf` at `offset` of `layout` under its expanded name, so the
loader takes the field's type, size, kind and mask from the leaf's own
rows and the expansion carries only what nesting changes. Expanded names
are strings, and the recursion is guarded, since a layout that contains
itself would otherwise build ever longer names until a limit stops the
check with no constraint reported:

```text
contains(layout:, sub:) if nested(layout:, sub:).
contains(layout:, sub:) if contains(layout:, sub: m), nested(layout: m, sub:).
forbid no_cycle if contains(layout: l, sub: l).
flat(layout:, name: string(n), offset:, leaf: layout, field: n) if field(layout:, name: n, offset:).
flat(layout:, name: cat(string(n), "_", m), offset: o + p, leaf:, field:) if
    nested(layout:, name: n, offset: o, sub: s), not contains(layout: s, sub: s),
    flat(layout: s, name: m, offset: p, leaf:, field:).
```

A check against prose stays in Ruby: state-image's comparison of its
layouts with the layout tables of [state contract](state-contract.md)
sections 2 and 3 parses Markdown, which is not Datalog's job.
`LM::StateLayout.check_contract` runs it on the loaded model
(`tools/gen-state-layout`).

## 4. How generators consume a table

Each table has one loader in `tools/lib/lm/`: `LM::Cadr`, `LM::Devices`,
`LM::Keyboard`, `LM::StateLayout`, `LM::Word`, `LM::Disk`, `LM::Layout`,
`LM::Fef`, `LM::ObjectsTable` and `LM::Isa`. A loader names its files,
builds a program and a database, checks the database and builds its
model from the checked rows. `LM::Devices` shows the whole shape:

```ruby
def rules(profile_dir) = %w[metadata.dl devices.dl].map { File.join(profile_dir, "strata", "rules", _1) }
def facts(profile_dir) = %w[documents.dl devices.dl].map { File.join(profile_dir, "strata", _1) }
def program(profile_dir) = Strata.program(files: rules(profile_dir))
def database(profile_dir, program: program(profile_dir)) = program.database(files: facts(profile_dir))
def load(profile_dir, database: database(profile_dir)) = build(database.check!)
```

* **The files.** A hand-maintained table's program is `metadata.dl` and
  its own rules; an extracted table's adds `extracted.dl`; every database
  is `documents.dl` and the table's facts. A table whose checks read
  table `U` loads `U`'s rules and facts too, so `U`'s declarations type
  its facts and `U`'s constraints run in this check: `LM::StateLayout`
  loads the device table's files with its own, and reads the device
  record from them.
* **The check.** `check!` evaluates every rule, checks every relation
  against its declaration and evaluates every constraint, and returns the
  model, which holds every relation's rows, stated and derived, only when
  there is no finding; otherwise it raises `Strata::Rejected`, which
  carries the findings (R54). A loader never sees partly checked data.
  Text that is not a table is refused before any check: a rule in a facts
  file (`Strata::ParseError`), a fact of an undeclared or derived
  relation, a fact without one of its columns, a body that reads an
  undeclared relation or column (`Strata::ProgramError`). A misspelt
  relation is therefore an error, never an empty relation whose
  constraint cannot fire.
* **The model.** `build` first runs
  `LM::StrataTable.check_ids_are_facts` (section 2), then reads rows by
  relation and key: `model.rows(:register, device: name)`,
  `model.fetch(:register_range, register: id)`. A row is a `Data` value
  whose members are the declaration's columns, so a loader lists no
  columns: a renamed column fails at the member that reads it, and a new
  one reaches `to_h` without a loader edit. Rows come in a defined order
  (R11). The loader returns its own `Data` model, with the citation and
  mark relations as its metadata (`LM::StrataTable::METADATA` for a
  hand-maintained table, `LM::StrataTable::EXTRACTED_METADATA` for an extracted
  one), which the Ruby checks of section 2 read.
* **Reuse.** A caller that checks several databases builds the program
  once and passes it; the rules tests do (section 7). `LM::Cadr.profile`
  holds its deeply frozen model once per process and profile directory,
  since several tools and `LM::Microload` read it.

Strata reads the files with its own parser and never evaluates table
text as Ruby. It runs inside the Ruby process that loads the table: a
load starts no other process and reads no environment variable.

The generators keep emitting C from the model, and `make check-generated`
compares what they emit with the committed copies. The Makefile rule of
each generated file lists the facts and rules files it reads; the rules
always run (`FORCE`), like every generated file's.

An ad-hoc question is a query on the model (R58), a body whose variables
are the answer's members:

```ruby
model = LM::StateLayout.database("profiles/100").check!
model.query("flat(layout: :cpu, name: n, offset: o), o < 8").map(&:to_h)
# => [{n: "steps", o: 0}]
```

## 5. Reproducibility

A model depends only on the files. The rows of every relation and the
set of findings do not depend on the order of statements, of a body's
literals or of a fact's columns (R46); rows and findings are handed out
in a defined order (R11, R52); and a check reads no clock, no
environment and no file beyond those named. The vendored copy is pinned
by commit and SHA-256 (`vendor/strata/README`), and
`tests/tools/test_strata.rb` checks that the vendored files are exactly
the ones the README pins and that the loaded Strata is the vendored one.
An update is a commit that changes the files and the digests together.

Extracted tables stay reproducible from the pinned sources: the
extractor writes `strata/T.dl` through `LM::Profile::Facts` (section 2),
whose text is a function of the facts it is given, in the order the
extractor walks the release. `make check-profile-tables` (`extract
--check`) holds the committed files to what the extractor writes from
the archive.

## 6. Error reporting

A check reports findings; each names a file, a line, a column and the
property (R51). The kinds:

* **A value that does not fit** its column's type or interval
  (`Misfit`), or a value in a domain column that no row of the domain
  holds (`Dangling`), is reported at the fact:
  `strata/state-image.dl:125:1: field(layout: :cpu, name: :flags, offset:
  64, type: :u32, count: 0): count does not fit its type`.
* **A violated constraint** (`Violation`) is reported once per distinct
  binding of its variables, at its `forbid`, with the bindings:
  `strata/rules/state-image.dl:175:1: constraint no_overlap holds: l:
  :cpu, a: :cs_word, oa: 56, ba: 8, b: :flags, ob: 62`. A constraint
  names a column only to join or compare it, so that one broken row draws
  one finding and not one per unrelated column value.
* **A broken clause** names the relation and the key, at the
  declaration: `strata/rules/state-image.dl:69:1: value holds 2 rows for
  layout: :cpu, name: :flags` (`Duplicate`), and a `some` or `one` key
  without a row is `Missing`.
* **A row stated twice** is `Restated`, at the second statement (R22).
* **An operation that fails** in a rule or constraint, such as a
  division by zero, is `Failure` (R39, R40).

An integer is printed in the base of its column, so a mask or an address
reads in a finding as it does in the facts (R61).

A finding in a relation makes what depends on it unreliable, so Strata
skips it (R50): the rules and constraints that read a relation with a
finding do not run, and `Report#skipped` names them. The misfit above
skips `no_overlap`, `fills` and sixteen more. A check therefore lists
every finding of every relation it could trust, and a table is clean
only when a check reports none.

Text that is no table raises instead of giving a finding
(`Strata::SourceError`, `ParseError`, `ProgramError`, `LimitError`), with
the location of the statement at fault. `LM::StrataTable::Error` reports
an id-bearing row without its `fact` row.

A finding's text and an error's message are one line of printable ASCII;
every other byte of a quoted value is written `\xHH` (R53), so a hostile
string in a fact cannot drive the terminal. Ruby code reads findings as
`Data` (the label, the bindings, the rows); it never parses their text.

## 7. Trust

Strata is a build tool like Ruby: it decides whether a table is accepted
and what the loaders see, never what the runtime does except through the
generated headers. The vendored files are pinned (section 5); the Ruby
that runs them (`RUBY`) is a trusted toolchain input, like `CC`: the
build names it and does not verify it, and a faulty Ruby is one more way
to the engine bugs below. An engine bug can do two things, and each has
a guard:

1. **Accept a bad table** (a constraint or declaration that should
   report does not). Every constraint, and every declaration that stands
   for a check, has a negative case: an edit of the checked table that
   breaks it, asserted against the exact list of findings the edited
   database draws (`assert_finds`, `tests/tools/strata_findings.rb`), so
   a case fails both when its finding is missing and when its edit draws
   one it does not name. The cases are in `tests/tools/test_cadr_rules.rb`,
   `test_device_rules.rb` (with the shared metadata rules),
   `test_disk_rules.rb`, `test_fef_rules.rb`, `test_isa_rules.rb`,
   `test_layout_rules.rb` (with the rules of `extracted.dl`),
   `test_objects_rules.rb`, `test_word_rules.rb`, `test_state_layout.rb`
   and `test_profile_keyboard.rb`; state-image's contract-table cases
   stay with the Ruby check of section 3. Each suite has a test that
   every constraint label of its rules file is named by a case. `tests/tools/strata_declarations.rb` sweeps the declarations by
   construction for the suites that include it: every interval column
   refuses a value just past either end, every domain column a value of
   no row, every `lone` key a second row, every `one` clause a missing
   row.

   An edit is `with`, `without` or `replace` on the one database the
   facts files give (R55): it returns a new database, shares what it does
   not touch, and its check equals that of a database stating the same
   rows from the start. No case starts a process or writes a file. A
   declaration's finding skips the constraints downstream of its relation
   (R50), so such a case shows its own finding and cannot show that the
   edit breaks no constraint; `strata_declarations.rb` starts each sweep
   from a base without findings for that reason.
2. **Return wrong rows.** `check-generated` keeps unchanged inputs
   producing unchanged headers, so an engine change that alters the rows
   of an unchanged table fails.

**Residual.** Neither guard establishes that new rows are right. Once
`make generate` rewrites a header for an edited table, `check-generated`
shows only that the header is reproducible from the facts, not that the
engine read them correctly, and the header and every Ruby consumer of
the model (the sample builder included) see the same rows, so they agree
with each other whatever the engine did. An engine error that touches a
value no test fixes, such as a mask no negative case or vector states,
can therefore reach a header unnoticed.

What closes that residual is checks whose expected values come from the
sources or another program, not from the facts through Strata:

* the reference lockstep (`check-micro-lockstep`, gate G1p): the PROM's
  run on T0 against usim running the original microcode, which diverges
  when a `cadr` field or code table T0 decodes by is wrong; it needs
  `LM_REF` and is not part of `check`;
* the Ruby checks against other files, which read the model Strata
  returns but compare it with text Strata never sees: state-image's
  layouts against the [state contract](state-contract.md) tables;
  devices' register addresses against the cadr table's address ranges; the usim commit against `reference/usim.pin`;
  deviations against `TODO.md` and oracle-only entries against
  `docs/compatibility.md`; and `tools/ucode-census`, which recomputes
  the census marks from the microload fixtures;
* the C unit tests that state expected values of their own and run the
  code compiled against the headers;
* the negative cases of the first guard above, whose expected findings
  are written by hand.

A table edit that changes a header is reviewed as a header change, with
those checks run, not accepted because `check-generated` passes.

Strata's licence is MIT, by the project's author; the vendored files
keep their notice (`vendor/strata/LICENSE`). The upstream tests and
command line are not vendored.

## 8. Performance

A load builds the program, reads the facts, checks them and builds the
model, all inside the Ruby process. A suite's wall time is its CPU time:
it runs in one process on one thread, builds its program once and edits
one database in memory, and an edited database shares the work its edit
does not touch. No loader caches a model on disk; every load is fast
enough to repeat.

[The Strata trial](strata-trial.md) (sections 5 to 7) holds the
measurements, taken on an Intel Xeon W-3245 under Ruby 4.0.7 as each
section states, with Ruby start-up included in each load. In them a table
loads in 0.10 s (`word`) to 0.40 s (`cadr`), where Ruby alone starts in
0.07 to 0.10 s, and a negative suite runs in 0.41 s (`keyboard`) to
11.2 s (`isa`).

## 9. Adding or changing a table

A table is added, or a relation added to one, in this order, and each
part is checked by the next:

1. **Rules.** `strata/rules/T.dl` declares the table's relations with
   their types, intervals (octal where the column holds bit patterns),
   domains and clauses, feeds its id-bearing relations into `T_fact` and
   from there into `fact` (and into `hand_fact` for a hand-maintained
   table), adds its required prose to `text`, and states each remaining
   property as a labelled constraint.
2. **Facts.** A hand-maintained table's facts are written in section
   2's layout. An extracted table's come from its extractor, through
   `LM::Profile::Facts.write` with the schema of the table's program; its
   mapping follows the rows of "Extracted tables" and fails on a record
   key no row covers. `profiles/100/extract` refuses a table that has
   facts and no loader, and `make check-profile-tables` holds the
   committed file to the extractor's output.
3. **Loader.** `tools/lib/lm/T.rb` has the five functions of section 4
   and a `build` that runs `check_ids_are_facts` and makes the model its
   readers take. An extracted table's loader also holds `ABOUT`, the
   header of its facts file.
4. **Negative cases.** Each constraint, and each declaration that
   stands for a check, gets an edit that draws exactly its finding
   (section 7); the suite's test that every constraint has a case fails
   until it does.
5. **Build.** The Makefile rule of every file generated from the table
   lists its facts and rules files and the shared ones.

A change that alters a generated header is reviewed as section 7 says.
Section 10 says why every table is in this form.

## 10. One format

Every profile table is written as facts. A table no kept code reads is
deleted, not converted. An extracted table holds what its sources say
of its subject, including sections that only an evidence record
(`io`'s `io_e12` rows, read by `profiles/100/evidence/E12.md`) or a
planned generator (the device headers design.md section 4.4 generates
from `cadr.dl` and `io.dl`) reads.

| Class | Tables |
|---|---|
| Hand-maintained | `state-image`, `devices`, `cadr`, `keyboard` |
| Extracted | `word`, `disk`, `layout`, `fef`, `objects`, `isa`, `io`, `misc`, `ucode` |

The form is weighed by the whole mechanism it adds against the whole mechanism it removes (CLAUDE.md, "Weigh mechanism
against what it buys"), not by Ruby lines against rules. A table as
facts brings its declarations; the normalised relations (one per
optional key and per kind, section 2); a loader; the metadata joins and
their constraints; the fact ids with a prefix per list, the `fact` feed
and the loader's check of it; the convention that only an id-bearing
relation's first column is named `id`; a negative case per constraint;
and, for a table another reads, a shared program (which rules file
declares a shared relation, which loaders name both tables). It removes
the hand-written traversals, the Ruby checks and their helpers, and the
lookups those checks build. A column is named in one place besides the
facts that state it, its declaration. What it gains that is not
mechanism: every finding is reported, labelled, with its row, rather
than the first failed assertion, and the metadata rules are stated once
for every cited table. A maintainer's model is the measure: concepts,
files and obligations before and after, stated in the commit message of
the change that adds a table or a check.

Every table is in this form, so the profile has one format:
`profiles/100/extract` writes facts only, each table in the columns its
loader's rules declare, and every table is read by one loader
convention (section 4). A table only its own extractor checks gains
little from rules over its structure, which the extractor fixes and
refuses a source that breaks, while `make check-profile-tables` holds
the committed file to the extractor's output. What the form gives
every extracted table is the marks of section 2 (`derived`,
`unverified`, `confirm`), checked by `strata/rules/metadata.dl` with
each finding reported with its row, and no second format with a
reader that re-validates its shape by hand.

What a table in this form costs is section 9's list. A cross-table
rule loads the other table's files into the table's program, as `io`'s
loads `cadr` and `devices`: hand-maintained tables, whose facts state no
archive. A value an extractor takes from another table it reads through
that table's loader rather than restating it, so the two cannot differ:
`ucode`'s extractor reads the microinstruction fields it checks a
control store by from `cadr` (`LM::Cadr`). Two extracted tables cannot share
a database: each states `extracted_from` and the `cited_file` of every
release file it cites, so a database holding both states those rows
twice, a finding (R22). A check between two extracted tables is
therefore Ruby in the tool that reads both: `misc`'s numbers lie above
the disassembler's misc array references and within the ten bits of
`isa`'s misc encoding (`tools/lib/lm/decode_tables.rb`), and every misc
number is some instruction word's catalog row
(`tools/lib/lm/catalog/build.rb`, which decodes the words). `ucode`'s
facts hold the sections its tools (`tools/gen-microload-table`,
`tools/measure-boot`) and the microcode contracts (docs/microcode-notes)
read, and the microload's contents digest against `sources.lock` stays
a Ruby check in `LM::Ucode`, since it compares a file Strata does not
read.

`isa`'s consumers are the tool code the
[engine design](microcode-engine.md) A.2 keeps (`lm disasm`, `lm census`
and the divergence report): the macroinstruction decode tables
(`tools/gen-decode-tables`, read by `lm disasm` and `lm census` through
`src/isa`) and the operation catalog (`tools/gen-catalog`, whose rows
`lm census` reads).

[The Strata trial](strata-trial.md) holds the record of each table's
move to this form: its measures, and the cases whose edits draw more
than one finding.

## 11. Limits

Strata's, by its language reference:

* A value is an integer, a symbol or a string; there is no null, no
  floating point and no compound value (R10), so a record with nested
  structure is several relations joined by id, and an absent value is a
  missing row.
* An integer `n` has `|n| <= 2^64 - 1` (R6, R10).
* A string is at most 65,536 bytes and holds no control character but
  tab, line feed and carriage return (R8, R10). A literal stays on one
  line; prose with line breaks uses `\n`, and adjacent literals join.
* A source file is at most 16,777,216 bytes (R1); a body holds at most
  256 literals, a declaration 256 columns, and an expression nests at
  most 32 deep (R59).
* A column may not have the name of a method every Ruby `Data` value
  answers to, such as `class` or `hash` (R14); cadr's column is
  `instruction_class`.
* A `lone` or `one` key that names every column of its relation is
  refused, since such a key always holds (R15): `devs_reserved` has no
  clause.
* There are four aggregates (`count`, `sum`, `min`, `max`, R41) and a
  fixed catalogue of functions without regular expressions (R38), so a
  check of a string's characters goes position by position through
  `byte_position` (the digest and tag checks).
* A check stops with `Strata::LimitError` after 2,097,152 derived rows
  or 100,000,000 steps (R60). These are guards against a runaway rule,
  not bounds on time or memory; the loaders pass no limits of their own,
  and no table comes near either.

The facts writer's (`LM::Profile::Facts`, section 2), which are narrower
where the project's source rules are: a string and a comment are
printable ASCII (a string also tab, newline and carriage return,
escaped), since `check-ascii` holds every source file to ASCII; a symbol
is `[a-z][a-z0-9_]*`; an integer and a string keep Strata's range and
length. The writer checks values, not the size of the file it writes: a
facts file over R1's 16,777,216 bytes is refused when it is loaded, and
every facts file is far below it.
