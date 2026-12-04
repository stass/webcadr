# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

# Spec cases for LANGUAGE.md sections 8 and 9: aggregates, the dependency
# graph and stratification.

require_relative "case"

module StrataSpec
  AGGREGATE_CASES = [
    Case.new(
      rule: :R41, title: "the four aggregates fold per value of a shared variable",
      rules: <<~'DL',
        relation dev(name: symbol).
        relation field(dev: symbol, ord: integer, count: integer).
        relation stats(dev: symbol, n: integer, words: integer, lo: integer, hi: integer).
        dev(name: :a).
        dev(name: :b).
        field(dev: :a, ord: 0, count: 2).
        field(dev: :a, ord: 1, count: 2).
        field(dev: :a, ord: 2, count: 5).
        stats(dev: name, n:, words:, lo:, hi:) if dev(name:), n = count { field(dev: name) },
            words = sum(count) { field(dev: name, count:) },
            lo = min(o) { field(dev: name, ord: o) }, hi = max(o) { field(dev: name, ord: o) }.
      DL
      expect: { rows: { stats: [{ dev: :a, n: 3, words: 9, lo: 0, hi: 2 }] } }
    ),
    Case.new(
      rule: :R41, title: "an aggregate whose variable is bound tests equality",
      rules: <<~'DL',
        relation dev(name: symbol).
        relation declared(dev: symbol, n: integer).
        relation field(dev: symbol, ord: integer).
        relation ok(dev: symbol).
        dev(name: :a).
        dev(name: :b).
        declared(dev: :a, n: 2).
        declared(dev: :b, n: 1).
        field(dev: :a, ord: 0).
        field(dev: :a, ord: 1).
        field(dev: :b, ord: 0).
        field(dev: :b, ord: 1).
        ok(dev: name) if dev(name:), declared(dev: name, n:), n = count { field(dev: name) }.
      DL
      expect: { rows: { ok: [{ dev: :a }] } }
    ),
    Case.new(
      rule: :R41, title: "an aggregate's own variable inside its braces is shared",
      rules: <<~'DL',
        relation d(n: integer).
        relation a(x: integer).
        relation ok(n: integer).
        d(n: 1).
        a(x: 1).
        a(x: 2).
        ok(n:) if d(n:), n = count { a(x: n) }.
      DL
      expect: { rows: { ok: [{ n: 1 }] } }
    ),
    Case.new(
      rule: :R41, title: "an aggregate in a head is a parse error",
      rules: <<~'DL',
        relation a(x: integer).
        relation total(n: integer).
        total(n: count { a() }) if a(x: 1).
      DL
      expect: { error: :ParseError, stage: :program }
    ),
    Case.new(
      rule: :R41, title: "an aggregate on the right of a comparison is a parse error",
      rules: "relation a(x: integer).\nforbid f if a(x:), x < count { a() }.\n",
      expect: { error: :ParseError, stage: :program }
    ),
    Case.new(
      rule: :R41, title: "an aggregate inside another's braces is a parse error",
      rules: <<~'DL',
        relation a(x: integer).
        forbid f if n = count { a(x:), m = count { a(x:) } }, n > 0.
      DL
      expect: { error: :ParseError, stage: :program }
    ),

    Case.new(
      rule: :R42, title: "a shared variable not bound outside the braces is a program error",
      rules: <<~'DL',
        relation a(x: integer).
        forbid f if n = count { a(x: y) }, y > 2.
      DL
      expect: { error: :ProgramError, stage: :program }
    ),
    Case.new(
      rule: :R42, title: "a variable in the head and the braces only is shared and unbound",
      rules: <<~'DL',
        relation a(x: integer).
        relation t(x: integer, n: integer).
        t(x:, n:) if n = count { a(x:) }.
      DL
      expect: { error: :ProgramError, stage: :program }
    ),
    Case.new(
      rule: :R42, title: "the variable a sum folds must be local",
      rules: <<~'DL',
        relation a(x: integer).
        relation t(x: integer, s: integer).
        t(x:, s:) if a(x:), s = sum(x) { a(x:) }.
      DL
      expect: { error: :ProgramError, stage: :program }
    ),

    Case.new(
      rule: :R42, title: "one aggregate's result is shared with another's braces",
      rules: <<~'DL',
        relation a(x: integer).
        relation b(y: integer).
        relation r(n: integer).
        a(x: 1).
        b(y: 1).
        r(n:) if m = count { b() }, n = count { a(x: m) }.
      DL
      expect: { rows: { r: [{ n: 1 }] } }
    ),
    Case.new(
      rule: :R43, title: "a fold counts solutions, not distinct values",
      rules: <<~'DL',
        relation f(dev: symbol, ord: integer, count: integer).
        relation words(n: integer).
        f(dev: :a, ord: 0, count: 2).
        f(dev: :a, ord: 1, count: 2).
        words(n:) if n = sum(c) { f(count: c) }.
      DL
      expect: { rows: { words: [{ n: 4 }] } }
    ),
    Case.new(
      rule: :R43, title: "folds over no solutions, and over one without atoms",
      rules: <<~'DL',
        relation e(x: integer).
        relation res(k: symbol, v: integer).
        res(k: :count, v:) if v = count { e() }.
        res(k: :sum, v:) if v = sum(x) { e(x:) }.
        res(k: :min, v:) if v = min(x) { e(x:) }.
        res(k: :const, v:) if v = count { 1 < 2 }.
      DL
      expect: { rows: { res: [{ k: :const, v: 1 }, { k: :count, v: 0 }, { k: :sum, v: 0 }] } }
    ),
    Case.new(
      rule: :R43, title: "min and max order symbols and strings by code point",
      rules: <<~'DL',
        relation name(s: string, y: symbol).
        relation ends(lo: string, hi: symbol).
        name(s: "beta", y: :b).
        name(s: "Zeta", y: :z).
        name(s: "alpha", y: :a).
        ends(lo:, hi:) if lo = min(s) { name(s:) }, hi = max(y) { name(y:) }.
      DL
      expect: { rows: { ends: [{ lo: "Zeta", hi: :z }] } }
    ),
    Case.new(
      rule: :R43, title: "inner negations and comparisons filter the solutions",
      rules: <<~'DL',
        relation reg(id: symbol, w: integer).
        relation io(reg: symbol).
        relation wide(n: integer).
        reg(id: :a, w: 16).
        reg(id: :b, w: 32).
        reg(id: :c, w: 4).
        io(reg: :b).
        wide(n:) if n = count { reg(id:, w:), w > 8, not io(reg: id) }.
      DL
      expect: { rows: { wide: [{ n: 1 }] } }
    ),
    Case.new(
      rule: :R43, title: "a failing inner binding fails the aggregate",
      rules: <<~'DL',
        relation p(a: integer, b: integer).
        relation t(n: integer).
        p(a: 4, b: 2).
        p(a: 4, b: 0).
        t(n:) if n = count { p(a:, b:), a / b > 0 }.
      DL
      expect: { findings: [{ failure: :/, operands: [4, 0], at: [5, 1] }] }
    ),
    Case.new(
      rule: :R43, title: "a fold over a join counts each combination",
      rules: <<~'DL',
        relation f(dev: symbol, ord: integer).
        relation g(dev: symbol, tag: symbol).
        relation n(v: integer).
        f(dev: :a, ord: 0).
        f(dev: :a, ord: 1).
        g(dev: :a, tag: :x).
        g(dev: :a, tag: :y).
        g(dev: :b, tag: :z).
        n(v:) if v = count { f(dev: d), g(dev: d) }.
      DL
      expect: { rows: { n: [{ v: 4 }] } }
    ),

    Case.new(
      rule: :R44, title: "a domain is complete before the rows it types are checked",
      rules: <<~'DL',
        relation src(x: symbol).
        relation known(x: symbol).
        relation use(x: known).
        src(x: :a).
        known(x:) if src(x:).
        use(x: :a).
        use(x: :b).
      DL
      expect: { findings: [{ dangling: [:use, { x: :b }], column: :x, at: [7, 1] }] }
    ),
    Case.new(
      rule: :R44, title: "mutually recursive relations reach their joint fixpoint",
      rules: <<~'DL',
        relation even(n: 0..10).
        relation odd(n: 0..10).
        even(n: 0).
        odd(n: n + 1) if even(n:), n < 10.
        even(n: n + 1) if odd(n:), n < 10.
      DL
      expect: { rows: { even: [0, 2, 4, 6, 8, 10].map { { n: _1 } },
                        odd: [1, 3, 5, 7, 9].map { { n: _1 } } } }
    ),

    Case.new(
      rule: :R45, title: "negation inside a node is a program error",
      rules: <<~'DL',
        relation s(x: integer).
        relation a(x: integer).
        relation b(x: integer).
        s(x: 1).
        a(x:) if s(x:), not b(x:).
        b(x:) if s(x:), not a(x:).
      DL
      expect: { error: :ProgramError, stage: :program }
    ),
    Case.new(
      rule: :R45, title: "an aggregate over its own node is a program error",
      rules: <<~'DL',
        relation s(x: integer).
        relation c(n: integer).
        s(x: 1).
        c(n:) if s(x: n), m = count { c(n: k), k > 0 }, n > m.
      DL
      expect: { error: :ProgramError, stage: :program }
    ),
    Case.new(
      rule: :R45, title: "a typing edge closes a cycle through negation",
      rules: <<~'DL',
        relation base(x: symbol).
        relation d(x: symbol).
        relation r(x: d).
        base(x: :a).
        d(x:) if base(x:), not r(x:).
      DL
      expect: { error: :ProgramError, stage: :program }
    ),

    Case.new(
      rule: :R46, title: "statement, literal and column order do not change the rows",
      rules: <<~'DL',
        q(r: n / d, n:) if d != 0, p(d:, n:).
        range(last: a, id:, first: a) if not last(reg: id), reg(addr: a, id:).
        reg(addr: 4, id: :b).
        last(addr: 7, reg: :b).
        reg(id: :a, addr: 1).
        p(d: 0, n: 6).
        p(n: 6, d: 3).
        relation range(id: symbol, first: integer, last: integer).
        relation last(reg: symbol, addr: integer).
        relation reg(id: symbol, addr: integer).
        relation q(n: integer, r: integer).
        relation p(n: integer, d: integer).
      DL
      expect: { rows: { range: [{ id: :a, first: 1, last: 1 }], q: [{ n: 6, r: 2 }] } }
    ),
    Case.new(
      rule: :R46, title: "a parse error anywhere is raised before a program error earlier in the text",
      rules: "relation a(x: integer).\nb(x: 1).\na(x: 1 1).\n",
      expect: { error: :ParseError, stage: :program }
    )
  ].freeze
end
