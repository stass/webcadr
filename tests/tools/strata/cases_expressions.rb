# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

# Spec cases for LANGUAGE.md sections 6 and 7: expressions, the function
# catalogue and failures.

require_relative "case"

module StrataSpec
  BIG = 18_446_744_073_709_551_615 # 2^64 - 1, the largest integer
  LONG = "y" * 40_000

  EXPRESSION_CASES = [
    Case.new(
      rule: :R33, title: "precedence and grouping of the operators",
      rules: <<~'DL',
        relation one(x: integer).
        relation v(id: symbol, n: integer).
        one(x: 1).
        v(id: :p, n: 2 + 3 * 4 * x) if one(x:).
        v(id: :l, n: 10 - 4 - 3 * x) if one(x:).
        v(id: :g, n: (10 - 4) * x - -2) if one(x:).
        v(id: :m, n: 7 mod 4 * 3 * x) if one(x:).
        v(id: :u, n: -x * 3) if one(x:).
      DL
      expect: { rows: { v: [
        { id: :g, n: 8 }, { id: :l, n: 3 }, { id: :m, n: 9 }, { id: :p, n: 14 }, { id: :u, n: -3 }
      ] } }
    ),

    Case.new(
      rule: :R34, title: "division truncates toward zero and mod takes the dividend's sign",
      rules: <<~'DL',
        relation p(a: integer, b: integer).
        relation q(a: integer, b: integer, d: integer, m: integer).
        p(a: 7, b: 2).
        p(a: -7, b: 2).
        p(a: 7, b: -2).
        p(a: -7, b: -2).
        q(a:, b:, d: a / b, m: a mod b) if p(a:, b:).
      DL
      expect: { rows: { q: [
        { a: -7, b: -2, d: 3, m: -1 }, { a: -7, b: 2, d: -3, m: -1 },
        { a: 7, b: -2, d: -3, m: 1 }, { a: 7, b: 2, d: 3, m: 1 }
      ] } }
    ),
    Case.new(
      rule: :R34, title: "arithmetic is exact up to the largest integer",
      rules: <<~'DL',
        relation w(x: integer).
        relation big(n: integer, neg: integer).
        w(x: 4294967295).
        big(n: x * 4294967296 + x, neg: 0 - x * 4294967296 - x) if w(x:).
      DL
      expect: { rows: { big: [{ n: BIG, neg: -BIG }] } }
    ),

    Case.new(
      rule: :R35, title: "the bit functions",
      rules: <<~'DL',
        relation in(a: integer, b: integer).
        relation out(conj: integer, left: integer, right: integer).
        in(a: 12, b: 10).
        out(conj: band(a, b), left: shl(a, b), right: shr(a, 2)) if in(a:, b:).
      DL
      expect: { rows: { out: [{ conj: 8, left: 12_288, right: 3 }] } }
    ),
    Case.new(
      rule: :R35, title: "shifts by 64 or more",
      rules: <<~'DL',
        relation w(x: integer).
        relation s(r: integer, z: integer, top: integer).
        w(x: 18446744073709551615).
        s(r: shr(x, 64), z: shl(x - x, 100), top: shl(x mod 2, 63)) if w(x:).
      DL
      expect: { rows: { s: [{ r: 0, z: 0, top: 9_223_372_036_854_775_808 }] } }
    ),

    Case.new(
      rule: :R36, title: "min and max of two integers or two strings",
      rules: <<~'DL',
        relation pr(a: integer, b: integer, s: string, t: string).
        relation mm(lo: integer, hi: integer, first: string).
        pr(a: 3, b: -1, s: "b", t: "a").
        mm(lo: min(a, b), hi: max(a, b), first: min(s, t)) if pr(a:, b:, s:, t:).
      DL
      expect: { rows: { mm: [{ lo: -1, hi: 3, first: "a" }] } }
    ),
    Case.new(
      rule: :R36, title: "min of two base types is a program error",
      rules: <<~'DL',
        relation pr(a: integer, s: string).
        relation m(v: integer).
        m(v: min(a, s)) if pr(a:, s:).
      DL
      expect: { error: :ProgramError, stage: :program }
    ),

    Case.new(
      rule: :R37, title: "the text functions on an ASCII string",
      rules: <<~'DL',
        relation t(s: string).
        relation len(s: string, n: integer).
        relation sub(s: string, a: string, b: string, c: string, d: string).
        relation idx(s: string, found: integer, absent: integer, empty: integer).
        relation cas(s: string, lo: string, up: string).
        relation joined(s: string, j: string, one: string).
        t(s: "heLlo").
        len(s:, n: length(s)) if t(s:).
        sub(s:, a: substr(s, 2, 3), b: substr(s, 4, 10), c: substr(s, 0, 2), d: substr(s, 3, -1))
            if t(s:).
        idx(s:, found: index(s, "l"), absent: index(s, "z"), empty: index(s, "")) if t(s:).
        cas(s:, lo: lower(s), up: upper(s)) if t(s:).
        joined(s:, j: cat(s, "-", s), one: cat(s)) if t(s:).
      DL
      expect: { rows: {
        len: [{ s: "heLlo", n: 5 }],
        sub: [{ s: "heLlo", a: "eLl", b: "lo", c: "h", d: "" }],
        idx: [{ s: "heLlo", found: 4, absent: 0, empty: 1 }],
        cas: [{ s: "heLlo", lo: "hello", up: "HELLO" }],
        joined: [{ s: "heLlo", j: "heLlo-heLlo", one: "heLlo" }]
      } }
    ),
    Case.new(
      rule: :R37, title: "the text functions count characters and case only ASCII letters",
      rules: "relation t(s: string).\n" \
             "relation f(s: string, n: integer, a: string, i: integer, lo: string, up: string).\n" \
             "t(s: \"\u00c9t\u00e9\").\n" \
             "f(s:, n: length(s), a: substr(s, 2, 1), i: index(s, \"\u00e9\"), lo: lower(s), " \
             "up: upper(s)) if t(s:).\n",
      expect: { rows: { f: [
        { s: "\u00c9t\u00e9", n: 3, a: "t", i: 3, lo: "\u00c9t\u00e9", up: "\u00c9T\u00e9" }
      ] } }
    ),
    Case.new(
      rule: :R38, title: "a function outside the catalogue is a program error",
      rules: <<~'DL',
        relation w(x: integer).
        relation o(s: string).
        o(s: oct(x)) if w(x:).
      DL
      expect: { error: :ProgramError, stage: :program }
    ),
    Case.new(
      rule: :R38, title: "a call with the wrong number of arguments is a program error",
      rules: <<~'DL',
        relation t(s: string).
        relation o(s: string).
        o(s: substr(s, 1)) if t(s:).
      DL
      expect: { error: :ProgramError, stage: :program }
    ),
    Case.new(
      rule: :R38, title: "cat without arguments is a program error",
      rules: <<~'DL',
        relation t(s: string).
        relation o(s: string, c: string).
        o(s:, c: cat()) if t(s:).
      DL
      expect: { error: :ProgramError, stage: :program }
    ),
    Case.new(
      rule: :R38, title: "an argument of the wrong base type is a program error",
      rules: <<~'DL',
        relation w(x: integer).
        relation o(n: integer).
        o(n: length(x)) if w(x:).
      DL
      expect: { error: :ProgramError, stage: :program }
    ),
    Case.new(
      rule: :R38, title: "min with one argument and no braces is a program error",
      rules: <<~'DL',
        relation w(x: integer).
        relation o(n: integer).
        o(n: min(x)) if w(x:).
      DL
      expect: { error: :ProgramError, stage: :program }
    ),

    Case.new(
      rule: :R39, title: "division by zero in a head is a failure at the rule",
      rules: <<~'DL',
        relation p(n: integer, d: integer).
        relation q(n: integer, r: integer).
        p(n: 6, d: 0).
        q(n:, r: n / d) if p(n:, d:).
      DL
      expect: { findings: [{ failure: :/, operands: [6, 0], at: [4, 1] }] }
    ),
    Case.new(
      rule: :R39, title: "mod by zero fails",
      rules: <<~'DL',
        relation p(n: integer, d: integer).
        relation q(n: integer, r: integer).
        p(n: 6, d: 0).
        q(n:, r: n mod d) if p(n:, d:).
      DL
      expect: { findings: [{ failure: :mod, operands: [6, 0], at: [4, 1] }] }
    ),
    Case.new(
      rule: :R39, title: "a sum past the largest integer fails",
      rules: <<~'DL',
        relation top(x: integer).
        relation big(v: integer).
        top(x: 18446744073709551615).
        big(v: x + 1) if top(x:).
      DL
      expect: { findings: [{ failure: :+, operands: [BIG, 1], at: [4, 1] }] }
    ),
    Case.new(
      rule: :R39, title: "a difference past the least integer fails",
      rules: <<~'DL',
        relation bot(x: integer).
        relation low(v: integer).
        bot(x: -18446744073709551615).
        low(v: x - 1) if bot(x:).
      DL
      expect: { findings: [{ failure: :-, operands: [-BIG, 1], at: [4, 1] }] }
    ),
    Case.new(
      rule: :R39, title: "a product past the largest integer fails",
      rules: <<~'DL',
        relation w(x: integer).
        relation sq(v: integer).
        w(x: 4294967296).
        sq(v: x * x) if w(x:).
      DL
      expect: { findings: [{ failure: :*, operands: [4_294_967_296, 4_294_967_296], at: [4, 1] }] }
    ),
    Case.new(
      rule: :R39, title: "shl past the largest integer fails",
      rules: <<~'DL',
        relation w(x: integer).
        relation s(v: integer).
        w(x: 1).
        s(v: shl(x, 64)) if w(x:).
      DL
      expect: { findings: [{ failure: :shl, operands: [1, 64], at: [4, 1] }] }
    ),
    Case.new(
      rule: :R39, title: "a bit function with a negative operand fails",
      rules: <<~'DL',
        relation w(x: integer).
        relation s(v: integer).
        w(x: -1).
        s(v: band(x, 3)) if w(x:).
      DL
      expect: { findings: [{ failure: :band, operands: [-1, 3], at: [4, 1] }] }
    ),
    Case.new(
      rule: :R39, title: "cat past 65,536 bytes fails",
      rules: "relation t(s: string).\nrelation d(s: string).\n" \
             "t(s: \"#{LONG}\").\nd(s: cat(s, s)) if t(s:).\n",
      expect: { findings: [{ failure: :cat, operands: [LONG, LONG], at: [4, 1] }] }
    ),
    Case.new(
      rule: :R39, title: "a sum aggregate past the largest integer fails with its exact total",
      rules: <<~'DL',
        relation v(id: symbol, n: integer).
        relation total(n: integer).
        v(id: :a, n: 18446744073709551615).
        v(id: :b, n: 1).
        total(n:) if n = sum(x) { v(n: x) }.
      DL
      expect: { findings: [{ failure: :sum, operands: [BIG + 1], at: [5, 1] }] }
    ),
    Case.new(
      rule: :R40, title: "a failing constraint gives only its failure",
      rules: <<~'DL',
        relation p(n: integer, d: integer).
        p(n: 6, d: 0).
        p(n: 9, d: 1).
        forbid ratio if p(n:, d:), n / d > 2.
      DL
      expect: { findings: [{ failure: :/, operands: [6, 0], at: [4, 1] }] }
    ),

    Case.new(
      rule: :R40, title: "a guard written after a division protects it",
      rules: <<~'DL',
        relation p(n: integer, d: integer).
        relation q(n: integer, r: integer).
        p(n: 6, d: 0).
        p(n: 6, d: 3).
        q(n:, r: n / d) if p(n:, d:), d != 0.
      DL
      expect: { rows: { q: [{ n: 6, r: 2 }] } }
    ),
    Case.new(
      rule: :R40, title: "a false failable literal drops the binding though another fails",
      rules: <<~'DL',
        relation p(n: integer, d: integer, m: integer, e: integer).
        p(n: 1, d: 1, m: 5, e: 0).
        forbid f if p(n:, d:, m:, e:), n / d > 2, m / e > 1.
      DL
      expect: { rows: { p: [{ n: 1, d: 1, m: 5, e: 0 }] } }
    ),
    Case.new(
      rule: :R40, title: "a false literal drops a binding whose assignment failed",
      rules: <<~'DL',
        relation p(n: integer, m: integer, e: integer).
        p(n: 1, m: 5, e: 0).
        forbid g if p(n:, m:, e:), q = m / e, n > 5.
      DL
      expect: { rows: { p: [{ n: 1, m: 5, e: 0 }] } }
    ),
    Case.new(
      rule: :R40, title: "a literal reading a failed variable fails",
      rules: <<~'DL',
        relation p(n: integer, m: integer, e: integer).
        p(n: 1, m: 5, e: 0).
        forbid h if p(n:, m:, e:), q = m / e, q > 5.
      DL
      expect: { findings: [{ failure: :/, operands: [5, 0], at: [3, 1] }] }
    ),
    Case.new(
      rule: :R40, title: "a binding that fails only in a later round of recursion fails",
      rules: <<~'DL',
        relation start(n: integer).
        relation down(n: integer).
        start(n: 3).
        down(n:) if start(n:).
        down(n: n - 1) if down(n:), 6 / n > 0.
      DL
      expect: { findings: [{ failure: :/, operands: [6, 0], at: [5, 1] }] }
    )
  ].freeze
end
