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
