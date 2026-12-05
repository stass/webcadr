# The Strata language

Strata is a stratified Datalog with typed, named columns, run in the Ruby
process that uses it. This is its reference: every numbered rule (R1,
R2, ...) is precise enough to write a program's expected rows, findings
or error from it, and each has at least one case in
`test/spec/` (see "Testing" at the end). The design, the Ruby
interface and the reasons behind the language are in
[docs/design.md](docs/design.md); where this
reference names a Ruby method it is the one that document defines.
Where it says *the tables*, it means the profile tables of Strata's
first user (docs/design.md section 1), the programs the language was
designed against. A feature enters the language only when a user needs
it, with its rule here and its spec cases.

Terms used throughout:

* A *rules source* and a *facts source* are the two roles a source text
  is given (R2). A *program* is built from rules sources; a *database* is
  a program plus facts sources and rows added from Ruby.
* *Raises X* means the operation raises `Strata::X`. Each error names the
  *stage* that raises it: building the program, building the database, an
  edit, a check, or a query.
* A *finding* is a value in `db.check.findings`, never an exception
  (R47 to R53). The seven kinds are `Violation`, `Misfit`, `Dangling`,
  `Duplicate`, `Missing`, `Restated` and `Failure`.

## 1. Sources and lexical syntax

**R1. Source text.** A source is a byte string. It is read as UTF-8 and
must decode completely, contain no NUL character (U+0000) and be at most
16,777,216 bytes long; otherwise building the program (for a rules
source) or the database (for a facts source) raises `SourceError`.

**R2. Roles.** A rules source may hold every kind of statement:
declarations, facts and blocks, rules and constraints. A facts source may
hold only facts and blocks (R19, R21); any other statement in it raises
`ParseError` when the database is built. Which relations a facts source
may state is R23.

**R3. Whitespace, comments and locations.** Space, tab, carriage return
and line feed are whitespace and separate tokens. Outside a string, `#`
starts a comment that runs to the end of the line. A location is a line
and a column, both counted from 1: the line is one more than the number of
line feeds before the position, and the column one more than the number of
characters (code points, a tab counting as one) since the last line feed.
A token's location is that of its first character. A character that
starts no token (R4 to R9) raises `ParseError` located at that character.

**R4. Names and reserved words.** A name is a lower-case ASCII letter
followed by any number of lower-case ASCII letters, digits and
underscores (`[a-z][a-z0-9_]*`). Relations, columns, variables and
constraint labels are names. The words `if`, `not` and `mod` are
reserved: where a name is expected, one of them raises `ParseError`.
`relation` and `forbid` begin a declaration or a constraint only at the
start of a statement and followed by a name; anywhere else they are
ordinary names, so a column may be called `relation`. Every other word
(`one`, `lone`, `some`, `per`, `count`, `sum`, `min`, `max`, the type
and function names) is an ordinary name outside the place that gives it a
meaning. An upper-case letter outside a string or comment starts no token
(R3).

**R5. Column tokens.** A name immediately followed by a colon, with
nothing between them, is a column token (`width:`); the colon belongs to
it whatever follows, so `a::b` is the column token `a:` and the symbol
`:b`. A name and a colon separated by whitespace are two tokens, which no
rule of the grammar accepts where a column is expected.

