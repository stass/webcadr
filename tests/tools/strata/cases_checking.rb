# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

# Spec cases for LANGUAGE.md sections 10 to 15: constraints, checking and
# findings, edits, queries, limits and printing.

require_relative "case"

module StrataSpec
  REG = <<~'DL'
    relation reg(id: symbol, width: integer).
    relation io(reg: symbol).
    reg(id: :a, width: 16).
    reg(id: :b, width: 4).
    reg(id: :c, width: 32).
    reg(id: :d, width: 16).
    io(reg: :c).
  DL

  CHECKING_CASES = [
    Case.new(
      rule: :R47, title: "two constraints with one label are a program error",
      rules: "relation a(x: integer).\nforbid f if a(x: 1).\nforbid f if a(x: 2).\n",
      expect: { error: :ProgramError, stage: :program }
    ),
    Case.new(
      rule: :R47, title: "a label that names a relation is a program error",
      rules: "relation a(x: integer).\nforbid a if a(x: 1).\n",
      expect: { error: :ProgramError, stage: :program }
    ),
    Case.new(
      rule: :R47, title: "a reserved word is no label",
      rules: "relation a(x: integer).\nforbid not if a(x: 1).\n",
      expect: { error: :ParseError, stage: :program }
    ),

    Case.new(
      rule: :R48, title: "a violation keeps its bindings and the least matching rows",
      rules: <<~'DL',
        relation reg(id: symbol, addr: integer, width: integer).
        relation cite(fact: symbol, line: integer).
        reg(id: :a, addr: 4, width: 0).
        reg(id: :b, addr: 8, width: 16).
        cite(fact: :a, line: 20).
        cite(fact: :a, line: 10).
        forbid zero_width if reg(id:, width: 0), cite(fact: id).
      DL
      expect: { findings: [
        { violation: :zero_width, bindings: { id: :a },
          rows: [[:reg, { id: :a, addr: 4, width: 0 }], [:cite, { fact: :a, line: 10 }]],
          at: [7, 1] }
      ] }
    ),
    Case.new(
      rule: :R48, title: "violations order by their bindings in order of first appearance",
      rules: <<~'DL',
        relation r(k: symbol, v: integer).
        r(k: :b, v: 3).
        r(k: :a, v: 5).
        r(k: :c, v: 1).
        forbid big if r(v:, k:), d = v * 2, d > 4.
      DL
      expect: { findings: [
        { violation: :big, bindings: { v: 3, k: :b, d: 6 }, rows: [[:r, { k: :b, v: 3 }]] },
        { violation: :big, bindings: { v: 5, k: :a, d: 10 }, rows: [[:r, { k: :a, v: 5 }]] }
      ] }
    ),
    Case.new(
      rule: :R48, title: "a body without positive atoms has no rows",
      rules: "relation r(x: integer).\nforbid empty if n = count { r() }, n < 1.\n",
      expect: { findings: [{ violation: :empty, bindings: { n: 0 }, rows: [], at: [2, 1] }] }
    ),

    Case.new(
      rule: :R49, title: "independent parts of a program are all checked",
      rules: <<~'DL',
        relation a(x: 0..1).
        relation b(x: integer).
        a(x: 3).
        b(x: 1).
        forbid odd if b(x:), x mod 2 = 1.
      DL
      expect: { findings: [
        { misfit: [:a, { x: 3 }], column: :x, at: [3, 1] },
        { violation: :odd, bindings: { x: 1 }, rows: [[:b, { x: 1 }]], at: [5, 1] }
      ] }
    ),

    Case.new(
      rule: :R50, title: "what reads an unclean node is skipped, the rest is checked",
      rules: <<~'DL',
        relation a(x: 0..9).
        relation b(x: integer).
        relation c(x: integer).
        relation other(x: integer).
        a(x: 12).
        other(x: 1).
        b(x:) if a(x:).
        c(x:) if b(x:).
        forbid via_b if b(x:), x > 100.
        forbid on_other if other(x:), x > 0.
      DL
      expect: {
        findings: [
          { misfit: [:a, { x: 12 }], column: :x, at: [5, 1] },
          { violation: :on_other, bindings: { x: 1 }, rows: [[:other, { x: 1 }]], at: [10, 1] }
        ],
        skipped: %i[b c via_b]
      }
    ),
    Case.new(
      rule: :R50, title: "a restated row makes its relation unclean",
      rules: <<~'DL',
        relation a(x: integer).
        relation b(x: integer).
        a(x: 1).
        a(x: 1).
        b(x:) if a(x:).
      DL
      expect: { findings: [{ restated: [:a, { x: 1 }], first: [3, 1], at: [4, 1] }], skipped: %i[b] }
    ),
    Case.new(
      rule: :R50, title: "a skipped relation reports its restated rows and nothing else",
      rules: <<~'DL',
        relation a(x: 0..1).
        relation b(x: integer).
        a(x: 5).
        b(x: 7).
        b(x: 7).
        b(x: :s).
        b(x:) if a(x:).
      DL
      expect: {
        findings: [
          { misfit: [:a, { x: 5 }], column: :x, at: [3, 1] },
          { restated: [:b, { x: 7 }], first: [4, 1], at: [5, 1] }
        ],
        skipped: %i[b]
      }
    ),
    Case.new(
      rule: :R50, title: "a failed node skips its readers",
      rules: <<~'DL',
        relation p(n: integer, d: integer).
        relation q(n: integer, r: integer).
        relation s(n: integer).
        p(n: 6, d: 0).
        q(n:, r: n / d) if p(n:, d:).
        s(n:) if q(n:).
      DL
      expect: { findings: [{ failure: :/, operands: [6, 0], at: [5, 1] }], skipped: %i[s] }
    ),
    Case.new(
      rule: :R50, title: "a relation typed by an unclean domain is skipped",
      rules: <<~'DL',
        relation dev(name: symbol, n: 0..1).
        relation reg(dev: dev).
        dev(name: :a, n: 5).
        reg(dev: :zz).
      DL
      expect: { findings: [{ misfit: [:dev, { name: :a, n: 5 }], column: :n, at: [3, 1] }],
                skipped: %i[reg] }
    ),

    Case.new(
      rule: :R51, title: "findings sit at the declaration, the inner fact and the forbid keyword",
      rules: <<~'DL',
          relation r(k: symbol, v: integer) lone per k.
        relation e(id: symbol).
        relation n(e: e, v: 0..3).
        r(k: :a, v: 1).
        r(k: :a, v: 2).
        e(id: :x) {
            n(v: 9).
        }
          forbid named if e(id: :x).
      DL
      expect: { findings: [
        { duplicate: :r, key: { k: :a }, rows: [[:r, { k: :a, v: 1 }], [:r, { k: :a, v: 2 }]],
          at: [1, 3] },
        { misfit: [:n, { e: :x, v: 9 }], column: :v, at: [7, 5] },
        { violation: :named, bindings: {}, rows: [[:e, { id: :x }]], at: [9, 3] }
      ] }
    ),
    Case.new(
      rule: :R51, title: "a derived misfit sits at the first rule that derives it",
      rules: <<~'DL',
        relation a(x: integer).
        relation b(x: 0..5).
        a(x: 7).
        b(x:) if a(x:), x > 6.
        b(x:) if a(x:).
      DL
      expect: { findings: [{ misfit: [:b, { x: 7 }], column: :x, at: [4, 1] }] }
    ),
    Case.new(
      rule: :R51, title: "a misfit row both stated and derived sits at its statement",
      rules: <<~'DL',
        relation a(x: integer).
        relation b(x: 0..5).
        a(x: 7).
        b(x:) if a(x:).
        b(x: 7).
      DL
      expect: { findings: [{ misfit: [:b, { x: 7 }], column: :x, at: [5, 1] }] }
    ),

    Case.new(
      rule: :R52, title: "findings at one place order by kind, clause and key",
      rules: <<~'DL',
        relation d(name: symbol).
        relation f(d: d, o: integer, n: string) one per d, lone per (d, o).
        d(name: :p). d(name: :q). d(name: :r).
        f(d: :p, o: 1, n: "x").
        f(d: :p, o: 1, n: "y").
        f(d: :r, o: 2, n: "z").
        f(d: :r, o: 3, n: "w").
      DL
      expect: { findings: [
        { duplicate: :f, key: { d: :p },
          rows: [[:f, { d: :p, o: 1, n: "x" }], [:f, { d: :p, o: 1, n: "y" }]], at: [2, 1] },
        { duplicate: :f, key: { d: :r },
          rows: [[:f, { d: :r, o: 2, n: "z" }], [:f, { d: :r, o: 3, n: "w" }]], at: [2, 1] },
        { duplicate: :f, key: { d: :p, o: 1 },
          rows: [[:f, { d: :p, o: 1, n: "x" }], [:f, { d: :p, o: 1, n: "y" }]], at: [2, 1] },
        { missing: :f, key: { d: :q }, at: [2, 1] }
      ] }
    ),
    Case.new(
      rule: :R52, title: "a misfit precedes a dangling value of the same row",
      rules: <<~'DL',
        relation d(name: symbol).
        relation g(d: d, w: 0..3).
        g(d: :nope, w: 7).
      DL
      expect: { findings: [
        { misfit: [:g, { d: :nope, w: 7 }], column: :w, at: [3, 1] },
        { dangling: [:g, { d: :nope, w: 7 }], column: :d, at: [3, 1] }
      ] }
    ),
    Case.new(
      rule: :R52, title: "a rules source's findings precede a facts source's",
      rules: "relation a(x: 0..1).\nrelation b(x: 0..1).\n\n\na(x: 4).\n",
      facts: ["b(x: 4).\n"],
      expect: { findings: [
        { misfit: [:a, { x: 4 }], column: :x, at: [5, 1] },
        { misfit: [:b, { x: 4 }], column: :x, at: [1, 1] }
      ] }
    ),

    Case.new(
      rule: :R53, title: "a finding's text escapes control and non-ASCII bytes",
      rules: "relation a(x: string, n: 0..1).\na(x: \"\t\u00e9\", n: 5).\n",
      expect: { findings: [{ misfit: [:a, { x: "\t\u00e9", n: 5 }], column: :n, at: [2, 1] }],
                printable: true }
    ),
    Case.new(
      rule: :R54, title: "check! on a database with findings raises Rejected",
      rules: "relation a(x: 0..1).\na(x: 2).\n",
      expect: { error: :Rejected, stage: :check }
    ),
    Case.new(
      rule: :R54, title: "a model holds stated and derived rows and empty relations",
      rules: <<~'DL',
        relation a(x: integer).
        relation b(x: integer).
        relation e(x: integer).
        a(x: 1).
        b(x: x + 1) if a(x:).
      DL
      expect: { rows: { a: [{ x: 1 }], b: [{ x: 2 }], e: [] } }
    ),

    Case.new(
      rule: :R55, title: "with adds a row",
      rules: "relation r(x: integer) lone.\n",
      facts: ["r(x: 1).\n"],
      edits: [[:with, [:r, { x: 2 }]]],
      expect: { findings: [{ duplicate: :r, key: {}, rows: [[:r, { x: 1 }], [:r, { x: 2 }]] }] }
    ),
    Case.new(
      rule: :R55, title: "without removes a row",
      rules: "relation r(x: integer) one.\n",
      facts: ["r(x: 1).\n"],
      edits: [[:without, [:r, { x: 1 }]]],
      expect: { findings: [{ missing: :r, key: {} }] }
    ),
    Case.new(
      rule: :R55, title: "without removes every statement of a row",
      rules: "relation r(x: integer).\n",
      facts: ["r(x: 1).\nr(x: 1).\n"],
      edits: [[:without, [:r, { x: 1 }]]],
      expect: { rows: { r: [] } }
    ),
    Case.new(
      rule: :R55, title: "replace swaps one row for another",
      rules: "relation r(x: 0..9).\n",
      facts: ["r(x: 1).\n"],
      edits: [[:replace, [:r, { x: 1 }], [:r, { x: 12 }]]],
      expect: { findings: [{ misfit: [:r, { x: 12 }], column: :x }] }
    ),
    Case.new(
      rule: :R55, title: "with of a row already stated is refused",
      rules: "relation r(x: integer).\n",
      facts: ["r(x: 1).\n"],
      edits: [[:with, [:r, { x: 1 }]]],
      expect: { error: :RowError, stage: :edit }
    ),
    Case.new(
      rule: :R55, title: "with of one row twice in a call is refused",
      rules: "relation r(x: integer).\n",
      edits: [[:with, [:r, { x: 2 }], [:r, { x: 2 }]]],
      expect: { error: :RowError, stage: :edit }
    ),
    Case.new(
      rule: :R55, title: "without of a row not stated is refused",
      rules: "relation r(x: integer).\n",
      facts: ["r(x: 1).\n"],
      edits: [[:without, [:r, { x: 2 }]]],
      expect: { error: :RowError, stage: :edit }
    ),
    Case.new(
      rule: :R55, title: "replace of a row by itself is refused",
      rules: "relation r(x: integer).\n",
      facts: ["r(x: 1).\n"],
      edits: [[:replace, [:r, { x: 1 }], [:r, { x: 1 }]]],
      expect: { error: :RowError, stage: :edit }
    ),

    Case.new(
      rule: :R56, title: "nil is no value",
      rules: "relation r(x: integer).\n",
      edits: [[:with, [:r, { x: nil }]]],
      expect: { error: :ValueError, stage: :edit }
    ),
    Case.new(
      rule: :R56, title: "a float is no value",
      rules: "relation r(x: integer).\n",
      edits: [[:with, [:r, { x: 1.5 }]]],
      expect: { error: :ValueError, stage: :edit }
    ),
    Case.new(
      rule: :R56, title: "an integer of 2^64 is no value",
      rules: "relation r(x: integer).\n",
      edits: [[:with, [:r, { x: 2**64 }]]],
      expect: { error: :ValueError, stage: :edit }
    ),
    Case.new(
      rule: :R56, title: "a symbol the language cannot spell is no value",
      rules: "relation r(x: symbol).\n",
      edits: [[:with, [:r, { x: :Foo }]]],
      expect: { error: :ValueError, stage: :edit }
    ),
    Case.new(
      rule: :R56, title: "a string that is not UTF-8 is no value",
      rules: "relation r(x: string).\n",
      edits: [[:with, [:r, { x: "\xFF" }]]],
      expect: { error: :ValueError, stage: :edit }
    ),
    Case.new(
      rule: :R56, title: "a string in another encoding is no value",
      rules: "relation r(x: string).\n",
      edits: [[:with, [:r, { x: "\u00e9".b }]]],
      expect: { error: :ValueError, stage: :edit }
    ),
    Case.new(
      rule: :R56, title: "a string holding a control character is no value",
      rules: "relation r(x: string).\n",
      edits: [[:with, [:r, { x: "\e[2J" }]]],
      expect: { error: :ValueError, stage: :edit }
    ),
    Case.new(
      rule: :R56, title: "a string holding NUL is no value",
      rules: "relation r(x: string).\n",
      edits: [[:with, [:r, { x: "a\0b" }]]],
      expect: { error: :ValueError, stage: :edit }
    ),
    Case.new(
      rule: :R56, title: "a string holding line feed, tab and carriage return is a value",
      rules: "relation r(x: string).\n",
      edits: [[:with, [:r, { x: "a\nb\tc\r" }]]],
      expect: { rows: { r: [{ x: "a\nb\tc\r" }] } }
    ),
    Case.new(
      rule: :R56, title: "a US-ASCII string is a value",
      rules: "relation r(x: string).\n",
      edits: [[:with, [:r, { x: 16.to_s }]]],
      expect: { rows: { r: [{ x: "16" }] } }
    ),
    Case.new(
      rule: :R56, title: "a string over 65,536 bytes is no value",
      rules: "relation r(x: string).\n",
      edits: [[:with, [:r, { x: "y" * 65_537 }]]],
      expect: { error: :ValueError, stage: :edit }
    ),
    Case.new(
      rule: :R56, title: "a row missing a column is refused",
      rules: "relation r(x: integer, y: integer).\n",
      edits: [[:with, [:r, { x: 1 }]]],
      expect: { error: :ValueError, stage: :edit }
    ),
    Case.new(
      rule: :R56, title: "a value of the wrong base type is accepted and misfits",
      rules: "relation r(x: integer).\n",
      edits: [[:with, [:r, { x: :sym }]]],
      expect: { findings: [{ misfit: [:r, { x: :sym }], column: :x }] }
    ),

    Case.new(
      rule: :R57, title: "a derived relation cannot be edited",
      rules: "relation a(x: integer).\nrelation b(x: integer).\nb(x:) if a(x:).\n",
      edits: [[:with, [:b, { x: 1 }]]],
      expect: { error: :RowError, stage: :edit }
    ),
    Case.new(
      rule: :R57, title: "a relation a rules source states cannot be edited",
      rules: "relation k(x: symbol).\nk(x: :a).\n",
      edits: [[:with, [:k, { x: :b }]]],
      expect: { error: :RowError, stage: :edit }
    ),

    Case.new(
      rule: :R58, title: "a query binds keywords and answers its other variables in order",
      rules: REG,
      query: { text: "reg(id:, width: w), w > min, not io(reg: id)", bindings: { min: 8 } },
      expect: { answers: [{ id: :a, w: 16 }, { id: :d, w: 16 }] }
    ),
    Case.new(
      rule: :R58, title: "a query's answers are distinct",
      rules: REG,
      query: { text: "reg(width: w)", bindings: {} },
      expect: { answers: [{ w: 4 }, { w: 16 }, { w: 32 }] }
    ),
    Case.new(
      rule: :R58, title: "a keyword-bound variable on the left of an equality compares",
      rules: REG,
      query: { text: "reg(id:, width: w), x = w", bindings: { x: 16 } },
      expect: { answers: [{ id: :a, w: 16 }, { id: :d, w: 16 }] }
    ),
    Case.new(
      rule: :R58, title: "a failing binding gives no answer",
      rules: REG,
      query: { text: "reg(width: w), q = 64 / (w - 16)", bindings: {} },
      expect: { answers: [{ w: 4, q: -5 }, { w: 32, q: 4 }] }
    ),
    Case.new(
      rule: :R58, title: "a keyword naming no variable is a program error",
      rules: REG,
      query: { text: "reg(width: w)", bindings: { min: 8 } },
      expect: { error: :ProgramError, stage: :query }
    ),
    Case.new(
      rule: :R58, title: "a keyword of the wrong base type is a program error",
      rules: REG,
      query: { text: "reg(width: w), w > min", bindings: { min: :eight } },
      expect: { error: :ProgramError, stage: :query }
    ),
    Case.new(
      rule: :R58, title: "a keyword that is no value is a value error",
      rules: REG,
      query: { text: "reg(width: w), w > min", bindings: { min: 1.5 } },
      expect: { error: :ValueError, stage: :query }
    ),
    Case.new(
      rule: :R58, title: "a query outside the grammar is a parse error",
      rules: REG,
      query: { text: "reg(width: w) if", bindings: {} },
      expect: { error: :ParseError, stage: :query }
    ),

    Case.new(
      rule: :R59, title: "a body of 256 literals is accepted",
      rules: "relation a(x: integer).\nforbid big if #{(['a(x: 1)'] * 256).join(', ')}.\n",
      expect: { rows: { a: [] } }
    ),
    Case.new(
      rule: :R59, title: "a body of 257 literals is a limit error",
      rules: "relation a(x: integer).\nforbid big if #{(['a(x: 1)'] * 257).join(', ')}.\n",
      expect: { error: :LimitError, stage: :program }
    ),
    Case.new(
      rule: :R59, title: "an expression of depth 32 is accepted",
      rules: "relation s(x: integer).\nrelation a(x: integer).\ns(x: 0).\n" \
             "a(x: y#{' + 1' * 31}) if s(x: y).\n",
      expect: { rows: { a: [{ x: 31 }] } }
    ),
    Case.new(
      rule: :R59, title: "an expression of depth 33 is a limit error",
      rules: "relation s(x: integer).\nrelation a(x: integer).\ns(x: 0).\n" \
             "a(x: y#{' + 1' * 32}) if s(x: y).\n",
      expect: { error: :LimitError, stage: :program }
    ),

    Case.new(
      rule: :R59, title: "parentheses count toward depth: 31 pairs are accepted",
      rules: "relation s(x: integer).\ns(x: 0).\n" \
             "forbid f if s(x: y), y = #{'(' * 31}1#{')' * 31}.\n",
      expect: { rows: { s: [{ x: 0 }] } }
    ),
    Case.new(
      rule: :R59, title: "parentheses count toward depth: 32 pairs are a limit error",
      rules: "relation s(x: integer).\ns(x: 0).\n" \
             "forbid f if s(x: y), y = #{'(' * 32}1#{')' * 32}.\n",
      expect: { error: :LimitError, stage: :program }
    ),
    Case.new(
      rule: :R59, title: "a declaration of 256 columns is accepted",
      rules: "relation w(#{(1..256).map { "c#{_1}: integer" }.join(', ')}).\n",
      expect: { rows: { w: [] } }
    ),
    Case.new(
      rule: :R59, title: "a declaration of 257 columns is a limit error",
      rules: "relation w(#{(1..257).map { "c#{_1}: integer" }.join(', ')}).\n",
      expect: { error: :LimitError, stage: :program }
    ),
    Case.new(
      rule: :R59, title: "a parse error after a declaration of too many columns wins",
      rules: "relation w(#{(1..257).map { "c#{_1}: integer" }.join(', ')}).\nw(c1: 1 1).\n",
      expect: { error: :ParseError, stage: :program }
    ),
    Case.new(
      rule: :R60, title: "more stored rows than the cell limit is a limit error",
      rules: "relation edge(from: integer, to: integer).\n" \
             "relation path(from: integer, to: integer).\n" \
             "#{(1..20).map { "edge(from: #{_1 - 1}, to: #{_1}).\n" }.join}" \
             "path(from:, to:) if edge(from:, to:).\n" \
             "path(from:, to:) if path(from:, to: mid), edge(from: mid, to:).\n",
      limits: { cells: 100 },
      expect: { error: :LimitError, stage: :check }
    ),
    Case.new(
      rule: :R60, title: "more satisfying bindings than the step limit is a limit error",
      rules: "relation a(x: integer).\nrelation b(y: integer).\n" \
             "#{(1..40).map { "a(x: #{_1}).\nb(y: #{_1}).\n" }.join}" \
             "forbid pair if a(x:), b(y:).\n",
      limits: { steps: 1000 },
      expect: { error: :LimitError, stage: :check }
    ),

    Case.new(
      rule: :R60, title: "a join that keeps nothing still counts its candidate rows",
      rules: "relation a(x: integer).\nrelation b(y: integer).\n" \
             "#{(1..40).map { "a(x: #{_1}).\nb(y: #{_1}).\n" }.join}" \
             "forbid far if a(x:), b(y:), y > x + 1000.\n",
      limits: { steps: 1000 },
      expect: { error: :LimitError, stage: :check }
    ),
    Case.new(
      rule: :R60, title: "long strings count toward the cell limit by size",
      rules: "relation t(id: integer, s: string).\n" \
             "#{(1..10).map { "t(id: #{_1}, s: \"#{'y' * 60_000}\").\n" }.join}",
      limits: { cells: 100 },
      expect: { error: :LimitError, stage: :check }
    ),
    Case.new(
      rule: :R61, title: "dump writes each integer in its interval's base",
      rules: <<~'DL',
        relation base(a: 0o0..0o777).
        relation reg(id: symbol, addr: 0o0..0o77777777, mask: 0x0..0xFFFF, bits: 0b0..0b1111,
                     n: -9..9, s: string, b: base, w: integer).
        base(a: 0o17).
        reg(id: :r, addr: 0o764104, mask: 0xBEEF, bits: 0b101, n: -3, s: "q\"\\", b: 15, w: 0x10).
      DL
      expect: { dump: { relation: :reg,
                        text: 'reg(id: :r, addr: 0o764104, mask: 0xbeef, bits: 0b101, ' \
                              'n: -3, s: "q\"\\\\", b: 0o17, w: 16).' + "\n" } }
    ),
    Case.new(
      rule: :R61, title: "dump writes negative values, escapes and rows in order",
      rules: <<~'DL',
        relation v(k: symbol, x: -0o10..0o10, t: string).
        v(k: :b, x: 7, t: "tab\tend").
        v(k: :a, x: -8, t: "line\nfeed\r").
      DL
      expect: { dump: { relation: :v,
                        text: 'v(k: :a, x: -0o10, t: "line\nfeed\r").' + "\n" \
                              'v(k: :b, x: 0o7, t: "tab\tend").' + "\n" } }
    )
  ].freeze
end
