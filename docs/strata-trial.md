# The Strata trial: Strata for the profile tables

Strata is a stratified Datalog engine written in Ruby and run in the
process that uses it, with a language of its own in which a row is the
same thing in a rules file and in Ruby: a set of named, typed columns.
It is an external project, at `/Users/stas/projects/strata`; its design
is its `docs/design.md`, its language is its `LANGUAGE.md`, and nothing
of the engine is described here.

The Strata trial decides whether lispm adopts it for the profile tables
([profile tables as Datalog facts](profile-datalog.md)) in place of
awklog, the AWK interpreter whose subprocess the Ruby loaders run
(`tools/lib/lm/datalog.rb`). The trial has run on both tables
(sections 5 and 6) and Strata wins (section 2, "The verdict"); every
Datalog table has moved as section 4 says.

## 1. What the trial is

lispm ports two tables to Strata and measures them against the awklog
arrangement, which stays in place beside them:

* `devices`, hand-written and heavy in citations and marks;
* `layout`, extracted and the table with the most declarations.

Each port rewrites the table's facts and rules in Strata's language
(the rewrite of section 4, steps 1 and 2), replaces the table's loader with one that reads checked
rows as Ruby values, and restates the table's negative rules tests as
in-memory edits asserted against the exact list of findings.

What the ports are meant to remove, each measured in section 2:

* a process and a text export per load (0.37 s to 2.2 s per table);
* a column the schema names twice, in the `#decl` and in the loader's
  column list (the facts name it as well);
