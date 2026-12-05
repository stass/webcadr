# Strata: a Datalog engine in Ruby

Strata is a stratified Datalog engine written in Ruby and run in the
process that uses it. It has its own small language, designed so that a
row is the same thing in a rules file and in Ruby: a set of named, typed
columns. It checks and serves the profile tables
([profile tables as Datalog facts](profile-datalog.md)) and is written to
stand alone, so it can later be published as a gem.

The engine is named Strata (section 13). Everything this document says
about Strata's own speed and size is **provisional** until experiment E1
(section 10) has run; each such value says so, and says what happens if
E1 does not confirm it.

## 1. The problem and its evidence

The profile tables are Datalog facts checked by awklog, an interpreter in
portable AWK that the Ruby loaders run as a subprocess
(`tools/lib/lm/datalog.rb`; profile-datalog.md section 4). The checking is
good: every violating row is reported, labelled. The cost is at the seam
between the two languages:

* **A process and a text export per load.** Each loader call runs awk and
  parses a tsv export: 0.37 s to 2.2 s per table (profile-datalog.md
  section 10).
* **Every column is named three times**: in the facts, in the `#decl`, and
  in the loader's column list (`COLUMNS`, `TABLE`, `METADATA` and `STATED`
  in `tools/lib/lm/devices.rb`, `layout.rb`, `cadr.rb`; about 70 lines in
  the layout loader).
* **Negative tests edit facts as text and spawn a process per case.** Most
  of `tests/tools/test_*_rules.rb` have their own fact editor (fef and isa
  share `tests/tools/fact_editor.rb`). The device
  table's 61 cases take 58 s of CPU (profile-datalog.md section 8).
* **Violations are text on standard error.** `assert_violates` matches a
  label in the message, so a case whose edit also breaks something else
  still passes (`TODO.md`, "Profile extractors").
* **Facts are positional.** A `register` fact has nine unnamed columns,
  and a rule that reads two of them writes seven `_`.

The work itself is small. One awklog run per table, with `documents.dl`
and `rules/metadata.dl`, under BWK awk 20200816 on the development
machine (`awklog -v`):

| Table | Facts | Rules | Constraints | Declarations | Derived rows | Cells | Steps | Wall |
|---|---|---|---|---|---|---|---|---|
| `devices` | 1,084 | 33 | 56 | 60 | 1,095 | 6,235 | 20,107 | 0.73 s |
| `layout` | 970 | 71 | 115 | 109 | 1,131 | 6,914 | 17,024 | 0.66 s |
| `cadr` | 2,462 | 45 | 117 | 89 | 3,380 | 17,760 | 68,329 | 2.01 s |

A step is one candidate row a join examines; a cell is one stored row or
index key. The whole profile is 7,610 facts, 503 declarations, 607
constraints (all labelled), 351 negations and about 2,500 lines of rules.
The rules use little of awklog's language: twelve functions (`substr`
29 times, `shl` 16, `length` 13, then `cat`, `shr`, `lower`, `index`,
`upper`, `oct`, `band`, and `min` and `max` of two values) and four
aggregates (`count`, `max`, `sum`,
`min`); no query inside a file, no unlabelled constraint and no
undeclared stated relation.

## 2. Goals and non-goals

Goals:

1. Remove each cost of section 1: a loader reads checked rows as Ruby
   values in its own process; a column is named once; a negative test is
   an in-memory edit of one row and an assertion on the exact list of
   findings; a finding is a value.
2. The language fits in one reference document, and every rule of that
   document has a test.
3. Tables are untrusted input (CLAUDE.md): every run is bounded, and no
   text in a table is ever evaluated as Ruby.

Non-goals:

* **Compatibility with awklog or any other Datalog.** Strata keeps what
  serves the tables (stratified negation, typed declarations with `one`,
  `lone` and `some per`, labelled constraints, aggregates, exact
  integers) and drops the rest. Files are not interchangeable.
* A builder DSL for rules (section 5.7), and host functions: a rule
  cannot call Ruby. A check that needs Ruby runs in Ruby on the checked
  model, as the checks against `io.json` and the state contract do.
* Incremental maintenance of derived rows. An edited database evaluates
  again what reads the edit and shares the rest (section 6.2).
* Floating point, compound terms, optional columns (an optional
  attribute is a relation of its own: absent means no row), and scale
  beyond tens of thousands of facts and hundreds of rules.

