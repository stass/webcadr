# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

# Spec cases for LANGUAGE.md section 5: rules, atoms, variables, safety,
# assignment, typing, negation and comparisons.

require_relative "case"

module StrataSpec
  RULE_CASES = [
    Case.new(
      rule: :R24, title: "a head missing a column is a program error",
      rules: <<~'DL',
        relation a(x: integer, y: integer).
        relation b(x: integer).
        b(x: 1).
        a(x:) if b(x:).
      DL
      expect: { error: :ProgramError, stage: :program }
    ),
    Case.new(
      rule: :R24, title: "a head with an unknown column is a program error",
      rules: <<~'DL',
        relation a(x: integer).
        relation b(x: integer).
        a(x:, z: 1) if b(x:).
      DL
      expect: { error: :ProgramError, stage: :program }
    ),
    Case.new(
      rule: :R24, title: "head columns take expressions and the shorthand",
      rules: <<~'DL',
        relation reg(id: symbol, address: integer).
        relation range(id: symbol, first: integer, last: integer).
        reg(id: :a, address: 8).
        range(id:, first: address, last: address + 1) if reg(id:, address:).
      DL
      expect: { rows: { range: [{ id: :a, first: 8, last: 9 }] } }
    ),
    Case.new(
      rule: :R24, title: "an empty body is a parse error",
      rules: "relation a(x: integer).\na(x: 1) if .\n",
      expect: { error: :ParseError, stage: :program }
    ),

    Case.new(
      rule: :R25, title: "columns left out of an atom match any value",
      rules: <<~'DL',
        relation reg(id: symbol, dev: symbol, width: integer).
        relation has_reg(dev: symbol).
        reg(id: :a, dev: :iob, width: 16).
        reg(id: :b, dev: :iob, width: 8).
        reg(id: :c, dev: :tv, width: 8).
        has_reg(dev:) if reg(dev:).
      DL
      expect: { rows: { has_reg: [{ dev: :iob }, { dev: :tv }] } }
    ),
    Case.new(
      rule: :R25, title: "a variable shared by two atoms joins them",
      rules: <<~'DL',
        relation dev(name: symbol, bus: symbol).
        relation reg(id: symbol, dev: symbol).
        relation on_bus(id: symbol, bus: symbol).
        dev(name: :iob, bus: :xbus).
        dev(name: :tv, bus: :unibus).
        reg(id: :a, dev: :iob).
        reg(id: :b, dev: :tv).
        reg(id: :c, dev: :none).
        on_bus(id:, bus:) if reg(id:, dev: d), dev(name: d, bus:).
      DL
      expect: { rows: { on_bus: [{ id: :a, bus: :xbus }, { id: :b, bus: :unibus }] } }
    ),
    Case.new(
      rule: :R25, title: "a variable in two columns of one atom requires equal values",
      rules: <<~'DL',
        relation pair(a: integer, b: integer).
        relation diag(x: integer).
        pair(a: 1, b: 1).
        pair(a: 1, b: 2).
        pair(a: 3, b: 3).
        diag(x:) if pair(a: x, b: x).
      DL
      expect: { rows: { diag: [{ x: 1 }, { x: 3 }] } }
    ),
    Case.new(
      rule: :R25, title: "a negative constant in an atom selects rows",
      rules: <<~'DL',
        relation v(x: integer, s: integer).
        relation neg(x: integer).
        v(x: 1, s: -1).
        v(x: 2, s: 1).
        neg(x:) if v(x:, s: -1).
      DL
      expect: { rows: { neg: [{ x: 1 }] } }
    ),
    Case.new(
      rule: :R25, title: "an atom without columns holds when the relation has a row",
      rules: <<~'DL',
        relation r(x: integer).
        relation e(x: integer).
        relation flag(on: symbol).
        r(x: 3).
        flag(on: :r) if r().
        flag(on: :e) if e().
      DL
      expect: { rows: { flag: [{ on: :r }] } }
    ),
    Case.new(
      rule: :R25, title: "an expression as a term of a body atom is a parse error",
      rules: <<~'DL',
        relation a(x: integer).
        relation b(x: integer).
        b(x:) if a(x: x + 1).
      DL
      expect: { error: :ParseError, stage: :program }
    ),
    Case.new(
      rule: :R25, title: "an unknown column in a body atom is a program error",
      rules: <<~'DL',
        relation a(x: integer).
        relation b(x: integer).
        b(x:) if a(x:, y: 1).
      DL
      expect: { error: :ProgramError, stage: :program }
    ),

    Case.new(
      rule: :R25, title: "a literal starting with a call is an expression, not an atom",
      rules: <<~'DL',
        relation t(s: string).
        t(s: "abc").
        forbid no_x if t(s:), index(s, "x") = 0.
      DL
      expect: { findings: [{ violation: :no_x, bindings: { s: "abc" }, rows: [[:t, { s: "abc" }]] }] }
    ),
    Case.new(
      rule: :R26, title: "a recursive rule reaches its least fixpoint",
      rules: <<~'DL',
        relation edge(from: symbol, to: symbol).
        relation path(from: symbol, to: symbol).
        edge(from: :a, to: :b).
        edge(from: :b, to: :c).
        edge(from: :c, to: :a).
        path(from:, to:) if edge(from:, to:).
        path(from:, to:) if path(from:, to: mid), edge(from: mid, to:).
      DL
      expect: { rows: { path: %i[a b c].product(%i[a b c]).map { |f, t| { from: f, to: t } } } }
    ),
    Case.new(
      rule: :R26, title: "a row derived twice or both stated and derived is one row",
      rules: <<~'DL',
        relation a(x: integer).
        relation b(x: integer).
        a(x: 1).
        a(x: 2).
        b(x: 1).
        b(x: 3 - x) if a(x:).
      DL
      expect: { rows: { b: [{ x: 1 }, { x: 2 }] } }
    ),

    Case.new(
      rule: :R27, title: "a variable used once in a rule is a program error",
      rules: <<~'DL',
        relation a(x: integer, y: integer).
        relation b(x: integer).
        b(x:) if a(x:, y:).
      DL
      expect: { error: :ProgramError, stage: :program }
    ),
    Case.new(
      rule: :R27, title: "a variable used once in a constraint is a column of the report",
      rules: <<~'DL',
        relation a(x: integer, y: integer).
        a(x: 1, y: 2).
        forbid any if a(x:, y:).
      DL
      expect: { findings: [
        { violation: :any, bindings: { x: 1, y: 2 }, rows: [[:a, { x: 1, y: 2 }]], at: [3, 1] }
      ] }
    ),
    Case.new(
      rule: :R27, title: "a variable local to an aggregate used once is a program error",
      rules: <<~'DL',
        relation a(x: integer).
        relation n(v: integer).
        n(v:) if v = count { a(x:) }.
      DL
      expect: { error: :ProgramError, stage: :program }
    ),
    Case.new(
      rule: :R27, title: "a name used once in each of two aggregates is used once in each scope",
      rules: <<~'DL',
        relation a(x: integer).
        relation n(v: integer, w: integer).
        n(v:, w:) if v = count { a(x:) }, w = count { a(x:) }.
      DL
      expect: { error: :ProgramError, stage: :program }
    ),

    Case.new(
      rule: :R28, title: "a variable only in a negated atom is unsafe",
      rules: "relation a(x: integer).\nforbid f if not a(x:).\n",
      expect: { error: :ProgramError, stage: :program }
    ),
    Case.new(
      rule: :R28, title: "a variable only in a comparison and the head is unsafe",
      rules: <<~'DL',
        relation a(x: integer).
        relation b(x: integer).
        b(x: y) if a(x: z), y > z.
      DL
      expect: { error: :ProgramError, stage: :program }
    ),
    Case.new(
      rule: :R28, title: "a variable only in the head is unsafe",
      rules: <<~'DL',
        relation a(x: integer).
        relation pair(a: integer, b: integer).
        pair(a: y, b: y) if a(x: 1).
      DL
      expect: { error: :ProgramError, stage: :program }
    ),

    Case.new(
      rule: :R29, title: "an equality with a fresh variable on the left assigns it",
      rules: <<~'DL',
        relation a(x: integer).
        relation sq(x: integer, y: integer).
        a(x: 3).
        a(x: -2).
        sq(x:, y:) if a(x:), y = x * x.
      DL
      expect: { rows: { sq: [{ x: -2, y: 4 }, { x: 3, y: 9 }] } }
    ),
    Case.new(
      rule: :R29, title: "an assignment may read another assignment",
      rules: <<~'DL',
        relation a(x: integer).
        relation b(x: integer, z: integer).
        a(x: 1).
        b(x:, z:) if a(x:), z = y * 2, y = x + 1.
      DL
      expect: { rows: { b: [{ x: 1, z: 4 }] } }
    ),
    Case.new(
      rule: :R29, title: "two non-aggregate candidates for one variable are a program error",
      rules: <<~'DL',
        relation a(x: integer).
        relation b(x: integer).
        b(x: y) if a(x:), y = x + 1, y = x * 2.
      DL
      expect: { error: :ProgramError, stage: :program }
    ),
    Case.new(
      rule: :R29, title: "an aggregate candidate binds and the other candidates compare",
      rules: <<~'DL',
        relation a(x: integer).
        forbid none if n = count { a() }, n = 0.
      DL
      expect: { findings: [{ violation: :none, bindings: { n: 0 }, rows: [] }] }
    ),
    Case.new(
      rule: :R29, title: "a cycle of assignments is a program error",
      rules: <<~'DL',
        relation a(x: integer).
        relation b(x: integer).
        b(x:) if a(x: w), x = y + w, y = x - 1.
      DL
      expect: { error: :ProgramError, stage: :program }
    ),
    Case.new(
      rule: :R29, title: "an equality with the fresh variable on the right does not assign",
      rules: <<~'DL',
        relation a(x: integer).
        relation b(x: integer).
        b(x: y) if a(x:), x + 1 = y.
      DL
      expect: { error: :ProgramError, stage: :program }
    ),
    Case.new(
      rule: :R29, title: "an equality between bound variables compares",
      rules: <<~'DL',
        relation a(x: integer, y: integer).
        relation same(x: integer).
        a(x: 1, y: 1).
        a(x: 2, y: 3).
        same(x:) if a(x:, y:), x = y.
      DL
      expect: { rows: { same: [{ x: 1 }] } }
    ),

    Case.new(
      rule: :R30, title: "a variable filling columns of two base types is a program error",
      rules: <<~'DL',
        relation a(x: integer).
        relation s(name: symbol).
        relation b(x: integer).
        b(x:) if a(x:), s(name: x).
      DL
      expect: { error: :ProgramError, stage: :program }
    ),
    Case.new(
      rule: :R30, title: "a constant of the wrong base type in an atom is a program error",
      rules: <<~'DL',
        relation a(x: integer, tag: symbol).
        relation b(x: integer).
        b(x:) if a(x:, tag: "t").
      DL
      expect: { error: :ProgramError, stage: :program }
    ),
    Case.new(
      rule: :R30, title: "a head expression of the wrong base type is a program error",
      rules: <<~'DL',
        relation a(x: integer).
        relation b(x: integer).
        b(x: :s) if a(x: 1).
      DL
      expect: { error: :ProgramError, stage: :program }
    ),
    Case.new(
      rule: :R30, title: "a comparison between two base types is a program error",
      rules: "relation a(x: integer).\nforbid f if a(x:), x = :one.\n",
      expect: { error: :ProgramError, stage: :program }
    ),
    Case.new(
      rule: :R30, title: "arithmetic on a string is a program error",
      rules: <<~'DL',
        relation t(s: string).
        relation b(n: integer).
        b(n: s + 1) if t(s:).
      DL
      expect: { error: :ProgramError, stage: :program }
    ),
    Case.new(
      rule: :R30, title: "a constant outside a column's interval in a body atom matches nothing",
      rules: <<~'DL',
        relation r(w: 1..8).
        relation hit(w: integer).
        r(w: 3).
        hit(w: 1) if r(w: 99).
      DL
      expect: { rows: { hit: [] } }
    ),

    Case.new(
      rule: :R31, title: "a negated atom with columns left out means no row with these values",
      rules: <<~'DL',
        relation reg(id: symbol, addr: integer).
        relation last(reg: symbol, addr: integer).
        relation range(id: symbol, first: integer, last: integer).
        reg(id: :a, addr: 1).
        reg(id: :b, addr: 4).
        last(reg: :b, addr: 7).
        range(id:, first: addr, last: addr) if reg(id:, addr:), not last(reg: id).
        range(id:, first:, last:) if reg(id:, addr: first), last(reg: id, addr: last).
      DL
      expect: { rows: { range: [{ id: :a, first: 1, last: 1 }, { id: :b, first: 4, last: 7 }] } }
    ),
    Case.new(
      rule: :R31, title: "a negated atom may hold constants",
      rules: <<~'DL',
        relation slot(n: integer).
        relation used(n: integer, by: symbol).
        relation free(n: integer).
        slot(n: 1).
        slot(n: 2).
        slot(n: 3).
        used(n: 1, by: :sys).
        used(n: 2, by: :user).
        free(n:) if slot(n:), not used(n:, by: :sys).
      DL
      expect: { rows: { free: [{ n: 2 }, { n: 3 }] } }
    ),

    Case.new(
      rule: :R32, title: "strings and symbols compare by code point",
      rules: <<~'DL',
        relation w(s: string, y: symbol).
        relation lt(s: string, y: symbol).
        w(s: "apple", y: :b).
        w(s: "Banana", y: :a).
        w(s: "cherry", y: :c).
        lt(s:, y:) if w(s:, y:), s < "b", y >= :b.
      DL
      expect: { rows: { lt: [{ s: "apple", y: :b }] } }
    ),
    Case.new(
      rule: :R32, title: "the six comparison operators on integers",
      rules: <<~'DL',
        relation n(x: integer).
        relation c(op: symbol, x: integer).
        n(x: 1).
        n(x: 2).
        n(x: 3).
        c(op: :eq, x:) if n(x:), x = 2.
        c(op: :ne, x:) if n(x:), x != 2.
        c(op: :lt, x:) if n(x:), x < 2.
        c(op: :le, x:) if n(x:), x <= 2.
        c(op: :gt, x:) if n(x:), x > 2.
        c(op: :ge, x:) if n(x:), x >= 2.
      DL
      expect: { rows: { c: [
        { op: :eq, x: 2 }, { op: :ge, x: 2 }, { op: :ge, x: 3 }, { op: :gt, x: 3 },
        { op: :le, x: 1 }, { op: :le, x: 2 }, { op: :lt, x: 1 },
        { op: :ne, x: 1 }, { op: :ne, x: 3 }
      ] } }
    ),
    Case.new(
      rule: :R32, title: "a chained comparison is a parse error",
      rules: "relation a(x: integer).\nforbid f if a(x:), 1 < x < 3.\n",
      expect: { error: :ParseError, stage: :program }
    )
  ].freeze
end