* negative tests that edit facts as text and spawn a process per case
  (the device table's 61 cases take 58 s of CPU);
* violations that are text on standard error, so that `assert_violates`
  matches a label and a case whose edit also breaks something else
  still passes.

## 2. The gates that decide it

The baselines are the awklog arrangement's own measurements, which
profile-datalog.md kept while awklog ran the tables ("Each conversion,
measured" and the negative suite's time; git history holds them).

| Measure | Baseline | Counted how |
|---|---|---|
| loader | `LM::Devices` 90 code lines; `LM::Layout` 290 and `LM::Profile::LayoutFacts` 352 | non-blank, non-comment lines |
| places the schema names a column | 2 (declaration, loader's column list); the facts name it as well | one column added to each table, counting the declaration and the loaders, not the facts |
| negative tests | devices 61 tests, about 190 lines; layout 115 tests, 382 lines | the same cases, restated |
| cases the exact assertion exposes | unknown | cases that pass on a label match but draw a second finding |
| load time | 0.65 s and 0.66 s | one load of the table, Ruby start-up counted on both sides alike |
| negative suite | devices: 7 s wall in parallel, 58 s of CPU | wall and CPU, one process |
| rules | `rules/metadata.dl` 104 lines, `rules/devices.dl` 70, `rules/layout.dl` 299 | lines after the rewrite |
| the engine | `LM::Datalog` 167 lines and the vendored awklog | lines of Strata, of its reference and of its tests |

the trial wins if all of these hold:

* the ported loaders' models equal today's;
* `make check-generated` leaves every header byte-identical;
* the schema names each column once: the relation's declaration names
  it, and no loader repeats it in a column list. Facts name every
  column by design (LANGUAGE.md R19) and are not counted;
* no negative test case starts a process: each is an in-memory edit
  asserted against the exact list of findings its edit draws, one or
  several, and no case passes while drawing a finding it does not
  name;
* neither the loads nor the negative suites are slower than the
  baseline.

The engine's size is reported beside the gates and is not one of them.
Had the trial lost or been unable to answer, the two ported tables would
have been discarded and the shared rules-test harness of `TODO.md` built
on awklog as written there.

**The verdict.** The trial wins: every gate holds on both tables, with
the numbers of sections 5 and 6, measured on one machine against the
awklog arrangement measured again there.

| Gate | `devices` | `layout` |
|---|---|---|
| models equal | equal but for the empty `conflicts_with` a hand-written table cannot state; every shared relation holds the same rows | equal; all 109 relations the programs share hold the same rows |
| `make check-generated` byte-identical | yes, but no generator reads the table | yes, with `address_layout.h` and `objects_table.h` generated from the Strata copy |
| the schema names each column once | the declaration; `LM::Devices` lists no column | the declaration; the loader lists no column and the extractor writes the Strata facts by the declarations |
| no case starts a process; each asserts the exact findings its edit draws | 60 cases: 54 draw one finding, 6 a fixed list of several | 114 cases: 97 draw one finding, 17 a fixed list of several |
| loads not slower | 0.92 s -> 0.22 s | 0.89 s -> 0.30 s |
| negative suites not slower | 3.7 s wall, 39 s CPU -> 2.4 s, 2.4 s | 11.1 s wall, 125 s CPU -> 4.3 s, 4.3 s |

The migration is complete: every Datalog table lives only in Strata
(sections 5 to 7), and awklog, its runner and its tests are removed
(section 4, after step 4).

## 3. What lispm relies on from Strata

lispm vendors Strata at a pinned commit, with digests
(`vendor/strata/README`, checked by `tests/tools/test_strata.rb`). The
interface lispm relies on:

* a program built from `.dl` files, once per process;
* a database built from facts files;
* `check` and `check!`, the latter returning the model or raising with
  the findings;
* findings as `Data` with labels, bindings and rows;
* rows as `Data`, read by relation and key;
* `with`, `without` and `replace`, which return an edited database and
  share what the edit does not touch;
* `Strata.dump`, which writes rows as facts for the facts writer.

The tables are small: about 1,000 to 2,500 facts, 200 to 400 lines of
rules, at most seven columns per relation, twelve functions, four
aggregates, and no queries in files. Table text is untrusted input and
is never evaluated as Ruby.

## 4. Migration if the trial wins

Each remaining table moves in its own change, the hand-written tables
first:

1. **Facts** are rewritten by a one-off converter that reads the table's
   declarations from `awklog -d` and writes each positional fact with its
   column names, its symbols with their colon, and an entry's citations
   and marks in its block. It is kept only in the commit that uses it.
   An extracted table needs no converter: its extractor writes the
   Strata facts from the facts its mapping gives, by the Strata
   declarations, as `layout`'s does (section 6).
2. **Rules** are rewritten by hand, the converter doing the mechanical
   part:

   | awklog | Strata |
   |---|---|
   | `#decl r(a: symbol, b: 0..7) lone per a.` | `relation r(a: symbol, b: 0..7) lone per a.` |
   | `r(X, _, _, W)`, `not r(X, _, _, _)` | `r(a: x, d: w)`, `not r(a: x)` |
   | `h(X) :- body.` | `h(a: x) if body.` |
   | `label :: :- body.` | `forbid label if body.` |
   | a symbol `iob`, a variable `Reg`, a `%` comment | `:iob`, `reg`, a `#` comment |
   | `distinct` | nothing: a restated fact is always a finding |
   | `MO = oct(M, 1)` to report a mask in octal | nothing: the column's interval is declared in octal |
   | a helper relation without a declaration | a declaration |

   Columns named `class` and `hash` are renamed. The layout and cadr runs
   each collapse one restated fact (`awklog -v`); the rewrite removes it.
   For an extracted table it is the `archive` row, which documents.dl
   states too: the Strata copy states the archive it was read from as
   `extracted_from`, which `foreign_archive` compares with
   documents.dl's.
3. **Equivalence.** In the same change a transitional test loads the
   table both ways and requires the loaders' models to be equal, and the
   generated headers stay byte-identical. Every negative case is restated
   as an edit and must draw exactly its finding; a case that drew more
   than its label under awklog is fixed here.
4. The table's awklog path is deleted with the transitional test.

When the last table has moved, `vendor/awklog`, the runner in
`LM::Datalog`, `tests/tools/test_awklog.rb`, the `AWKLOG` build variable
and the engine-mode comparisons (`-D naive`, `-I`) in the rules tests are
deleted, and profile-datalog.md is edited to describe Strata. `AWK` stays
for the unit-test registry.

Two planned items of `TODO.md` change. The shared rules-test harness is
Strata's edit methods with one assertion helper; it is not built on
awklog. The adoption of awklog's named arguments, fact blocks, joined
strings, `matches` and `distinct` is not done: the rewrite gives the
first three in Strata's form, and the others enter only with a table
that needs them. The guards of profile-datalog.md section 7 stay, and
its residual, that no guard proves a new row right, is unchanged.

## 5. The devices port

Strata is vendored at commit `ca3bf784` in `vendor/strata` (its `lib/`,
`LICENSE` and `LANGUAGE.md`; `vendor/strata/README` pins the commit and
the digests, `tests/tools/test_strata.rb` checks them and that the loaded
Strata is the vendored one; `profiles/100/sources.lock` names the
README). The device table lives only in Strata (section 4, steps 1 to
4):

| | Strata |
|---|---|
| facts | `profiles/100/strata/devices.dl`, `strata/documents.dl` |
| rules | `strata/rules/metadata.dl`, `strata/rules/devices.dl` |
| loader | `LM::Devices` (`tools/lib/lm/devices.rb`) |
| negative cases | `tests/tools/test_device_rules.rb`, with the declaration sweeps of `tests/tools/strata_declarations.rb` |

`tests/tools/test_profile_devices.rb` reads the model `LM::Devices`
loads, and `LM::StateLayout` the same files with `state-image`
(section 7). The port was measured against the awklog copy
(`profiles/100/devices.dl` with the awklog `documents.dl`,
`rules/metadata.dl` and `rules/devices.dl`, read by an awklog loader).
The port's equivalence test, which step 4 deletes with that copy,
requires the two loaders' models to be equal, every relation the two
programs share, stated or derived, to hold the same rows, the two
programs to declare the same relations but for those named below, and
the two sets of rules to have the same constraint labels.

**The rewrite.** The facts were converted by a one-off lexical rewrite:
the awklog files already name every argument and put an entry's
citations and marks in its block, so the converter only turned `%`
comments into `#` comments and gave each bare symbol its colon. The
rules were rewritten by hand per the table of section 4, with these
consequences:

* `devs_mask_fits` loses its `MO = oct(M, 1)`: the mask's interval is
  declared as `0..0o37777777777`, and a register's address as
  `0..0o77777777`, so findings and `Strata.dump` print them in octal.
* The helper relations `used_field`, `buffer`, `indexed` and `window`
  are declared.
* What only an extracted table states (`source_kind`, `cited_file`,
  `source`, `cite_line`, `conflicts_with`, the rules that read them and
  the constraint `conflicted`) moves from the metadata rules into
  `strata/rules/extracted.dl`, which the device program does not load.
  An awklog loader needs a list of stated relations to keep a
  hand-maintained table from stating those relations; Strata refuses a facts
  file that states a relation the rules state, derive or do not
  declare, so the split makes the list unnecessary. The model's
  metadata drops the empty `conflicts_with`, the one difference the
  equivalence test allows. The layout port (section 6) exercises
  `extracted.dl`.
* No column is named `class` or `hash`, and the table restates no fact.
* The check that every row of a relation whose first column is `id` has
  its `fact` row stays in the loader, reading the program's
  declarations.

**The gates.** Measured on an Intel Xeon W-3245 (16 cores, 32 threads,
96 GB) under macOS 26.6.2, Ruby 4.0.7, BWK awk 20200816, with one
unrelated process busy on one core; the load average was 3.5 before
the first run and 12 to 16 during the runs. The baseline
of section 2 was measured on Apple silicon, so each awklog figure is
measured again here, the same way. Loads: `hyperfine -N`, 2 warm-up runs
and 10 runs of `ruby -e` requiring the loader and loading the table,
median. Negative suites: `/usr/bin/time -p` on one `ruby` process
running the 60 negative cases (awklog: `test_device_rules.rb` without
its three loader and engine tests), median of three runs; CPU is user
plus system time, the awk processes included. Lines are non-blank,
non-comment lines; "in all" counts every line. The raw runs are kept outside the repository.

| Measure | awklog | Strata | Gate |
|---|---|---|---|
| loader | the awklog `LM::Devices` 88 lines | the Strata loader 49 lines, plus the 9 lines of model classes it shared with the awklog one | reported |
| places the schema names a column | 2: declaration, the loader's column list | 1: the declaration; the loader reads rows as `Data` and lists no columns | met |
| negative tests | 60 tests, 132 lines (201 in the file) | 60 tests, 113 lines (149 in the file) | reported |
| cases the exact assertion exposes | 8 of 60 pass on a label match but draw a second finding | | reported |
| load time | 0.92 s | 0.22 s (Ruby start-up alone 0.10 s) | met |
| negative suite | 3.7 s wall, 39 s CPU, in parallel | 2.4 s wall, 2.4 s CPU, one thread | met |
| rules | `metadata.dl` 128 lines, `devices.dl` 70 | `metadata.dl` 111 and `extracted.dl` 17, `devices.dl` 82 (4 declarations more, and longer lines wrapped) | reported |
| models equal | | equal but for the empty `conflicts_with`, and every shared relation holds the same rows | met |
| `make check-generated` | | byte-identical | met, but see below |
| no case starts a process | 60 processes | 0: each case is an in-memory edit of one database | met |
| each case asserts the exact findings it draws | | 54 of 60 draw one; 6 draw a fixed list of several | met |
| the engine | `LM::Datalog` 105 lines, `awklog.awk` 4,307 (6,469 in all) | Strata `lib/` 2,689 (4,131 in all; the command line, unused here, 181), `LANGUAGE.md` 872, upstream tests 6,049 | reported |

**Cases with more than one finding.** Each Strata case asserts the
complete list of findings of its edited database, so a second finding
fails it. The eight cases the awklog suite passes on a label match while
its edit draws a second finding are the same eight under both engines.
Five are fixed by a narrower edit, and a sixth is narrowed: a digest made longer instead of
shorter (`digest_length` without `digest_hex`), a backwards range on a
register that holds no buffer (`register_backwards` without
`buffer_unreached`), the reserved pad turned into an ordinary field
instead of a field added (`field_unused` without `devs_even`), an
oracle-only entry without its discrepancy (`oracle_usim` without
`disputed`), and an odd address on a register with a last address
(`unibus_aligned` without `unibus_aligned_last`); and a reserved pad of
three words instead of two keeps its block even (`reserved_single`
without `devs_even`). Three draw a second
finding by the rules' design and assert it: `register_overlap` reports a
pair of registers that start together once each way round; a reserved
field of several words is a buffer, so `reserved_single` comes with
`buffer_unreached`; and a bound moved off the only index of a buffer
leaves it unreached (`bound_buffer` with `buffer_unreached`). Three
cases inherited from the awklog suite already list several labels
(a settled entry with marks, six; a derived entry, four; an unproven
entry without a basis, three), because their constraints overlap:
`settled_discrepancy` can never hold without `disputed`, for one. The
gate asks for the exact list a case draws, one finding or several, so
no case passes while drawing a finding it does not name; that holds for
all 60.

**A column's places.** A Strata fact names every column (LANGUAGE.md
R19), as the awklog facts already do, so a column added to a relation is
written in its declaration and in each fact that states it; the gate
counts the schema, not the facts. What the port removes is the loader's
column list: `LM::Devices` reads `Data` rows by member and copies
the metadata relations whole with `to_h`, so a new column reaches the
model without a loader edit.

**`make check-generated`.** No generator reads `LM::Devices`; the
device record in `state_layout.h` comes from the Strata copy, which
`LM::StateLayout` reads with `state-image` (section 7). The headers are
byte-identical, but for `devices` the gate cannot tell the engines
apart; for `layout` it does (section 6).

**What lispm relies on.** Every item of section 3 is in the vendored
Strata and is used by the port except `Strata.dump`, which a
hand-written table does not need. Strata's evaluation skips the
constraints downstream of a relation with a finding (LANGUAGE.md R50),
so a case whose edit makes a value misfit or dangle, or a key repeat,
draws that finding alone, as awklog's run stops at the first
declaration check that fails and reports what fails there. The port found nothing section 3 relies on that Strata
lacks.

## 6. The layout port

The layout table lives only in Strata (section 4, steps 1 to 4):

| | Strata |
|---|---|
| facts | `profiles/100/strata/layout.dl`, which `profiles/100/extract` writes, and `strata/documents.dl` |
| rules | `strata/rules/metadata.dl`, `strata/rules/extracted.dl`, `strata/rules/layout.dl` |
| loader | `LM::Layout` (`tools/lib/lm/layout.rb`), whose reader builds `LM::Layout::Model` from the checked rows |
| negative cases | `tests/tools/test_layout_rules.rb`, with the declaration sweeps of `tests/tools/strata_declarations.rb`; it holds the cases of `strata/rules/extracted.dl` too |

`tools/gen-address-layout`, `tools/gen-objects-table`,
`tools/object-walk`, `test_profile_layout.rb` and the generator tests
read it. The port was measured against the awklog copy
(`profiles/100/layout.dl`, written by the extractor beside the Strata
copy from the same facts, with `rules/metadata.dl` and
`rules/layout.dl`, read by an awklog loader). The port's equivalence
test, which step 4 deletes with that copy, requires the two
loaders' models to be equal, all 109 relations of the awklog program,
stated or derived, to hold the same rows in both, the two programs to
declare the same relations and the two sets of rules to have the same
constraint labels but `extracted_from` and `foreign_archive`.
`LM::StrataTable` (`tools/lib/lm/strata_table.rb`) holds what the two
Strata loaders share: the check that every row with an `id` has its
`fact` row, and the schema the facts writer takes, read from the
program's declarations.

**The rewrite.** The facts are not converted: `profiles/100/extract`
writes `strata/layout.dl` from the facts `LM::Profile::LayoutFacts`
maps, through `LM::Profile::Facts.write` with Strata's syntax (`#` comments, a
symbol's colon, an inner fact without columns of its own written
`name()`), and with each relation's columns, in order and with their
base, taken from the Strata declarations, which `make
check-profile-tables` checks against the release. The rules were
rewritten by hand per the table of section 4:

* The column `hash` of `layout_hash_byte`, `layout_hash_constant` and
  `layout_hash_register` is `page_hash` (LANGUAGE.md
  R14 refuses `hash`).
* The restated fact is the `archive` row, which `documents.dl` states as
  well. The Strata copy states the archive it was read from as
  `extracted_from` (`extracted.dl`), and `foreign_archive` refuses one
  other than documents.dl's, as awklog's `archive one` does; the two
  are the only relation and constraint the Strata program has beyond
  the awklog one.
* An address, a mask and every value the awklog loader reads as
  `Datalog::Octal` is declared with an octal interval, so the Strata facts
  and findings print it in octal, as the awklog facts do.
* An expression is never an atom's term, so `layout_area(number: k - 1)`
  is written with an assigned variable, as the awklog rules do.
* What only an extracted table states comes from `extracted.dl`, which
  this program loads: the port exercises its rules.

**The gates.** Measured as section 5's were, on the same Intel Xeon
W-3245 under macOS 26.6.2 and Ruby 4.0.7, with another job running: the
load average was 9.4 before the load runs and rose to 40 during the
negative suites. Loads: `hyperfine -N`, 2 warm-up runs and 10 runs,
median; Ruby start-up alone is 0.07 s. Negative suites: `/usr/bin/time
-p`, each whole file in one `ruby` process (the awklog file runs its
cases in parallel), median of three runs; CPU is user plus system time,
the awk processes included. The raw runs are kept outside the repository.

| Measure | awklog | Strata | Gate |
|---|---|---|---|
| loader | `LM::Layout` 291 lines: model classes 55, reader 161, column lists and load 73 | the Strata load 21 lines, with `LM::StrataTable` 25 shared with devices, reusing the model classes and reader | reported |
| places the schema names a column | 2: the `#decl` and `LM::Layout::TABLE`, which the awklog loader and the facts writer read | 1: the declaration in `strata/rules/layout.dl`, which the writer reads; the loader lists no column | met |
| negative tests | 112 cases in 115 tests, 384 lines (594 in the file) | 114 cases (the same 112, and `foreign_archive` and `conflicted`, which no case covered), 354 lines (579), plus the 15 lines of `tests/tools/strata_findings.rb` shared with devices | reported |
| cases the exact assertion exposes | 19 of 112 pass on a label match while their edit, restated, draws another constraint's finding; 3 more draw their own several times | | reported |
| load time | 0.89 s | 0.30 s | met |
| negative suite | 11.1 s wall, 125 s CPU, in parallel | 4.3 s wall, 4.3 s CPU, one thread | met |
| rules | `layout.dl` 299 lines | `layout.dl` 338 (named columns make longer lines, wrapped) | reported |
| models equal | | equal, and all 109 relations the programs share hold the same rows | met |
| `make check-generated` | | byte-identical, with two headers generated from the Strata copy | met |
| no case starts a process | 115 awklog runs for the 112 cases (the three conflict cases load twice) | 0 | met |
| each case asserts the exact findings it draws | | 97 of 114 draw one; 17 draw a fixed list of several | met |

The loader's 291 lines include the model's classes and the reader that
builds it from rows; the Strata path keeps both and drops the column
lists (`TABLE` and the lists of stated and documents relations) and the
awklog load. The reader still names the exported metadata relations by
`LM::Layout::EXPORTED`, a list of names. `LM::Profile::LayoutFacts`,
which the baseline of section 2 counts beside the loader, is the
extractor's mapping of its sections to facts, unchanged by the port.

**Cases with more than one finding.** Of the 22 cases whose edit draws
more than its label, five are narrowed to one finding: a shorter
virtual page field keeps its value and microcode counterpart in step
(`virtual_page_field` without `byte_value` and `microcode_size`); an
area made dynamic loses its place too (`area_fixed` without
`area_placed`); a last fixed area shortened or padded moves the dynamic
origin with it, onto a quantum (`area_last_short` and
`area_last_padding` without `area_dynamic`); and a window's ASSIGN goes
with the part that held it (`window_no_internal` without `held`). Two
are narrowed the same way and keep the findings the rules imply: a
window without its microcode ASSIGN is unrouted, as is the window that
shares its address (`window_internal_alone` with two
`window_unrouted`), and with no window routed, every window is
unrouted and the lowest direct form names no ASSIGN (`windows_routed`
with four `window_unrouted` and `lowest_direct_form`). Twelve assert
what the rules imply: the page size sizes every page count
(`page_size` with `page_size_constant`, `pht_cold_load`, `ppd_frames`,
`ppd_memory`); `PAGE-SIZE` sizes every fixed area (`page_size_constant`
with 31 `area_pages` and `area_last_short`); `mapped_bits` sizes the
page count, the virtual page field and the windows' internal addresses
(`mapped_bits` with `page_count`, `virtual_page_field`, three
`window_internal` and `lowest_direct`); the routed windows lie below the
pointer's top (`mapped_below_pointer` with three `window_in_pointer`);
a fixed area is placed (`area_not_fixed` with `area_unplaced`); a moved
area is no longer followed (`area_first` and `area_pages` with
`area_follows`); a field in word 3 numbers a third word (`pht_word`
with `pht_words`); an unrouted window moved anywhere leaves the routed
addresses (`window_aligned`, `window_above_mapped` and
`window_in_pointer` with `window_unrouted`); and the lowest direct
value is also its form's ASSIGN's (`lowest_direct` with
`lowest_direct_form`). Three draw their own label several times, one
finding per binding: a delta of 2 puts 13 codes off it
(`sys_com_code`), a moved area leaves a gap on each side
(`area_follows`), and two windows at one address are a pair each way
round (`window_shared`). Every declaration case draws its one
`Missing`, `Duplicate`, `Misfit` or `Dangling` finding, as R50 makes
it.

**`make check-generated`.** Two generators read the Strata copy, and
both headers are byte-identical, so here the gate tells the engines
apart: a model that differed in anything the headers use would change
them.

**What lispm relies on.** The port uses every item of section 3 but
`Strata.dump`. Its facts writer is lispm's own, because `Strata.dump`
writes each relation's rows sorted, one per line (R61): a table written
by it would lose its sections, their comments and each entry's block of
citations and marks, which the extractor's writer keeps. Nothing the
port needs is missing from Strata.

## 7. The migrated tables

Every Datalog table has moved (section 4, steps 1 to 4) and lives only in
Strata: its facts and rules are under `profiles/100/strata/`, its
loader reads checked rows and lists no column, its negative cases are
in-memory edits asserting the exact findings, and its awklog files,
column lists and transitional test are deleted. The trial's two tables
are reported in sections 5 and 6, and their step 4 below the table; the
others here. The measures are taken as
in sections 5 and 6 on one machine, the awklog side at the change's
base: a load is the median of three runs, a suite one run.

| Table | Models and headers | Negative cases | Load | Negative suite |
|---|---|---|---|---|
| `cadr` | equal (but the empty `conflicts_with`), and the same rows in every relation both programs declare; `cadr_table.h`, `alu_table.h`, `cadr_alu_vectors.h` and `H12-census.md` byte-identical | 101 cases, 82 drawing one finding and 19 a fixed list of several | 2.2 s -> 0.40 s | 17.9 s wall, 244 s CPU -> 8.8 s, 8.8 s |
| `keyboard` | both engines give every relation of the program, stated or derived, the same rows; the same constraint labels but `conflicted` and the same relations but the extracted ones; declarations and constraint bodies compared by reading; the entries of `web/cadet-keys.ts` byte-identical, its comment naming the new source | 29: every constraint, `lone per` key and interval of `strata/rules/keyboard.dl`, two references and `cited`; 28 draw one finding, `cadet_single` two (Repeat shares the Shift keys' bit with each); a press word of another key carries its release word, and a shifting key without a partner keeps a meaning as a named key, so that neither edit breaks a second check | `tools/gen-keymap` 0.55 s -> 0.18 s | `test_profile_keyboard.rb` 3.4 s wall, 3.2 s CPU -> 0.41 s, 0.40 s |
| `state-image` | equal, and the same rows in all 81 relations both programs declare, the four helper relations the awklog rules leave undeclared declared for the comparison; `state_layout.h` byte-identical | 67 cases, 64 drawing one finding and 3 a fixed list of two | 1.21 s -> 0.28 s | 24.6 s wall, 23.3 s CPU -> 0.90 s, 0.89 s |
| `word` | equal, and the same rows in every relation both programs declare; `word_table.h` and `profile_id.h` byte-identical | 66: every constraint, and every `lone` key and interval bound of the relations the facts state; 60 draw one finding and 6 a fixed list of several | 0.47 s -> 0.10 s | 2.2 s wall, 23 s CPU -> 1.5 s, 1.5 s |
| `disk` | equal, and the same rows in every relation both programs declare; the same relations and constraint labels but `extracted_from` and `foreign_archive`; `disk_layout.h` byte-identical | 172: every constraint, every `lone` or `one` key and domain column of the relations the facts state, and an interval bound of each; 155 edits draw one finding and 14 a fixed list of several | 2.08 s -> 0.24 s | 13.4 s wall, 251 s CPU -> 2.7 s, 2.7 s |
| `isa` | equal, and the same rows in all 141 relations both programs declare (all but `extracted_from`), and the same constraint labels but `foreign_archive`; `decode_tables.h` and `frequency.txt` byte-identical, `catalog.json` but its input record | 136 cases: 61 drawing one finding, 7 their own label once per binding, 66 a fixed list of several, 2 declarations; and 346 edits, one per declaration check, each drawing exactly its finding | 1.21 s -> 0.38 s | 19.1 s wall, 184 s CPU -> 11.2 s, 11.2 s |
| `objects` | equal, and the same rows in every relation both programs declare (all but `extracted_from`), and the same constraint labels but `foreign_archive`; `objects_table.h` byte-identical, its text naming the old source | 62 cases: 53 drawing one finding, 6 their own label once per binding, 3 a fixed list of several; and 119 edits, one per declaration check, each drawing exactly its finding | 0.72 s -> 0.25 s | 3.2 s wall, 39 s CPU -> 3.3 s, 3.3 s |
| `fef` | equal, and the same rows in every relation both programs declare (all but `extracted_from`), and the same constraint labels but `foreign_archive`; `fef_layout.h` and `address_layout.h` byte-identical | 112 cases: 87 drawing one finding, 5 their own label once per binding, 19 a fixed list of several, each with the rule that implies the rest, 1 the table's none; and 261 edits, one per declaration check, each drawing exactly its finding | 0.97 s -> 0.19 s | 24.6 s wall, 149 s CPU -> 5.8 s, 5.8 s |

**`devices` and `layout`, step 4.** Their awklog facts, rules and
loaders, their awklog negative suites and their equivalence tests are
deleted, and with them the awklog `documents.dl` and
`rules/metadata.dl`, which no table reads. `LM::Devices` and
`LM::Layout` are the Strata loaders; the extractor writes only
`strata/layout.dl`. The awklog suite of the metadata rules only an
extracted table exercises (20 cases) is restated in
`test_layout_rules.rb`: ten as edits of the layout table that each draw
exactly their findings (a short digest both `digest_length` and
`digest_hex`, with a long one added that draws `digest_length` alone),
two by the `foreign_archive` and `conflicted`
cases already there, seven by the declaration sweeps (a citation of a
file without a digest or of line 0, a file with two digests, a source
kind outside the vocabulary, two sources of one id, a mark naming no
fact), and the loading case by the table's own load.
`tests/tools/strata_declarations.rb` holds the four declaration sweeps
these suites and `test_fef_rules.rb` include, with a check that each
sweep's base draws no finding: 123 edits over the 39 relations the device and
documents facts state, and 247 over the 51 relations of `layout.dl` and
`extracted.dl` the layout facts state, each drawing exactly its
finding. The device suite also requires every constraint of
`metadata.dl` and `devices.dl` to be named by a case, as the layout
suite does for its own.

**`cadr`.** The facts are the one-off converter's output (section 4:
comments, symbols with their colon, the column `class` named
`instruction_class`); the restated fact the awklog run collapsed is the
`archive` row, which `strata/documents.dl` states, so `strata/cadr.dl`
does not. `strata/rules/cadr.dl` is the hand rewrite, label for label;
`diagnostic_interface` binds no variable over the spy registers, so it
draws one finding as awklog's `_` did. `LM::Cadr` keeps its model and
reader and reads every relation's rows by name; the metadata relations
it and `LM::Devices` hold are `LM::StrataTable::METADATA`.

Of the cases, 24 draw more than their label when restated:

* six are narrowed to one finding: a field past a shortened word, with
  the control store shortened too; a layout and the bus space overrunning
  their end rather than stopping short; a list entry moved past the end;
  a bit field removed with its meaning; the bit fields after a removed
  one renumbered;
* two are narrowed to their own label once per binding: both halves of a
  share removed, and CALL given BRANCH's bits with its code;
* eight assert what the rules imply: a range removed from the end of the
  bus space, a derived entry, an overlapping or a reversed bit field, a
  memory without words, a class code past two bits, a field wider than
  16 bits, an ALU function without a code;
* seven draw their own label once per binding: pairs that clash both
  ways, and one finding per code or class;
* one, an ALU function given another's code, is replaced by an edit that
  removes the last ALU function with its rows and draws `alu_codes`
  alone.

A case is added for a word wider than 53 bits, which no case covered;
`include/lm/cadr.h`'s 64-bit word mask relies on the bound.

**`state-image`.** The facts are the one-off converter's output
(comments, symbols with their colon); the awklog facts already named
their columns, and no fact is restated. `strata/rules/state-image.dl` is
the hand rewrite, label for label, checked in one program with the
device table, whose `devs` relations the model reads. `mask_fits`
shifts by the field's whole width and binds no variable to print the
mask, whose interval is written in octal and bounds it to 53 bits.
`LM::StateLayout` builds its model from each row's `to_h` with every
symbol as its name, the values its readers take.

24 cases are the awklog cases as edits. Three of those edits are chosen
to draw exactly what the case names: two fields overlap through a second
element rather than a widened type, which would be misaligned too; the
byte string without its byte count is the last field of its layout, so
no member goes missing at byte 0; and the layout that contains itself
asserts `fills` with `no_cycle`, since the member that holds it extends
it. The other 43 cover each declaration check an edit can reach; two of
them, a field with two sizes and two members of one name, draw the
declaration's finding with the constraint that does not read the
relation. A facts file holding an undeclared relation, a fact without a
column or a derived row is refused when the database is built
(`Strata::ProgramError`), and one holding a rule when it is parsed
(`Strata::ParseError`), not with a finding.
**`word`.** The extractor writes `strata/word.dl` from the facts it
wrote for awklog (section 4, step 1), with the columns of
`strata/rules/word.dl`; the archive it was read from is
`extracted_from`. `named_value`'s value, an `integer` column under
awklog, is declared as a C int literal in octal (INT32_MIN left out),
which `word_table.h` holds it as and which prints a PPSS in octal as
before. `LM::Word` keeps its
model and reader. The extractor refuses a table with facts and no
Strata loader.

Of the 43 cases, 19 are restated with another edit or with more than
their label:

* fourteen take an edit that draws one finding: an entry moved to a list of
  another kind, or past a gap, is the last of its list; a list the facts
  lack goes with its entries; an emptied list loses only its own
  entries; a code that overflows its field, and an
  assignment of a list that is no enumeration, are added rather than
  moved; a byte specifier made empty, wider than the word or
  overlapping is one outside the word fields, or keeps the word tiled;
  the narrower fixnum is a wider one;
* one draws its own label once per binding: a shift of 20 overflows each
  array type code from 16;
* four assert what the rules imply: a negative PPSS also has a size
  below 1; a narrowed CDR-code field no longer holds codes 2 and 3; the
  pointer field moved off bit 0 leaves the bit uncovered, narrows the
  fixnum and lies above three header fields; an unverified fixnum no
  longer rests on the fields it is derived from.

Twenty-three cases are added for declaration checks no case covered:
both bounds of each interval of `enumerated`, `assign_values`,
`named_value`, `array_type_entry` and `fixnum` that no case reached (a
named value of INT32_MIN among them, which `word_table.h` cannot
write); a second row for each `lone` key of `enumerated`,
`assign_values`, `named_value`, `array_type_entry`, `array_type_value`
and `fixnum`; an array type value of no entry; and an id stated in two
relations.

**`isa`.** There is no converter: `LM::Profile::IsaFacts` maps the
extracted record and profiles/100/extract writes it as strata/isa.dl
alone, with the columns strata/rules/isa.dl declares, stating the archive
as `extracted_from`. strata/rules/isa.dl is the hand rewrite, label for
label; a constraint names a column only to join or compare it, so each
draws one finding per binding of those. `LM::Isa` builds its reader's
relations from each row's `to_h`. `catalog.json` records each input with
its digest, so it names strata/isa.dl and that file's digest; its rows
are unchanged.

All 132 awklog cases are restated as edits; 73 of them drew more than
their label, and each asserts the fixed list the rules imply rather
than a narrowed edit. Four tests cover each declaration check by
construction: every interval of a stated relation refuses a value one
past either end, every domain column a value of no row, every lone key a
second row, and every relation of one row none and two.