## 3. The central construction

Two decisions carry the design.

**A relation is declared once, and its row is one thing everywhere.** A
declaration names the relation's columns and their types. From it the
engine produces a row class, a Ruby `Data` with those columns as members.
A fact in a file, a row a rule derives, a row a loader reads, a row a
test edits and a row a finding quotes are all instances of it:

```
register(id: :reg_mouse_y, device: :iob, name: :mouse_y, address: 0o764104, width: 16).
```

```ruby
Register.new(id: :reg_mouse_y, device: :iob, name: :mouse_y, address: 0o764104, width: 16)
```

Values are written as Ruby writes them, and columns are always named.
There are no positional arguments, no relations without a declaration and
no two relations of one name.

**A database is an immutable value, and everything else is a function of
it.** A program (declarations, rules, constraints) plus a set of stated
rows is a database. Its derived rows and its findings are computed from
it and from nothing else. An edit returns a new database.

| Requirement | How it follows |
|---|---|
| a column named once | the declaration is the schema, the row class and the loader's column list |
| no export to parse | rows are Ruby values in the same process |
| negative tests | `db.replace(row, row.with(width: 0))` is a new database; the base is untouched and shared |
| structured findings | a finding holds the rows that break a check, as row values |
| total static typing | every relation is declared, so every variable has a type before anything runs; comparing a symbol with an integer is an error in the program, not a runtime surprise |
| no warnings, no strictness flags | a misspelt relation or column is an unknown name, which is an error; there is no "undefined relation is empty" case to warn about |
| negation needs no wildcard rule | an atom names only the columns it reads, so `not register_io(register: id)` means "no row with this register" |

## 4. The language

The full reference is a document of its own beside the library (section
12), written before the engine; this section states the shape. A program
is a sequence of statements, each ended by `.` (a block by `}`); `#`
starts a comment. The reserved words are `if`, `not` and `mod`;
`relation` and `forbid` begin a declaration or a constraint only at the
start of a statement and followed by a name, and are ordinary names
anywhere else, since five tables have a column called `relation`. The
example is cut down from the device table's rules.

```
relation bus(name: symbol).
bus(name: :xbus).
bus(name: :unibus).

relation device(name: symbol, bus: bus).
relation register(id: symbol, device: device, name: symbol,
                  address: 0o0..0o77777777, width: 1..32) lone per id.
relation register_last(register: register, address: 0o0..0o77777777)
    lone per register.
relation register_range(register: register, first: integer, last: integer)
    one per register.
relation devs_field(device: device, ordinal: 0..255, count: 1..65536)
    lone per (device, ordinal).

register_range(register: id, first: address, last: address) if
    register(id:, address:), not register_last(register: id).
register_range(register: id, first:, last:) if
    register(id:, address: first), register_last(register: id, address: last).

forbid register_backwards if
    register_range(register:, first:, last:), last < first.
forbid devs_odd if
    device(name:), words = sum(count) { devs_field(device: name, count:) },
    words mod 2 != 0.
```

**Declarations.** `relation name(column: type, ...) clauses.` A type is
`integer`, an interval `lo..hi`, `symbol`, `string`, or the name of a
relation, a domain: the column then holds only values of that relation's
first column. `lone per C` allows at most one row for each value of the
columns `C` (a key); `some per c` requires a row for each value of column
`c`'s domain; `one per c` is both; without `per` a clause bounds the
whole relation. Every relation a program names is declared exactly once.

**Values.** A symbol is `:name`; a string is `"text"`, valid UTF-8, with
adjacent literals joined so prose can span lines; an integer is decimal,
`0x`, `0o` or `0b`, exact, of magnitude below 2^64 (section 13, decision
2). There is no null.

**Atoms and facts.** An atom is `relation(column: term, ...)`, a term
being a constant or a variable (a lowercase name). `column:` alone is
short for `column: column`, a variable named like the column, as in a
Ruby pattern. A column left out matches any value. A fact is an atom with
a constant for every column; stated twice, it is a finding. A fact
followed by `{ ... }` in place of its `.` heads a block: each fact inside
takes the head's first column value as its own first column, so an
entry's citations and marks stand under it without repeating its id.