**R6. Integer literals.** An integer literal is `0`, a decimal numeral
without a leading zero (`[1-9][0-9]*`), or `0x`, `0o` or `0b` followed by
at least one hexadecimal (either case), octal or binary digit. A decimal
numeral with a leading zero (`017`), a prefix without digits, and a
literal immediately followed by a letter, digit or underscore that is not
part of it (`0x1g`, `12a`, `0o8`) raise `ParseError`. A literal whose
value is 2^64 or more raises `ParseError`. Where the grammar asks for a
constant (a fact's value, a term of an atom, an interval bound), a `-`
immediately before a literal, with nothing between them, negates it
(`-0` is `0`); a `-` followed by whitespace there raises `ParseError`. In an expression `-` is unary
minus (R33), with the same result.

**R7. Symbols.** A symbol literal is a colon immediately followed by a
name: `:iob`. The reserved words of R4 are valid symbol names (`:if`).
A symbol value is the Ruby `Symbol` of that name; a Ruby `Symbol` whose
name is not a name in the sense of R4 is not a Strata value (R56).

**R8. Strings.** A string literal is text between double quotes. Within
it, `\"`, `\\`, `\n`, `\t` and `\r` stand for a double quote, a backslash,
a line feed, a tab and a carriage return; a backslash followed by
anything else raises `ParseError`, and so do a raw line feed inside the
quotes and a literal with no closing quote. A raw control character other
than tab and carriage return (U+0001 to U+001F, U+007F) inside the
quotes raises `ParseError`; every other character stands for itself. String literals separated only by whitespace and comments are
one string, their texts joined, so prose can span lines. A string value,
after joining, is at most 65,536 bytes in UTF-8; a longer literal raises
`LimitError`.

**R9. Punctuation and statements.** The other tokens are `(` `)` `{` `}`
`,` `.` `..` `=` `!=` `<` `<=` `>` `>=` `+` `-` `*` `/`; the longest
token wins, so `0..7` is `0`, `..`, `7`. A source is a sequence of
statements. A statement is a declaration (R12), a fact (R19), a block
(R21), a rule (R24) or a constraint (R47). Every statement but a block
ends with `.`; a block ends with `}`. An atom followed by `.` is a fact,
by `{` a block, by `if` a rule. Anything outside this grammar raises
`ParseError` at the first token that does not fit.

## 2. Values and order

**R10. Values.** A value is an integer, a symbol or a string; these are
the three base types. There is no null, no floating point and no
compound value. An integer n has |n| <= 2^64 - 1. A string is a
sequence of Unicode characters, at most 65,536 bytes in UTF-8, holding
no control character (U+0000 to U+001F, U+007F) other than tab, line
feed and carriage return. Values of different
base types are never equal: `1`, `"1"`, `:a` and `"a"` are four distinct
values.

**R11. Order.** Integers order numerically. Symbols order by the code
points of their names and strings by their code points, both
lexicographically, a proper prefix first. Values of different base
types meet only in a row with a misfit value (R20); there an integer is
less than a symbol, and a symbol less than a string. Rows of one relation
order lexicographically by their columns in declaration order. Every
list of rows Strata hands out (`rows`, a finding's rows, a query's
answers) is in this order.

## 3. Declarations

**R12. Declaration form.** `relation name(column: type, ...) clauses.`
declares a relation: at least one column, the column names distinct
(otherwise building the program raises `ProgramError`), then optional
clauses (R15). Every relation that a fact, a block, an atom, a head or a
type names must be declared exactly once across the program's rules
sources; an undeclared one, or a second declaration, raises
`ProgramError`. A relation may not be named `integer`, `symbol` or
`string` (`ProgramError`). A declaration may stand after the statements
that use it.

**R13. Types and domains.** A column's type is `integer`, `symbol`,
`string`, an interval `lo..hi` of two integer constants (R6) with
lo <= hi, or the name of a declared relation, a *domain*. An interval
with lo > hi and a name that is no type and no relation raise
`ProgramError`. An interval's base type is integer. A domain column's
base type is the base type of the domain's first column, followed
through domains until a base type or interval is reached; first columns
that lead back round to a relation already passed raise `ProgramError`.
The values of a domain are the first-column values of all the domain's
rows, stated and derived.

**R14. Refused column names.** A column may not be named after a method
that every row answers to: building the program raises `ProgramError`
for a column name that is a public instance method of `Data` defined by
Ruby itself: its owner is `Data`, `Object`, `Kernel` or `BasicObject`
and its `source_location` is `nil` or names a file beginning
`<internal:` (`class`, `hash`, `with`, `to_h`, `then`, `inspect` and
others). It also refuses a name beginning with `initialize`, and the
names of the protocols Ruby's core calls on any object that answers to
them: `to_ary`, `to_a`, `to_str`, `to_hash`, `to_proc`, `to_int`,
`to_io`, `to_path`, `to_regexp`, `coerce` and `method_missing` (a row
with a `to_ary` column breaks `puts row` and `[row].flatten`). The test
for Ruby's own methods
asks the running Ruby, not a list; a method a library adds (`to_json`,
`to_yaml`, `pretty_inspect`) has the library's file as its source
location or, when written in C, a module of the library's as its owner,
and does not count, so the answer does not depend on what else the
process has required.

**R15. Clauses.** After the columns' `)` come zero or more clauses,
separated by commas. A clause is `lone`, `some` or `one`, optionally
followed by `per` and a key: a column name, or a parenthesised,
comma-separated list of column names. Building the program raises
`ProgramError` when a key names an unknown column or names a column
twice; when a `lone` or `one` key names every column of the relation
(such a key always holds); when `some` or `one` has a key that is not
exactly one column typed by a domain; and when two clauses of one
declaration have the same set of key columns, whatever their words
(`lone per a, one per a`; `lone, some`).

**R16. `lone`.** `lone per C` allows at most one row for each combination
of values of the columns C. For each such combination held by two or
more rows there is one `Duplicate` finding whose `relation` is the
relation's name, whose `key` maps the key columns, in the clause's
order, to the combination, and whose `rows` are all rows with it. `lone`
without `per` allows at most one row in the relation; more give one
`Duplicate` with the key `{}` and all the rows.

**R17. `some`.** `some per c` requires, for each value of the domain of
column c, at least one row whose c holds it. For each value without such
a row there is one `Missing` finding whose `relation` is the relation's
name and whose `key` is `{c: value}`. `some` without `per` requires at
least one row; an empty relation gives one `Missing` with the key `{}`.

**R18. `one`.** `one per c` is `lone per c` and `some per c` together,
and `one` without `per` is `lone` and `some` together: either kind of
finding, or both for different values, can follow from it.

## 4. Facts

**R19. Facts.** A fact is an atom that gives every column of its relation
exactly once, each a constant (R6 to R8), in any order, followed by `.`:
`register(id: :mouse_y, width: 16).` It states that row. A missing
column, an unknown column or a column given twice raises `ProgramError`;
a variable, the `column:` shorthand of R25 or an expression in a fact
raises `ParseError`. Stated rows and derived rows (R26) together are the
relation's rows; a relation is a set of rows.

**R20. Fit.** Each row, stated or derived, is checked against its
relation's column types. A value whose base type is not the column's
base type, or an integer outside the column's interval, gives a `Misfit`
finding (`row`, `column`). A value of the right base type in a domain
column that is not among the domain's values gives a `Dangling` finding
(`row`, `column`). A row and column give at most one of the two, and
`Misfit` wins. The finding's row is the row as stated or derived. A
value whose base type is not its column's binds no variable: an atom
that would bind a variable to it does not match that row, so a rule
never computes with a value of the wrong type.

**R21. Blocks.** A fact followed by `{` instead of `.` is a block head:
it states its row, and the facts up to the matching `}` are its inner
facts. An inner fact gives every column of its relation except the
first, and takes the head's first-column value as its first column. An
inner fact that gives its first column raises `ProgramError`; a block
inside a block and any statement other than a fact inside the braces
raise `ParseError`. A block may be empty. The value taken is checked
against the inner relation's first column like any other value (R20).

**R22. Restated rows.** A row stated more than once is a finding at
every statement after the first: a `Restated` finding whose `row` is the
row and whose `first` is the location of its first statement. Statements
count in order: the program's rules sources in the order given, then the
database's facts sources in the order given, each in text order, then
rows added by edits (R55), edit by edit in the order the edits were
made. Inner facts of a block
count like any other. A row a rule derives is never a statement, so
deriving a stated row is not a restatement.

**R23. What a facts source may state.** A facts source may state only
relations that no rules source states and no rule derives; a fact of any
other relation in a facts source raises `ProgramError` when the database
is built. A rules source may state any relation, including one its
rules derive.

## 5. Rules

**R24. Rule form.** `head if body.` derives rows. The head is an atom
that gives every column of its relation exactly once, each an expression
(R33); the `column:` shorthand (R25) is allowed there. A missing,
unknown or repeated head column raises `ProgramError`. The body is one or
more literals separated by commas; a literal is a positive atom (R25), a
negated atom (R31), a comparison (R32) or an aggregate (R41).

**R25. Body atoms.** A body atom is `relation(column: term, ...)`. Each
term is a constant (R6 to R8, a negative integer included) or a
variable; `column:` alone, followed by `,` or `)`, is short for
`column: column`, the variable named like the column. A body literal
that begins with a name and `(` is an atom when the next token is a
column token or `)`, and otherwise begins an expression (R33), so
`index(s, "x") = 0` is a comparison and `r()` an atom. Columns left out
match any value, and `r()` matches if the relation has any row. A
variable used in two places must have the same value in both, which is
how atoms join. An unknown relation or column, or a column given twice,
raises `ProgramError`; an expression as a term raises `ParseError`.

**R26. Meaning of rules.** A relation's rows are its stated rows plus
the least set of rows such that, for every rule with that head and every
binding of the rule's variables that satisfies its body (R40), the
head's row, evaluated under the binding, is a row. Rules may be
recursive. Relations are sets: a row derived several ways, or both
stated and derived, is one row.

**R27. Variables used once.** In a rule, every variable must occur at
least twice in its scope; a variable that occurs once raises
`ProgramError`, since the usual cause is a misspelt join variable. The
scope of a variable local to an aggregate (R42) is that aggregate's
braces together with the `x` of its `sum(x)`, `min(x)` or `max(x)`; the
scope of every other variable is the whole rule, head included. In a
constraint (R47) and in a query (R58) a variable may occur once.

**R28. Safety.** Every variable must be bound. Outside aggregate braces a
variable is bound by a positive atom, by an assignment (R29) or, in a
query, by a keyword (R58). Inside aggregate braces it is bound by a
positive atom inside the same braces or is a shared variable (R42). A
variable that is not bound, for example one that occurs only in negated
atoms, comparisons or the head, raises `ProgramError`.

**R29. Assignment.** A *candidate* for a variable v is a comparison
`v = e` outside aggregate braces whose left side is v alone, or an
aggregate `v = ...` (R41).

* When a positive atom outside braces or a query keyword (R58) binds v,
  every candidate for v is a comparison.
* Otherwise v is bound by its candidates: by its only candidate if it
  has one; by the aggregate, the others being comparisons, if it has
  several of which exactly one is an aggregate. Any other number or mix
  of candidates raises `ProgramError`.

An assignment may read variables that other
assignments bind; a cycle of assignments raises `ProgramError`. Nothing
inside aggregate braces is an assignment: `=` there is a comparison.
`e = v` with the variable on the right is always a comparison.

**R30. Typing.** Every variable has exactly one base type, taken from the
columns it fills, the expression assigned to it, the aggregate that
binds it, or the keyword value bound to it. Two base types on one
variable raise `ProgramError`, and so do: a constant in an atom whose
base type is not the column's; a head expression whose base type is not
its column's; a comparison between two base types; an operator or
function argument of the wrong base type (R33 to R38). Intervals and
domains are not checked here: a constant outside a column's interval in
a body atom is legal and matches no row, and a head value outside its
column's interval or domain is a finding (R20).

**R31. Negation.** `not atom` holds for a binding when no row of the
relation has, in every column the atom names, the value the atom's term
has under the binding; columns left out match any value. Every variable
of a negated atom must be bound elsewhere (R28).

**R32. Comparisons.** A comparison is two expressions joined by exactly
one of `=`, `!=`, `<`, `<=`, `>`, `>=`, comparing values by R11 (equal
values are equal in the same base type only, R10). A second operator
(`a < b < c`) raises `ParseError`.

## 6. Expressions

**R33. Expression grammar.** A primary expression is a constant, a
variable, a function call `name(argument, ...)` or a parenthesised
expression. Unary `-` applies to a primary or to another unary `-`. `*`,
`/` and `mod` bind tighter than binary `+` and `-`; each level groups to
the left, so `a - b - c` is `(a - b) - c` and `2 + 3 * 4` is `14`. The
operators take and give integers. An expression's depth is 1 for a
constant or variable and one more than its deepest operand for an
operator, call or parenthesised expression, so `((1))` has depth 3.
In an expression `-1` is unary minus applied to `1`, of depth 2. A
depth above 32 raises `LimitError` (R59), so no nesting of any kind can
exhaust the parser's stack.

**R34. Integer arithmetic.** `+`, `-` and `*` are exact. `/` divides and
truncates toward zero: `7 / 2` is `3`, `-7 / 2` is `-3`. `a mod b` is
`a - b * (a / b)`, so its sign is the sign of a: `7 mod -2` is `1`,
`-7 mod 2` is `-1`. Division or `mod` by zero, and any result whose
magnitude is 2^64 or more, fail (R39). Unary minus never fails.

**R35. Bit functions.** `band(a, b)`, `bor(a, b)` and `bxor(a, b)` are
the bitwise and, or and exclusive or. `shl(a, n)` is a * 2^n and
`shr(a, n)` is a / 2^n rounded down. A negative operand fails (R39),
checked first. Apart from that, `band`, `bor` and `bxor` never fail,
since two operands below 2^64 give a result below 2^64. For the shifts,
`shl(a, n)` with a > 0 and n >= 64 fails without shifting, as does any
other `shl` result of 2^64 or more; `shl(0, n)` is `0`; and `shr(a, n)`
with n >= 64 is `0`. So no shift count makes a shift slow.

**R36. `min` and `max`.** `min(a, b)` and `max(a, b)` are the lesser and
the greater of two values of one base type, by R11. They never fail. A
`min` or `max` with one argument followed by `{` is an aggregate (R41),
not this function.

**R37. Text functions.** Positions count characters (code points), the
first being 1.

* `length(s)` is the number of characters of s.
* `cat(s1, s2, ...)` takes one or more strings and is their
  concatenation; a result over 65,536 bytes fails (R39).
* `substr(s, p, n)` is the string of the characters of s at the positions
  from p to p + n - 1 that exist: `substr("hello", 4, 10)` is `"lo"`,
  `substr("hello", 0, 2)` is `"h"`, and a range holding no position of s
  (n <= 0 included) is `""`. It never fails.
* `index(s, t)` is the position of the first occurrence of t in s, `0`
  if there is none and `1` if t is empty.
* `lower(s)` and `upper(s)` map the ASCII letters A to Z and a to z to
  lower or upper case and leave every other character as it is.
* `string(v)` is the text of a value of any base type: for an integer
  its decimal numeral, with `-` before a negative one (`string(-12)` is
  `"-12"`); for a symbol its name, without the colon (`string(:iob)` is
  `"iob"`); for a string the string itself. The base a column prints in
  (R61) plays no part, since a value in an expression has no column. A
  result over 65,536 bytes, which only a symbol with a name that long
  gives, fails (R39), as for `cat`.
* `hex(v, w)` and `oct(v, w)` are the digits of v in base 16 or 8, the
  hexadecimal digits a to f in lower case, with no prefix and with zeros
  on the left to make at least w digits. Zero has the one digit `0`, and
  a w at or below the number of digits adds none: `hex(255, 4)` is
  `"00ff"`, `hex(255, 1)` is `"ff"`, `oct(8, 0)` is `"10"` and
  `hex(0, 0)` is `"0"`. A negative v or w fails (R39), and so does a w
  above 65,536, whose result would be over 65,536 bytes; both are
  checked before any digit is written, so no width makes a call slow.

**R38. The function catalogue.** The functions are exactly these; a call
of any other name, or with another number of arguments, raises
`ProgramError`, and so does an argument of another base type.

| Function | Arguments | Result | Can fail |
|---|---|---|---|
| `band`, `bor`, `bxor`, `shl`, `shr` | 2 integers | integer | yes |
| `min`, `max` | 2 values of one base type | that type | no |
| `length` | string | integer | no |
| `cat` | 1 or more strings | string | yes |
| `substr` | string, integer, integer | string | no |
| `index` | 2 strings | integer | no |
| `lower`, `upper` | string | string | no |
| `string` | integer, symbol or string | string | yes |
| `hex`, `oct` | 2 integers | string | yes |

## 7. Failures

**R39. Failing operations.** An operation fails when: `/` or `mod` has a
zero divisor; `+`, `-`, `*`, `shl` or a `sum` aggregate (R43) gives a
result of magnitude 2^64 or more; `band`, `bor`, `bxor`, `shl`, `shr`,
`hex` or `oct` has a negative operand; `shl` has a left operand above 0
and a count of 64 or more; `cat` or `string` gives a string over 65,536
bytes; `hex` or `oct` has a width above 65,536. A
`Failure` finding names the `operation` (`:+`, `:-`, `:*`, `:/`, `:mod`,
the function's name as a symbol, or `:sum`) and its `operands`: the
operand values in order, or for `sum` a one-element list holding the
exact total.

**R40. When a failure counts.** A body is evaluated for each combination
of rows matching its positive atoms outside braces.

Under that binding
every assigned variable gets a value or is *failed* (its expression
fails or reads a failed variable), and every other literal is true,
false or failed (an expression in it fails, or it reads a failed
variable). If any literal is false, the binding is dropped, whatever
else failed. Otherwise, if anything failed, the binding fails;
otherwise it satisfies the body, and a rule then evaluates its head
expressions, any of whose failure fails the binding. So a guard such as
`d != 0` protects `n / d` wherever the two are written.

A failing binding
ends its rule's node (R49) or its constraint with exactly one `Failure`
finding; when several bindings fail, which one is reported is not
specified. A node or constraint that fails gives no other findings
(R22's `Restated` aside) and no rows to its readers (R50).

For a recursive node, a binding counts if it fails over the rows the node holds
when no further row can be derived.

## 8. Aggregates

**R41. Aggregate form.** An aggregate is a literal `v = count { body }`,
`v = sum(x) { body }`, `v = min(x) { body }` or `v = max(x) { body }`,
with a single variable v on the left of `=`. An aggregate anywhere else
(inside an expression, on the right of a comparison, in a head, inside
another aggregate's braces) raises `ParseError`. The braces hold one or
more literals, each a positive atom, a negated atom or a comparison, in
any mix (none of them need be an atom). v stands outside the braces: if
the name v also occurs inside them, that occurrence is shared (R42). If
v is bound otherwise (by a positive atom or a keyword, R29), the
aggregate tests that v equals its result instead of binding v.

**R42. Shared and local variables.** A variable inside the braces that
also occurs outside every aggregate's braces (in the head, in a literal
that is not an aggregate, or as the result variable v of any aggregate)
is shared: it must be bound outside the braces by something other than
this aggregate, and the fold is computed once for each value it has
there. Every other variable inside the braces is local: it is bound
inside (R28) and does not bind anything outside, and a name local to
two aggregates is two unrelated variables. The x of `sum(x)`,
`min(x)` and `max(x)` must be local and bound by a positive atom inside
the braces; otherwise `ProgramError`.

**R43. Folds.** The fold runs over the braces' solutions: each
combination of rows matching the inner positive atoms that satisfies the
inner literals, under the outer binding (R40 applies inside, and a
failing inner binding fails the aggregate). It counts solutions, not
distinct values: two solutions with equal x both count and both add.
`count` is the number of solutions, `0` for none. `sum(x)` is the total
of x over the solutions, `0` for none, and fails when the exact total
has magnitude 2^64 or more. `min(x)` and `max(x)` are the least and
greatest x by R11; over no solutions the aggregate literal is false and
the outer binding is dropped. `count` and `sum` give integers (`sum`
needs an integer x); `min` and `max` give x's base type.

## 9. Stratification and evaluation order

**R44. The dependency graph.** A relation depends on every relation in
the body of a rule with that head (in positive atoms, negated atoms and
aggregate braces alike) and on every relation that types one of its
columns. Relations that depend on each other, directly or through
others, form one *node*; a relation that depends on nothing in a cycle
is a node of its own. A constraint depends on the relations of its body.

**R45. Stratification.** A node must be complete before anything negates
it or folds over it: a rule whose head is in a node and that names a
relation of the same node in a negated atom or inside aggregate braces
raises `ProgramError`.

**R46. What order changes.** The rows of every relation, the set of
findings taken without their order, and the class of error a program
raises (a check's `LimitError` aside) do not depend on the order of its
statements, of the literals of a body, of the columns written in an atom
or a fact, or of the clauses of a declaration. The text order fixes
only: locations (R51); the statement order of R22; the order of a
violation's `bindings` and the choice and order of its `rows` (R48); the
key order of a `Duplicate` (R16); the order of the findings list (R52);
which failing binding a `Failure` reports (R40); the base a violation's
binding prints in (R61); the order of a query answer's members (R58);
and whether a check crosses a limit of R60 and which rule or constraint
its `LimitError` names. These depend on the order deterministically: the
same program and data give the same outcome on every run.

When building meets several errors, the one raised is of the first
stage that has one: reading the sources (`SourceError`, R1); parsing
them completely, a `ParseError` winning over the `LimitError` of R8 and
R59; then everything else (`ProgramError`). A query checks its keyword
values (`ValueError`) before it is parsed. An edit checks its rows'
values (`ValueError`) before anything else (`RowError`). Which of
several errors of one class is raised, and so its location, is not
specified.

## 10. Constraints

**R47. Constraint form.** `forbid label if body.` states that the body
never holds. The label is a name; two constraints with one label, or a
label that is also a relation's name, raise `ProgramError`. The body is a
rule body (R24 to R43); its variables may occur once (R27) but must be
bound (R28).

**R48. Violations.** A constraint's variables are those of its body
outside aggregate braces, in order of first appearance. For each
distinct combination of their values over the satisfying bindings
(R40) there is one `Violation` finding: `label`, `bindings` (a hash from
each variable, in that order, to its value; `{}` when there are none)
and `rows`, one row for each positive atom outside braces, in text
order, taken from the least combination of matched rows that gives those
values, combinations comparing atom by atom in text order and rows by
R11. A body without positive atoms outside braces has `rows` `[]`.

## 11. Checking and findings

**R49. Evaluation.** `db.check` evaluates the nodes so that each runs
after every node it depends on. A node that is not skipped (R50) runs its
rules to a fixpoint. If it fails (R40) it gives its `Failure`. Otherwise
each of its relations is checked against its declaration: fit (R20) and
clauses (R16 to R18). Each constraint not skipped is then evaluated.
`Restated` findings (R22) belong to the statements and are always
reported. `check` raises only `LimitError` (R60); everything the data
causes is a finding.

**R50. Skipping.** A node is unclean when it failed or one of its
relations has a finding (`Restated` included). A node that depends on an
unclean or skipped node is skipped: its rules do not run, its relations
are not checked, it reports no findings but `Restated`, and it counts as
unclean for what depends on it. A constraint that depends on an unclean
or skipped node is skipped. `Report#skipped` lists the names of the
skipped relations and constraint labels as symbols, ordered by R11. An
unclean node that did not fail is itself evaluated and checked in full;
a failed one reports only its `Failure` (R40).

**R51. Locations.** A finding's location is: for `Misfit` and `Dangling`
of a stated row, its first statement; of a row only derived, the head of
the first rule in statement order (R22) that derives it; for `Duplicate`
and `Missing`, the `relation` keyword of the declaration; for
`Restated`, the repeated statement; for `Violation`, the `forbid`
keyword; for `Failure`, the head of the failing rule or the `forbid`
keyword. A statement's location is its relation name for a fact, an
inner fact and a rule head, the keyword for a declaration and a
constraint. A row added by an edit is located at the file and line of
the Ruby call that added it, column 0; a source given as text, not as a
file, has the file name `(text)`, and statements given as Syntax nodes
(`statements:`) are located in the text they print to, one source named
`(statements)` after every other. A `ParseError` carries the location of
the first token that does not fit, a `ProgramError` that of the
statement at fault.

**R52. Finding order.** `findings` is sorted by location (source in the
statement order of R22, then line, then column; rows added by edits come
after every source, edit by edit in the order made, and the rows of one
edit share its location), then by kind in the order
`Violation`, `Misfit`, `Dangling`, `Duplicate`, `Missing`, `Restated`,
`Failure`, then: violations by their bindings' values in variable order;
`Misfit` and `Dangling` by row (R11), then by the column's position in
the declaration; `Duplicate` and `Missing` by the clause's position in
the declaration, then by the key's values in key order.

**R53. Printable reports.** A finding's `to_s` and an error's message are
one line `file:line:column: message` of printable ASCII (bytes 0x20 to
0x7E). Every other byte of a value quoted in it is written `\xHH` with two
upper-case hexadecimal digits (`\x1B`), so a
string in a table cannot drive a terminal.

**R54. Models.** `db.check!` returns the model, which holds every
relation's rows, stated and derived, when the check has no findings, and
raises `Rejected`, carrying the findings, when it has any.

## 12. Edits

**R55. Edit semantics.** `db.with(row, ...)` is a database that also
states the given rows, `db.without(row, ...)` one that states none of
them (every statement of each is removed), and `db.replace(old, new)` is
`db.without(old).with(new)`. Each returns a new database and leaves `db`
as it was; its check equals that of a database stating the same rows
from the start, apart from the locations of the edited rows. An edit that changes nothing raises `RowError`: `with` of
a row already stated or given twice in the call, `without` of a row not
stated or given twice in the call, `with` or `without` given no row,
and `replace` with `old` equal to `new`.

**R56. Values from Ruby.** A row built in Ruby must hold, in every
column, a Strata value: an `Integer` with magnitude below 2^64, a
`Symbol` whose name matches `[a-z][a-z0-9_]*` (the reserved words of R4
included, as in R7), or a `String` in the UTF-8 or US-ASCII encoding
whose bytes are valid in it and whose text is a string value of R10.
The row keeps a frozen copy of a string, so a caller changing its own
string later changes no row. Any other value (`nil`, a `Float`, an
`Integer` out of range, a binary `String`), a missing column or an
unknown column raises `ValueError`. A value of the wrong base type for its column, or outside
its interval, is accepted and becomes a finding (R20).

**R57. Editable relations.** Only relations a facts source may state
(R23) can be edited; an edit naming any other relation raises
`RowError`.

## 13. Queries

**R58. Queries.** `model.query(text, **bindings)` takes a body (R24) as
text, parses and checks it like a constraint body (variables may occur
once, R27) and returns its answers. The text is a source of its own
named `(query)` (R1, R51), holding the body and nothing after it. A
keyword binds the variable of its name to the given Ruby value, which
must be a Strata value (`ValueError` otherwise) of the variable's base
type (`ProgramError` otherwise); a keyword that names no variable of the
query raises `ProgramError`. A keyword counts as an occurrence outside
every aggregate's braces, as a rule's head does, so a variable it names
inside braces is shared (R42). The answers are the
distinct combinations of values of the query's other variables outside
aggregate braces, as `Data` whose members are those variables in order
of first appearance, ordered by their values in that order (R11); a
query without such variables has one answer, without members, when it
holds and none otherwise. A member is refused as R14 refuses a column
name: a query with an answer variable named so raises `ProgramError`. A
query whose expressions fail raises nothing: it has no answer for a
failing binding. A query's `ProgramError` is located at its first
literal.

## 14. Limits

**R59. Parsing limits.** A body, and the inside of an aggregate's braces,
holds at most 256 literals, a declaration at most 256 columns, and an
expression has depth at most 32
(R33); more raises `LimitError` while the program or the query is built.
The source size limit is R1 and the string size limit R8. These are
structural limits that keep Ruby itself working: a row class is
`Data.define` over its relation's columns, and the engine compiles
bodies and expressions with Ruby recursion no deeper than they nest.

**R60. Evaluation limits.** `db.check(limits:)` takes `rows:` and
`steps:`, by default 2,097,152 and 100,000,000. These defaults are
provisional until the first user's experiment E1 (docs/design.md
section 1) measures its tables, and stay as they are if it cannot. The
limits are runaway guards: they stop a mistaken program, such as a rule
making a cross product or a recursion that keeps growing, and name what
ran away. They do not bound the time or memory a program or its data
may take; Strata does not defend against adversarial programs or data,
which run under operating-system limits (docs/design.md section 8).

* Each row a rule derives that its relation does not hold yet counts
  one toward `rows:`. Stated rows and findings do not count.
* A step is one candidate row an atom examines. Only the columns an atom
  binds to constants or to variables already bound narrow its
  candidates; comparisons and negations test each candidate. So a body
  counts at least one step for each combination of rows of its positive
  atoms outside braces that agree on their shared variables and
  constants, whether or not its other literals hold. The atoms inside an
  aggregate's braces count their candidates at least once for each
  distinct combination of the shared variables' values (R43). Nothing
  else counts a step.

A check whose count crosses either limit raises `LimitError` and returns
no report. A query (R58) counts its steps the same way, from zero for
each query, against the limits of the check that made its model, and
derives no rows; one whose count crosses the step limit raises
`LimitError` and returns no answers, located at the query's first
literal, its message naming the query. When the rows limit is crossed, the error is located (R51)
at the rule that derived the row that crossed it; when the step limit
is crossed, at the rule or constraint whose atom examined the candidate
that crossed it. The message names that rule's relation or that
constraint's label. Whether a check crosses a limit, and which rule or
constraint it names, may depend on the order of statements and literals
(R46), since the order of a join and of a node's rules do; a test relies
only on the counts above as lower bounds. A check that reuses the results of an earlier
check (docs/design.md section 6.2) counts what the reused work counted
when it ran, so it crosses a limit, at the same rule or constraint,
exactly when a check of a fresh database stating the same rows in the
same order does.

## 15. Printing

**R61. Printing rows.** `Strata.dump(rows)` writes each row as a fact on
a line of its own: `name(column: value, ...).` with the columns in
declaration order, `, ` between them, and a line feed after each. Rows
are grouped by relation, the relations ordered by name (R11) and each
relation's rows ordered by R11. A symbol is written `:name`. A
string is written in double quotes with `"`, `\`, line feed, tab and
carriage return escaped as in R8 and every other character as itself.
An integer is written in the base in which the upper bound of its
column's interval is written (`0x` with lower-case digits, `0o`, `0b`
or decimal), following a domain column to the interval of its base
column; a negative value is `-` before the prefix. An integer column
without an interval writes decimal. Parsing the text gives the rows
back whenever it is within the source size limit of R1 (a dump that
is not stays readable only split between sources, and one row's text
cannot be split); anything but a row raises `ValueError`. A finding's `to_s` quotes
values the same way, then applies R53;
a violation's binding is written in the base of the first column the
variable fills in the constraint's text, and in decimal if it fills
none.

## Errors

| Error | Raised by | Rules |
|---|---|---|
| `SourceError` | building a program, database or query: a source not UTF-8, holding NUL, or too long | R1, R58 |
| `ParseError` | building a program, database or query: text outside the grammar | R2 to R9, R19, R21, R25, R32, R41, R46 |
| `ProgramError` | building a program, database or query: an ill-formed program | R12 to R15, R19, R21, R23 to R30, R38, R42, R45, R46, R47, R58 |
| `ValueError` | building a row, binding a query keyword or printing a statement's constant: not a Strata value; `Strata.dump` given anything but a row | R56, R58, R61 |
| `RowError` | an edit that changes nothing or names a relation it may not; `fetch` finding no row or several | R55, R57 |
| `Rejected` | `check!` on a database with findings | R54 |
| `LimitError` | building (R8, R59), checking or querying (R60) past a limit | R8, R59, R60 |

All descend from `Strata::Error`. Building stops at the first error, and
R46 says which one that is when there are several.

## Testing

The spec cases live in `test/spec/`: `case.rb` defines
`StrataSpec::Case` and documents the format, and each `cases_*.rb` file
defines one frozen array `StrataSpec::<NAME>_CASES` covering a group of
sections of this reference. A case holds the rule tag it tests, a title,
the rules source text, any facts sources, edits, a query, limits, and one
expected outcome: the rows of named relations, the complete ordered list
of findings with the skipped names, an error class with its stage, a
query's answers, or the text `Strata.dump` writes. A source is written as
a single-quoted heredoc where it can be, so its backslashes and `#`
reach Strata untouched, and as a double-quoted Ruby string where it needs
a character the ASCII-only source files cannot hold. Findings and rows
are plain hashes and arrays, so the expectations name no engine class;
they are written by hand from this reference, never from an engine's
output.

Ruby data was chosen over a separate data format because the values
Strata deals in (symbols, exact integers, UTF-8 strings) are Ruby's own
literals: a JSON or YAML file would need a convention to tell a symbol
from a string, and keeping the program beside its expectation lets a
reader check one against the other at a glance.
`test/test_strata_spec.rb` checks that every rule of this
reference has a case, that every case names an existing rule, and that
every case has a valid shape, and runs the cases against the engine.

## Decisions made here

These choices go beyond what docs/design.md settles, and are listed
so the owner can check each one.

1. Positions in `substr` and `index` count from 1, and `substr` clamps to
   the text (R37), as awklog does, so the tables' rules keep their
   arithmetic; `index(s, "")` is 1.
2. `lower` and `upper` change ASCII letters only (R37), so the result
   never depends on the Ruby version's Unicode tables and never changes
   length.
3. The function catalogue (R38) holds what the tables call, and five
   more for rules beyond them: `bor` and `bxor` complete `band`, and
   `string`, `hex` and `oct` write a value as text. The tables' two uses
   of awklog's `oct` report a mask in octal, which the design does with
   an octal interval instead. `matches` is left out, so no function takes
   a pattern. `min` and `max` are also two-argument functions (R36), which the
   first user's `rules/cadr.dl:199` and `rules/state-image.dl:149` need,
   and `cat` takes one or more arguments (`rules/state-image.dl:101-102`).
4. A failing expression is judged by "false beats failed" (R40): a
   binding with any false literal is dropped even if another literal
   failed. This is a stronger, order-free form of the design's "literals
   that cannot fail run before those that can".
5. `mod` takes the sign of the dividend (R34), to match truncating
   division.
6. Across base types integer < symbol < string (R11), needed only to
   order a misfit row.
7. Reserved words are only `if`, `not` and `mod` (R4); `relation` is a
   column name in five tables, so it and `forbid` are keywords only at
   the start of a statement.
8. A decimal literal with a leading zero is refused (R6), since Ruby
   reads `017` as octal; a negating `-` must touch its literal.
9. A string literal may not hold a raw line feed or a raw control
   character other than tab and carriage return, the escapes are exactly
   `\" \\ \n \t \r` (R8), the five the tables use, and a string from Ruby
   holds the string values of R10 (R56). So no string value holds NUL
   or a C0 control such as ESC, and `Strata.dump` always writes text
   that parses back. Non-ASCII characters, C1 controls included, are
   values; a report escapes them (R53), `Strata.dump` writes them as
   they are.
10. A variable with several assignment candidates is an error unless
    exactly one is an aggregate (R29), so which `=` binds never depends
    on text order; `n = count {...}, n = 0` keeps working. A query
    keyword binds its variable, so a `=` with it compares.
11. Aggregates stand only as `v = aggregate` and do not nest (R41); a
    variable shared with an aggregate must be bound outside it, and v
    and the results of other aggregates count as outside (R42).
12. One `Violation` per distinct combination of the constraint's variable
    values (R48); its `rows` come from the least matching combination.
13. Constraint labels may not equal a relation name (R47), so
    `Report#skipped` can list both kinds of name in one list (R50).
14. A skipped node reports nothing but `Restated` (R50), and a failed node
    reports nothing else (R40); `Restated` belongs to the statements, so
    it is always reported.
15. A key naming every column is refused for `lone` and `one` (R15), as
    is a repeated key; `some` and `one` with `per` take exactly one
    domain-typed column, as all the tables' uses do.
16. Findings have a total order (R52), so a negative test compares an
    exact list; that order, a violation's bindings and rows, and a
    duplicate's key follow the text, so the order independence of the
    design's section 4 covers rows and the set of findings (R46).
17. When building meets several errors, the stage decides which is raised
    (R46): source, then parse, then program.
18. Parse limits (body literals, declaration columns, expression depth,
    string length) raise
    `LimitError`, not `ParseError` (R8, R59), and parentheses count
    toward an expression's depth (R33); the source size limit raises
    `SourceError`, as the design's error table says.
19. `with` or `without` of a row given twice in one call, an edit of no
    row, and `replace(r, r)` are refused as no-op edits (R55); `without`
    removes every statement of a row.
20. The refused column names (R14) are the public methods of `Data`
    that Ruby itself defines, told by their source location, so a
    library such as `json`, `psych` or `pp` does not change them, plus the names beginning with `initialize`:
    `Data.define(:initialize)` builds a class whose rows cannot be
    constructed. A closed list adds the names of the conversion and
    dispatch protocols Ruby's core calls implicitly (`to_ary`, `to_str`,
    `coerce`, `method_missing` and the others of R14), since a row
    answering to one breaks ordinary operations on it.
21. A domain column prints in the base of the interval its domain chain
    ends in, the base being that of the interval's upper bound; a
    violation's binding prints in the base of the first column its
    variable fills; `Strata.dump` orders relations by name (R61).
22. Steps count every candidate row an atom examines, and only an atom's
    bound columns may narrow the candidates (R60), so a join that keeps
    nothing still crosses the step limit. The limits of R60 detect a
    runaway rule; they are not resource accounting, so a long string, a
    finding or an index costs nothing of its own. Tests rely only on the
    stated lower bounds. `shl` checks its count before shifting (R35).
23. A query's failing bindings give no answer rather than raising (R58);
    a query has no report to put a `Failure` in.
24. A row added by an edit is located at its Ruby call's file and line,
    column 0, a source given as text is named `(text)` and statements
    given as nodes `(statements)` (R51).
25. A declaration holds at most 256 columns (R59). A row class is
    `Data.define` over the column names, which Ruby takes as arguments,
    and on the Ruby 3.2 floor 200,000 of them overflow the VM stack; 256
    is the body limit and far above any table's width.
26. A misfit value binds no variable (R20): the node holding it is
    reported and its readers skipped anyway, and this keeps rules of the
    node itself from computing with, say, a symbol in arithmetic.
27. A query keyword counts as an occurrence outside braces, as a rule's
    head does, so it can reach inside an aggregate (R58); a query's answer
    members are refused as R14 refuses columns, since an answer is `Data`
    over them as a row is over its columns.
28. A model keeps the limits of the check that made it, and a query counts
    its own steps from zero against them, located in its own source named
    `(query)` (R58, R60); a query takes no limits argument.
29. The conversion to text is named `string`, after the type it gives,
    as awklog names its conversions `symbol` and `integer`. It takes all
    three base types, the identity on a string, so it is well typed
    whatever its argument holds. It fails only past the string size of
    R10, which a symbol's name has no bound to keep it under: a name
    that long is a mistake, and one failure in the function that builds
    the text costs less than a length bound on every name (R4). An integer
    converts in decimal whatever column it came from: a value in an
    expression carries no base, and `hex` and `oct` write the others.
30. `hex` and `oct` write lower-case digits, as R61 writes `0x` digits,
    and no prefix, which a rule adds with `cat` (R37). The width pads and
    never truncates, so no digit is lost. A negative value fails rather
    than giving a two's complement whose word size would be a choice, and
    a negative width fails as a bit function's negative operand does.
    Width 0 is allowed and pads nothing. The width's bound is the string
    size of R10, the bound every computed string obeys; awklog's narrower
    bounds of 16 and 22 digits would only refuse harmless fields.
