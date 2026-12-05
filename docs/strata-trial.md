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
(`tools/lib/lm/datalog.rb`). Every claim here about Strata's speed or
size is **provisional** until the trial has run. If the trial loses or cannot answer,
awklog stays the engine and nothing else changes.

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
* a column named three times: in the facts, in the `#decl` and in the
  loader's column list;
* negative tests that edit facts as text and spawn a process per case
  (the device table's 61 cases take 58 s of CPU);
* violations that are text on standard error, so that `assert_violates`
  matches a label and a case whose edit also breaks something else
  still passes.

## 2. The gates that decide it

The baselines are in profile-datalog.md section 10 ("Each conversion,
measured") and section 8 (the negative suite's time).

| Measure | Baseline | Counted how |
|---|---|---|
| loader | `LM::Devices` 90 code lines; `LM::Layout` 290 and `LM::Profile::LayoutFacts` 352 | non-blank, non-comment lines |
| places a column is named | 3 (facts, declaration, loader) | one column added to each table |
| negative tests | devices 61 tests, about 190 lines; layout 115 tests, 382 lines | the same cases, restated |
| cases the exact assertion exposes | unknown | cases that pass on a label match but draw a second finding |
| load time | 0.65 s and 0.66 s | one load of the table, Ruby start-up counted on both sides alike |
| negative suite | devices: 7 s wall in parallel, 58 s of CPU | wall and CPU, one process |
| rules | `rules/metadata.dl` 104 lines, `rules/devices.dl` 70, `rules/layout.dl` 299 | lines after the rewrite |
| the engine | `LM::Datalog` 167 lines and the vendored awklog | lines of Strata, of its reference and of its tests |

the trial wins if all of these hold:

* the ported loaders' models equal today's;
* `make check-generated` leaves every header byte-identical;
* each column is named once;
* no negative test case starts a process: each is an in-memory edit
  plus a one-element pattern over all findings, and draws exactly its
  finding;
* neither the loads nor the negative suites are slower than the
  baseline.

The engine's size is reported beside the gates and is not one of them.
If the trial loses or cannot answer, the two ported tables are discarded and
the shared rules-test harness of `TODO.md` is built on awklog as written
there.

## 3. What lispm relies on from Strata

lispm vendors Strata at a pinned commit, with digests, as it vendors
awklog (`vendor/awklog/README` and `tests/tools/test_awklog.rb` show the
pattern). The interface lispm relies on:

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
README). The device table exists in both languages until the trial
decides:

| | awklog | Strata |
|---|---|---|
| facts | `profiles/100/devices.dl`, `documents.dl` | `profiles/100/strata/devices.dl`, `strata/documents.dl` |
| rules | `rules/metadata.dl`, `rules/devices.dl` | `strata/rules/metadata.dl`, `strata/rules/extracted.dl`, `strata/rules/devices.dl` |
| loader | `LM::Devices` (`tools/lib/lm/devices.rb`) | `LM::StrataDevices` (`tools/lib/lm/strata_devices.rb`), building the same `LM::Devices::Model` |
| negative cases | `tests/tools/test_device_rules.rb` | `tests/tools/test_strata_device_rules.rb` |

The awklog path stays the one `LM::StateLayout` and
`tests/tools/test_profile_devices.rb` read. The transitional test,
`tests/tools/test_strata_devices.rb`, requires the two loaders' models
to be equal, every relation the two programs share, stated or derived,
to hold the same rows, so the two copies of the facts cannot drift
apart in what the model leaves out (the device record, a register's
prose), the two programs to declare the same relations but for those
named below, and the two sets of rules to have the same constraint
labels. It does not compare a constraint's body: a constraint changed
in one copy of the rules and not the other goes unseen.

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
  The awklog loader keeps a hand-maintained table from stating those
  relations with its list of stated relations; Strata refuses a facts
  file that states a relation the rules state, derive or do not
  declare, so the split makes the list unnecessary. The model's
  metadata drops the empty `conflicts_with`, the one difference the
  equivalence test allows. `extracted.dl` is built in that test, but no
  table exercises its rules until `layout` is ported.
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
| loader | `LM::Devices` 88 lines | `LM::StrataDevices` 49 lines, plus the 9 lines of model classes it shares with `LM::Devices` | reported |
| places a column is named | 3: facts, declaration, the loader's column list | 2: facts, declaration; the loader reads rows as `Data` and lists no columns | not met as written: see below |
| negative tests | 60 tests, 132 lines (201 in the file) | 60 tests, 113 lines (149 in the file) | reported |
| cases the exact assertion exposes | 8 of 60 pass on a label match but draw a second finding | | reported |
| load time | 0.92 s | 0.22 s (Ruby start-up alone 0.10 s) | met |
| negative suite | 3.7 s wall, 39 s CPU, in parallel | 2.4 s wall, 2.4 s CPU, one thread | met |
| rules | `metadata.dl` 128 lines, `devices.dl` 70 | `metadata.dl` 111 and `extracted.dl` 17, `devices.dl` 82 (4 declarations more, and longer lines wrapped) | reported |
| models equal | | equal but for the empty `conflicts_with`, and every shared relation holds the same rows | met |
| `make check-generated` | | byte-identical | met, but see below |
| no case starts a process | 60 processes | 0: each case is an in-memory edit of one database | met |
| each case draws exactly its finding | | 54 of 60; 6 draw a fixed list of several | not met as written: see below |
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
`settled_discrepancy` can never hold without `disputed`, for one. A
one-element pattern for every case would take changing those
constraints, which is the owner's decision; the property the gate
protects, that no case passes while drawing an unexpected finding,
holds for all 60.

**A column's places.** A Strata fact names every column (LANGUAGE.md
R19), as the awklog facts already do, so a column added to a relation is
written in its declaration and in each fact that states it. What the
port removes is the loader's column list: `LM::StrataDevices` reads
`Data` rows by member and copies the metadata relations whole with
`to_h`, so a new column reaches the model without a loader edit. Read
as "the schema is written once", the gate is met; read as counting the
facts, it is 2, not 1.

**`make check-generated`.** No generator reads `LM::Devices`:
`LM::StateLayout` reads the awklog copy of the device table with
`state-image.dl` in one run, and that run is not ported. The headers
are byte-identical, but for `devices` the gate cannot tell the engines
apart; it does when a table a generator reads is ported (`layout`, or
`state-image` with the device table).

**What lispm relies on.** Every item of section 3 is in the vendored
Strata and is used by the port except `Strata.dump`, which a
hand-written table does not need. Strata's evaluation skips the
constraints downstream of a relation with a finding (LANGUAGE.md R50),
so a case whose edit makes a value misfit or dangle, or a key repeat,
draws that finding alone, as awklog's run stops at the first
declaration check that fails and reports what fails there. The port found nothing section 3 relies on that Strata
lacks.

All figures for `layout`, and the decision, remain **provisional**
until the `layout` port runs.