**Rules and constraints.** `head if body.` derives rows; `forbid label
if body.` states that the body never holds, under a label unique in the
program. A body is a comma-separated list of atoms, negated atoms (`not
atom`), comparisons (`=`, `!=`, `<`, `<=`, `>`, `>=`) over expressions,
and aggregates. `x = expression` binds `x` when nothing else does. A head
argument may be an expression. Recursion is allowed; relations are sets.
A variable that occurs once in a rule is an error, since the usual cause
is a misspelt join variable that makes a silent cross product; in a
`forbid` or a query it is a column of the report or the answer.

**Expressions** are typed: integer arithmetic (`+ - * / mod`, division
truncating), the bit functions `band shl shr` on non-negative integers,
`min` and `max` of two values of one base type, and the text functions
`length cat substr index lower upper`, which count characters; `cat`
joins one or more strings. A function enters the language only with a
table that needs it, so the catalogue holds exactly what the tables call;
the two uses of awklog's `oct` report a mask in octal, which a column
declared with an octal interval does instead (section 5.7).

**Aggregates.** `v = count { body }`, `v = sum(x) { body }`, `min(x)`,
`max(x)`. A variable that also occurs outside the braces is shared and
groups the fold. A fold runs over the body's solutions, one per
combination of matched rows, not over the distinct values of `x`, so two
fields with equal counts both add.

**Semantics.**

* *Safety and typing.* Every variable is bound by a positive atom or an
  assignment, and takes the base type (integer, symbol or string) of the
  columns that bind it. Two base types on one variable, or in one
  comparison or function, are an error in the program. Intervals and
  domains are checked on rows, stated and derived.
* *Stratification.* A relation is complete before anything negates it or
  folds over it; one that depends on itself through `not` or an aggregate
  is an error.
* *Order.* Integers order numerically, symbols and strings by code
  point; a relation's rows order by their columns in declaration order.
  The order of statements and of body literals never changes a run's
  rows.
* *Failure.* Division by zero, a result outside the integer range, a
  bit function given a negative operand and a string longer than 65,536
  bytes are failures (section 6.3). Literals that cannot fail run before
  those that can, so a guard such as `d != 0` protects `n / d` wherever
  it is written.

**What a file may hold.** The caller gives each source a role. A *rules*
source holds declarations, rules, constraints and facts (closed
vocabularies, base cases of recursion). A *facts* source is parsed with
the fact grammar alone and may state only relations that no rules source
states or derives. So no facts source can add a row to a relation the
rules define, which could switch a constraint off unseen, and no
per-table list of relations is needed. No facts file of the profile
states a relation a rules file defines, so every table passes as written.

## 5. The Ruby interface

The examples use the device table. The interface is plain objects and
keyword arguments; there is no block DSL and no `method_missing`.

### 5.1 Programs, databases, models

```ruby
program = Strata.program(files: ["rules/metadata.dl", "rules/devices.dl"])
db      = program.database(files: ["documents.dl", "devices.dl"])
report  = db.check     # => Strata::Report: findings, skipped; never raises for bad facts
model   = db.check!    # => Strata::Model, or raises Strata::Rejected with the findings
```

| Object | Is | Built by |
|---|---|---|
| `Program` | declarations, rules and constraints: parsed, typed, stratified and planned, once | `Strata.program(files:, text:, statements:)` |
| `Database` | a program and a set of stated rows | `program.database(files:, text:, rows:)` |
| `Report` | the findings of a database, and the names of what they caused to be skipped | `db.check` |
| `Model` | every relation of a database that has no findings | `db.check!` |

All four are immutable. A model exists only for a database without
findings, so a loader never reads partly checked rows.

### 5.2 Rows

`program[:register]` is the relation (its columns, types, clauses and
source location), and `program[:register].row` its row class.

```ruby
Register = program[:register].row
row = Register.new(id: :reg_mouse_y, device: :iob, name: :mouse_y, address: 0o764104, width: 16)
row.width                     # => 16
row.with(width: 8)            # Data#with: a new row
row in { device: :iob }       # pattern matching, as for any Data
Register.relation.columns     # the declaration, from the class
```

A row class is `Data.define` over the column names. This is the one
place the engine generates methods, and they are ordinary members
(`respond_to?` holds, `members` lists them). Two rules keep a row a
well-behaved Ruby object:

* A column named after a public method that Ruby itself gives every
  `Data` (`class`, `hash`, `with`, `to_h`), or beginning with
  `initialize`, is refused at the declaration. `Data.define(:hash)`
  otherwise builds a class whose rows silently break `Hash` and `Set`,
  and `Data.define(:initialize)` one whose rows cannot be built. The
  test asks the running Ruby, not a list: a method counts when `Data`,
  `Object`, `Kernel` or `BasicObject` owns it and its source location is
  none or `<internal:...>`, so one a library adds
  (`to_json`, `pretty_inspect`) does not, and the answer does not depend
  on what else the process has required. The profile has eight such
  columns (`class` in five
  `cadr` relations, `hash` in three `layout` relations).
* A row's values are checked to be Datalog values when it is built: an
  `Integer` in range, a `Symbol` the language can spell, a UTF-8
  `String`. `nil`, a `Float` or a missing column raises
  `Strata::ValueError`. Whether a value fits its column's declared type
  is a finding instead (section 5.5), so a test can build a bad row on
  purpose.

### 5.3 Reading

```ruby
model.rows(:register)                       # Enumerator of rows, in the relation's order
model.rows(:register, device: :iob)         # rows whose columns equal these values
model.fetch(:register, id: :reg_tv_mode)    # exactly one row, else Strata::RowError
model.find(:register, id: :reg_nope)        # one row, or nil when absent
```

`rows` returns an `Enumerator`, so `map`, `group_by`, `to_h` and `lazy`
apply, and the rows come in the relation's order, so nothing a loader
builds depends on evaluation order. A `Database` answers the same methods
for the relations it states, without evaluating anything; that is how a
test finds the row it edits.

### 5.4 Queries

A query is a rule body, given as text, with values bound by keyword:

```ruby
model.query("register(id:, width: w), w > min, not register_io(register: id)", min: 8)
     .map { [_1.id, _1.w] }
```

It returns an `Enumerator` of `Data` whose members are the query's
variables in order of first appearance. A keyword argument binds the
variable of that name to a Ruby value, so a value never enters a query as
text and cannot change what the query means. A query is parsed, typed and
checked like a rule. Queries exist only in the interface; files hold
none.

### 5.5 Findings

`db.check` returns every finding. A finding is one of a closed set of
`Data` classes, each including `Strata::Finding`:

| Class | Members | Means |
|---|---|---|
| `Violation` | `label`, `bindings`, `rows` | a `forbid` body holds: its variables' values, and the rows its atoms matched |
| `Misfit` | `row`, `column` | a value outside its column's type or interval |
| `Dangling` | `row`, `column` | a value that is not in the column's domain |
| `Duplicate` | `relation`, `key`, `rows` | more than one row for a `lone` or `one` key |
| `Missing` | `relation`, `key` | no row for a value that `some` or `one` requires |
| `Restated` | `row`, `first` | a fact stated twice; `first` is where it was first stated |
| `Failure` | `operation`, `operands` | an expression failed while a rule or constraint ran (section 6.3) |

Every finding also has `location` (file, line and column of the fact, the
declaration or the `forbid`; of the rule, for a row a rule derives outside
its interval or domain) and `to_s`, one line `file:line:column: message`
in printable ASCII with every other byte written `\xHH`, so a hostile
string in a table cannot drive a terminal. A row added from Ruby carries
the file and line of the call that added it. `check!` raises
`Strata::Rejected`, whose `findings` are the same values and whose
message is their lines.

### 5.6 Editing, and how a negative test reads

```ruby
db.with(row, ...)        # a database that also states these rows
db.without(row, ...)     # a database that does not state them
db.replace(old, new)     # without(old).with(new)
```

Each returns a new database and leaves `db` as it was. An edit that
changes nothing is refused with `Strata::RowError`: adding a row already
stated, removing one that is not. So a test whose edit no longer selects
a row fails at the edit, not by passing for the wrong reason. Only
relations a facts source may state can be edited (section 4), so the
in-memory path obeys the same rule as the files.

The shared rules-test harness is one helper,

```ruby
def assert_findings(db, &expected)
  findings = db.check.findings
  assert expected.(findings), findings.join("\n")
end
```

and a negative case is an edit and a pattern over the complete list:

```ruby
DB = LM::Devices.database(PROFILE)    # parsed, typed and planned once per process

def test_a_citation_ending_before_it_starts_is_rejected
  cite = DB.fetch(:cite_file, fact: :reg_tv_sync_address, first: 282)
  assert_findings(DB.replace(cite, cite.with(first: 288, last: 282))) do
    _1 in [Strata::Violation[label: :range_order, bindings: { fact: :reg_tv_sync_address }]]
  end
end
```

The array pattern has one element, so a second finding of any kind fails
the case. A broken declaration reads the same way: removing `cites_by`'s
row for `:disk` must give `[Strata::Missing[relation: :cites_by, key: {
doc: :disk }]]`. No file is written and no process starts.

### 5.7 Programs and facts from Ruby values

The parser produces a tree of frozen `Data` nodes in `Strata::Syntax`
(`Declaration`, `Rule`, `Forbid`, `Atom`, `Comparison` and so on; a
location takes no part in a node's equality). The same nodes can be
built in Ruby and passed as `statements:`. A tree the parser builds
prints back to text that parses to an equal tree, and one built in Ruby
to text of the same meaning,
so a generator that emits rules builds nodes
and pastes no strings. There is no second, Ruby-only way to write a rule.

`Strata.dump(rows)` writes rows as facts, one per line, columns named, in
the relation's order; parsing the text gives the rows back. An integer is
written in the base its column's interval is declared in (`address:
0o0..0o77777777` writes octal), so the declaration is the one place that
says an address reads in octal, and a finding quotes it the same way.

### 5.8 How the loaders shrink

`LM::Datalog` (167 lines: the awklog runner, the export parser, the cell
converters, the facts-only check) reduces to the place that names the
profile's files. A loader keeps only what builds its model:

```ruby
module LM
  module Devices
    RULES = %w[metadata.dl devices.dl].freeze
    FACTS = %w[documents.dl devices.dl].freeze

    module_function

    def program(dir)  = Strata.program(files: RULES.map { File.join(dir, "rules", _1) })
    def database(dir) = program(dir).database(files: FACTS.map { File.join(dir, _1) })
    def load(dir)     = build(database(dir).check!)
  end
end
```

* **devices** (`tools/lib/lm/devices.rb`): `METADATA`, `COLUMNS` and
  `STATED` go, about 35 of its 133 lines. The model builders read rows
  by name: `ranges.fetch(r[:id])` over a hand-built index becomes
  `model.fetch(:register_range, register: r.id)`.
* **layout** (`tools/lib/lm/layout.rb`): `TABLE`, `SCHEMA`, `DOCUMENTS`,
  `METADATA` and `STATED`, about 70 lines, go. The extractor's mapping
  (`LM::Profile::LayoutFacts`) builds rows with the row classes and
  writes them with `Strata.dump`, so the `Datalog::Octal` markers and the
  writer in `LM::Profile::Facts` go too. A model type that only repeats a
  relation (`Constant(id, name, value)`) can be that relation's row.
* **cadr** (`tools/lib/lm/cadr.rb`): `TABLE`, `METADATA`, `COLUMNS` and
  `STATED`, about 50 lines, go; the memoised, shared model stays.

The check that every relation whose first column is `id` has a `fact`
row stays in `LM`, written over `program` in a few lines. `LM` code
rescues `Strata::Error` where it rescues `LM::Datalog::Error`. The line
counts are estimates from the files; E1 measures devices and layout.

### 5.9 Errors

All errors descend from `Strata::Error`. Nothing returns `nil` to mean
failure; `find` returns `nil` for "absent", and says so in its name.

| Error | Raised when | Carries |
|---|---|---|
| `SourceError` | a file cannot be read, is larger than the source limit, or is not UTF-8 | the path |
| `ParseError` | a source or a query is not in the grammar | location |
| `ProgramError` | a program or query is ill-formed: an unknown relation or column, a relation declared twice, a type clash, an unsafe or once-used variable, recursion through `not` or an aggregate, a facts source stating a relation the rules define | location |
| `ValueError` | a Ruby value is not a Datalog value, or a row lacks a column | the value |
| `RowError` | `fetch` finds none or several rows; an edit changes nothing or names a relation facts may not state | the relation and pattern |
| `Rejected` | `check!` on a database with findings | the findings |
| `LimitError` | a run crosses a limit (section 7.4) | the limit and where |

The first error in a program stops its construction: it is a mistake in
how the program is written. Findings are never errors until `check!`:
they are facts about the data, and all of them are listed. One sentence
separates the two: what no source could state raises; what a source can
state but the declarations and constraints refuse is a finding.

## 6. Checking

### 6.1 One graph

The program's relations and constraints form a dependency graph: a rule's
head reads the relations of its body, a column typed by a domain reads
that domain, a constraint reads its body's relations. Relations that
depend on each other form one node. This one graph gives stratification
(a `not` or aggregate edge inside a node is the error of section 4), the
order of evaluation (a node runs when the nodes it reads are complete),
what to share after an edit (section 6.2) and what to skip after a
finding (section 6.3).

### 6.2 Sharing after an edit

Each relation's rows are an immutable value, and a node's result is a
function of the relations it reads. `db.with(row)` copies the one stated
relation it changes; every other relation is the same object in both
databases. When the new database is checked, a node none of whose inputs
changed is not evaluated again: it is the parent's result. Parsing,
typing and planning belong to the program and are never repeated. Whole
nodes are reused, with no bookkeeping per row; an edit to a relation
most rules read (a citation, a `fact` row) costs one evaluation without
parsing, which section 7.3 estimates.

### 6.3 Findings stop what reads them

A node whose relation has a finding (a misfit row, a broken key, a
restated fact, a failure) is unclean. Nothing that reads an unclean node
is evaluated: its rows would be computed from data that broke its
declared shape, and their findings would be noise. `Report#skipped` names
the relations and constraints not evaluated, so nothing is dropped
silently. Independent parts of the program are still checked, so one run
lists every finding that does not follow from another.

An expression that fails (section 4) ends its node with one `Failure`,
the first met; which of several failing bindings is met first is not
specified. `check` therefore never raises for anything the facts cause,
except a crossed limit.

## 7. The engine

### 7.1 Stages

```
sources -> lexer -> parser -> tree (frozen Data)
        -> resolve (names, columns, the column: shorthand, blocks)
        -> type and safety checks
        -> dependency graph (nodes, stratification)
        -> plans (one per rule, constraint and query)        = Program
stated rows + Program                                        = Database
        -> evaluate node by node, check each relation's declaration
        -> constraints                                       = Report / Model
```

Everything down to `Program` depends only on the rules sources and runs
once. The lexer and parser are hand-written (recursive descent over
`StringScanner`); every token keeps its file, line and column.

### 7.2 Representation

* A value is a Ruby `Integer`, `Symbol` or frozen `String`. Their own
  `eql?` and `hash` keep the three types apart, so nothing is tagged.
* A stored row is a frozen `Array` of values in column order; a row
  `Data` is built from it when the interface hands one out. A relation
  is a `Hash` from row to `true` (set membership and insertion order in
  one structure) plus indexes, each a `Hash` from the values of a column
  set to the rows that have them. The plans say which column sets are
  looked up, so the program bounds the number of indexes; an index is
  built at its first lookup.
* A plan orders a body's positive atoms (bound columns first, smaller
  relations first), then places the other literals by the rule of
  section 4. It becomes a chain of Ruby lambdas, one per literal, reading
  and writing numbered variable slots. No Ruby source is generated and
  nothing is `eval`ed.
* Within a node, rules run semi-naively: after the first round a
  recursive rule joins only against the rows the previous round added.
  A node without recursion runs each rule once.

### 7.3 Expected performance (provisional)

A probe on the development machine (Ruby 4.0.7, no JIT) takes about
2 microseconds to store a row with one index entry and probe it, and
0.7 microseconds to build a row `Data`. By the work of section 1
(`cadr`: 17,760 cells and 68,329 steps) the largest table should
evaluate in 0.1 s to 0.2 s and its 3,100 lines parse in a similar time.

| | awklog arrangement | Strata, expected |
|---|---|---|
| load of `devices` | 0.73 s | under 0.3 s, Ruby start-up included |
| load of `cadr` | 2.0 s to 2.2 s | under 0.5 s |
| one negative case | one process, about 1 s of CPU | one evaluation without parsing, under 0.1 s |
| the device table's 61 cases | 58 s of CPU | under 6 s in one process |

E1 measures these. If loads are slower than awklog's, the engine is not
adopted (section 10). Nothing in the design depends on a cache on disk.

### 7.4 Limits and untrusted input

Tables are untrusted. The engine's guards:

* **No evaluation of table text.** Sources are read as bytes, at most one
  past the size limit,
  checked to be UTF-8 without NUL, and parsed by the engine's own parser.
  There is no include directive, so a source cannot name a file, and
  no function takes a pattern.
* **Bounded parsing.** A source is at most 16 MB, an expression nests at
  most 32 levels, a body holds at most 256 literals and a declaration at
  most 256 columns, so neither the parser, a join nor a row class can
  exhaust the Ruby stack.
* **Bounded evaluation.** `db.check(limits:)` takes a `Strata::Limits`
  (`cells:`, `steps:`). The defaults are 2,097,152 cells and 100,000,000
  steps (**provisional**; the largest table uses 17,760 and 68,329). A
  rule that makes a new value every round crosses the cell limit; a join
  that stores nothing crosses the step limit. Either raises `LimitError`.
* **Bounded values.** Every arithmetic result is checked against the
  integer range, and a computed string is at most 65,536 bytes.
* **Safe reports.** `to_s` of findings and errors is printable ASCII
  (section 5.5).

## 8. Concurrency and failure

Programs, databases, reports, models, rows and findings are immutable
after construction and may be read from any number of threads. The rules
tests run their cases in parallel against one shared base database, each
deriving its own edited value. A database keeps the result of its check;
two threads that ask together may both compute it, and the results are
equal. Nothing is promised about Ractors.

An error raised while a program is built or a database is checked leaves
no partial object. The engine writes no files, starts no processes and
reads no environment variables.

## 9. Tests

The specification is the language reference and this document. Agreement
between the engine's own evaluators shows consistency, not correctness,
so the spec suite's expected results are written by hand from the
reference. Each test is paired with a seeded failure that shows the test
can fail.

| Test | Passing case | Seeded failure |
|---|---|---|
| spec suite | for each rule of the reference, small programs with their expected rows, findings or error, written by hand | a case with a deliberately wrong expectation must be reported as failed; a reference rule with no case fails the suite |
| naive against semi-naive | random safe, stratified programs give the same model under the semi-naive evaluator and a naive one that reruns every rule until nothing changes | a test-only evaluator that drops one delta join must be caught |
| indexes | the same programs give the same model with index lookups replaced by scans | a test-only index that omits one row must be caught |
| order independence | shuffling statements and body literals changes neither the model nor the findings | an unguarded division by a zero in the facts must be a `Failure` in every order |
| edit equals rebuild | for random edits, `db.with(r).check` equals the check of a database built from scratch with the same rows | a test-only graph that hides one dependency edge must be caught |
| round trip | `parse(print(tree)) == tree`; `parse(dump(rows)) == rows` | a printer that drops a column must be caught |
| typing | a program that passes the type check never fails on a value's type | a seeded ill-typed comparison must be refused when the program is built |
| limits and hostile input | mutated sources raise only `Strata::Error`, and every run ends within its limits | a runaway rule and a cross product must each raise `LimitError` |
| generated row classes | a generated member is called | a column named `hash` must be refused |
| the profile tables | each table loads, and its loader's model equals the model the awklog arrangement builds (section 11) | every existing negative case, restated as an edit, draws exactly its finding |

The tests are Minitest under `make check-tools` and never reach the
network. The random programs come from a generator that prints its seed.

## 10. Experiment E1

E1 decides whether Strata is adopted. It writes the language reference,
builds the engine and the tests of section 9, and ports two tables with
their loaders and rules tests (section 11): `devices` (hand-written,
heavy in citations and marks) and `layout` (extracted, the most
declarations). The awklog arrangement stays in place beside them.

What is measured, against profile-datalog.md section 10:

| Measure | Baseline | Counted how |
|---|---|---|
| loader | `LM::Devices` 90 code lines; `LM::Layout` 290 and `LM::Profile::LayoutFacts` 352 | non-blank, non-comment lines |
| places a column is named | 3 (facts, declaration, loader) | one column added to each table |
| negative tests | devices 61 tests, about 190 lines; layout 115 tests, 382 lines | the same cases, restated |
| cases the exact assertion exposes | unknown | cases that pass on a label match but draw a second finding |
| load time | 0.65 s and 0.66 s | median of five, Ruby start-up included |
| negative suite | devices: 7 s wall in parallel, 58 s of CPU | wall and CPU, one process |
| rules | `rules/metadata.dl` 104 lines, `rules/devices.dl` 70, `rules/layout.dl` 299 | lines after the rewrite |
| the engine | `LM::Datalog` 167 lines and the vendored awklog | lines of `strata/`, of its reference and of its tests |

Correctness gates, which are not measures: both loaders' models equal the
awklog arrangement's; `make check-generated` leaves every header
byte-identical; every negative case draws exactly its finding.

E1 wins if the gates hold, a column is named once, no negative case
starts a process, and neither the loads nor the negative suites are
slower than the baseline (section 13, decision 5). If E1 loses or cannot
answer, awklog stays the engine, the two ported tables are discarded, and
the shared rules-test harness of `TODO.md` is built on awklog as written
there.

## 11. Migration

After E1 wins, each remaining table moves in its own change, the
hand-written tables first:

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
section 5.6's helper and the edit methods; it is not built on awklog. The
adoption of awklog's named arguments, fact blocks, joined strings,
`matches` and `distinct` is not done: the rewrite gives the first three
in Strata's form, and the others enter only with a table that needs
them, like every function (section 4).
The guards of profile-datalog.md section 7 stay, and its
residual, that no guard proves a new row right, is unchanged.

## 12. Packaging and licence

* **Location.** `tools/lib/strata.rb` and `tools/lib/strata/`; the
  language reference at `tools/lib/strata/LANGUAGE.md`; tests under
  `tests/tools/`, the spec cases in `tests/tools/strata/`. A small
  command, `tools/strata`, checks files and answers a query from the
  shell, as `awklog -q` does.
* **Independence.** `strata/` uses the Ruby standard library only and
  names nothing of `LM`; a test checks that. Publishing it as a gem is
  then a move of the directory and a gemspec. It stays in this
  repository until the last table has moved.
* **Licence.** Project-owned, MIT, with the SPDX header and copyright
  line of CLAUDE.md. It is written from this design and its own
  reference; no awklog source is copied into it.

## 13. Decisions

The owner settled these; each states its reason so a later change can
weigh it.

1. **The name is Strata**, and the file suffix stays `.dl`, though no
   other Datalog engine reads the files.
2. **Integers have magnitude below 2^64.** That holds every 64-bit word,
   signed or unsigned, so a mask needs no splitting. awklog's 2^53 - 1
   gains nothing in Ruby, and unbounded integers would need one more
   limit to explain.
3. **Statements read `head if body.` and `forbid label if body.`** The
   form is Ruby's modifier `if`, which a reader of the Ruby-literal
   values already parses, and `:-` would lex as the Ruby symbol `:-` in a
   language whose symbols are written `:name`.
4. **A violation keeps its rows.** `Violation#rows` holds the rows a
   `forbid`'s atoms matched, for the least match in row order, so a test
   can assert a violation is about the row it edited and each row gives
   its source line, at one array per violation.
5. **E1's gates are those of section 10:** models equal, headers
   byte-identical, a column named once, no process per case, not slower;
   the engine's size is reported beside them.
6. **A fact stated twice is always a finding**, not an opt-in per
   relation; no table needs to restate a row.

## 14. Risks

| Risk | Likelihood | What keeps it small |
|---|---|---|
| A bespoke language to maintain: its reference, parser and semantics are this project's alone | certain | The language is narrower than awklog's, and section 1 shows the tables need no more: no positional arguments, no undeclared relations, no warnings or strictness flags, no queries in files, no ordering across types, four aggregates, about fifteen functions. A feature enters only with a table that needs it, with its reference text and spec cases. The tree prints back to text, so the files can be rewritten mechanically if the language is ever replaced. |
| An engine bug accepts a bad table or returns wrong rows | medium at first | Hand-written spec expectations; the properties of section 9; model equality with an independent engine at each table's switch; the standing guards of profile-datalog.md section 7. |
| The engine is slower than estimated | low | E1 measures before anything is adopted; the work per table is small and measured. |
| The rewrite of 2,500 lines of rules changes what a check means | medium | In the same change every constraint's negative case must draw exactly its finding and the loader's model must be equal. |
| A hostile table exhausts memory or time in the build process | low | Finite defaults for cells, steps, source size, nesting and value size; no evaluation of table text. |
| A later Ruby adds a public method that a column is named after | low | The refusal is at the declaration and loud; the fix is a renamed column. |
