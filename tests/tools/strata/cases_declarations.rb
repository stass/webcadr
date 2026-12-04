# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

# Spec cases for LANGUAGE.md sections 3 and 4: declarations, types,
# clauses, facts, blocks and restated rows.

require_relative "case"

module StrataSpec
  DECLARATION_CASES = [
    Case.new(
      rule: :R12, title: "two columns of one name are a program error",
      rules: "relation a(x: integer, x: symbol).\n",
      expect: { error: :ProgramError, stage: :program }
    ),
    Case.new(
      rule: :R12, title: "a relation without columns is a program error",
      rules: "relation a().\n",
      expect: { error: :ProgramError, stage: :program }
    ),
    Case.new(
      rule: :R12, title: "a relation declared twice is a program error",
      rules: "relation a(x: integer).\nrelation a(x: integer).\n",
      expect: { error: :ProgramError, stage: :program }
    ),
    Case.new(
      rule: :R12, title: "a fact of an undeclared relation is a program error",
      rules: "relation a(x: integer).\nb(x: 1).\n",
      expect: { error: :ProgramError, stage: :program }
    ),
    Case.new(
      rule: :R12, title: "a fact of an undeclared relation in a facts source is a program error",
      rules: "relation a(x: integer).\n",
      facts: ["b(x: 1).\n"],
      expect: { error: :ProgramError, stage: :database }
    ),
    Case.new(
      rule: :R12, title: "a relation may not be named after a base type",
      rules: "relation string(x: integer).\n",
      expect: { error: :ProgramError, stage: :program }
    ),
    Case.new(
      rule: :R12, title: "a declaration may follow the facts that use it",
      rules: "a(x: 1).\nrelation a(x: integer).\n",
      expect: { rows: { a: [{ x: 1 }] } }
    ),

    Case.new(
      rule: :R13, title: "an empty interval is a program error",
      rules: "relation a(x: 9..1).\n",
      expect: { error: :ProgramError, stage: :program }
    ),
    Case.new(
      rule: :R13, title: "an unknown type is a program error",
      rules: "relation a(x: int).\n",
      expect: { error: :ProgramError, stage: :program }
    ),
    Case.new(
      rule: :R13, title: "first columns typed round in a circle are a program error",
      rules: "relation a(x: b).\nrelation b(y: a).\n",
      expect: { error: :ProgramError, stage: :program }
    ),
    Case.new(
      rule: :R13, title: "a domain column takes the base type at the end of its chain",
      rules: <<~'DL',
        relation bus(name: symbol).
        relation device(name: symbol, bus: bus).
        relation alias(d: device, note: string).
        relation ref(a: alias, n: 0..3).
        bus(name: :xbus).
        device(name: :iob, bus: :xbus).
        alias(d: :iob, note: "the i/o board").
        ref(a: :iob, n: 1).
      DL
      expect: { rows: { ref: [{ a: :iob, n: 1 }] } }
    ),
    Case.new(
      rule: :R13, title: "a domain holds the first columns of derived rows too",
      rules: <<~'DL',
        relation base(x: symbol).
        relation known(x: symbol).
        relation use(x: known).
        base(x: :a).
        known(x:) if base(x:).
        use(x: :a).
      DL
      expect: { rows: { use: [{ x: :a }] } }
    ),
    Case.new(
      rule: :R13, title: "interval bounds may be negative",
      rules: "relation a(x: -3..-1).\na(x: -2).\n",
      expect: { rows: { a: [{ x: -2 }] } }
    ),

    Case.new(
      rule: :R14, title: "a column named class is refused",
      rules: "relation a(class: symbol).\n",
      expect: { error: :ProgramError, stage: :program }
    ),
    Case.new(
      rule: :R14, title: "a column named hash is refused",
      rules: "relation a(id: symbol, hash: integer).\n",
      expect: { error: :ProgramError, stage: :program }
    ),
    Case.new(
      rule: :R14, title: "a column named then is refused",
      rules: "relation a(then: integer).\n",
      expect: { error: :ProgramError, stage: :program }
    ),
    Case.new(
      rule: :R14, title: "a column named initialize is refused",
      rules: "relation a(initialize: integer).\n",
      expect: { error: :ProgramError, stage: :program }
    ),
    Case.new(
      rule: :R14, title: "columns named count, max and relation are accepted",
      rules: "relation a(count: integer, max: integer, relation: symbol).\na(count: 1, max: 2, relation: :r).\n",
      expect: { rows: { a: [{ count: 1, max: 2, relation: :r }] } }
    ),

    Case.new(
      rule: :R15, title: "a key naming an unknown column is a program error",
      rules: "relation a(x: integer, y: integer) lone per z.\n",
      expect: { error: :ProgramError, stage: :program }
    ),
    Case.new(
      rule: :R15, title: "a key naming a column twice is a program error",
      rules: "relation a(x: integer, y: integer) lone per (x, x).\n",
      expect: { error: :ProgramError, stage: :program }
    ),
    Case.new(
      rule: :R15, title: "a lone key of every column is a program error",
      rules: "relation a(x: integer, y: integer) lone per (y, x).\n",
      expect: { error: :ProgramError, stage: :program }
    ),
    Case.new(
      rule: :R15, title: "some per a column not typed by a domain is a program error",
      rules: "relation a(x: symbol, y: integer) some per x.\n",
      expect: { error: :ProgramError, stage: :program }
    ),
    Case.new(
      rule: :R15, title: "one per two columns is a program error",
      rules: "relation d(n: symbol).\nrelation a(x: d, y: d, z: integer) one per (x, y).\n",
      expect: { error: :ProgramError, stage: :program }
    ),
    Case.new(
      rule: :R15, title: "two clauses with one key are a program error",
      rules: "relation d(n: symbol).\nrelation a(x: d, y: integer) lone per x, one per x.\n",
      expect: { error: :ProgramError, stage: :program }
    ),
    Case.new(
      rule: :R15, title: "lone and some without per have the same empty key",
      rules: "relation a(x: integer) lone, some.\n",
      expect: { error: :ProgramError, stage: :program }
    ),
    Case.new(
      rule: :R15, title: "several clauses with distinct keys are accepted",
      rules: <<~'DL',
        relation a(x: symbol, y: integer, z: integer) lone per x, lone per (y, z).
        a(x: :p, y: 1, z: 1).
        a(x: :q, y: 1, z: 2).
      DL
      expect: { rows: { a: [{ x: :p, y: 1, z: 1 }, { x: :q, y: 1, z: 2 }] } }
    ),

    Case.new(
      rule: :R16, title: "lone per a key reports each combination held twice",
      rules: <<~'DL',
        relation reg(id: symbol, addr: integer) lone per addr.
        reg(id: :a, addr: 1).
        reg(id: :b, addr: 1).
        reg(id: :c, addr: 2).
      DL
      expect: { findings: [
        { duplicate: :reg, key: { addr: 1 },
          rows: [[:reg, { id: :a, addr: 1 }], [:reg, { id: :b, addr: 1 }]], at: [1, 1] }
      ] }
    ),
    Case.new(
      rule: :R16, title: "a duplicate's key lists its columns in the clause's order",
      rules: <<~'DL',
        relation t(a: integer, b: integer, c: integer) lone per (b, a).
        t(a: 1, b: 2, c: 3).
        t(a: 1, b: 2, c: 4).
      DL
      expect: { findings: [
        { duplicate: :t, key: { b: 2, a: 1 },
          rows: [[:t, { a: 1, b: 2, c: 3 }], [:t, { a: 1, b: 2, c: 4 }]] }
      ] }
    ),
    Case.new(
      rule: :R16, title: "lone without per allows one row in the relation",
      rules: <<~'DL',
        relation cfg(v: integer) lone.
        cfg(v: 1).
        cfg(v: 2).
      DL
      expect: { findings: [
        { duplicate: :cfg, key: {}, rows: [[:cfg, { v: 1 }], [:cfg, { v: 2 }]], at: [1, 1] }
      ] }
    ),

    Case.new(
      rule: :R17, title: "some per a column reports each domain value without a row",
      rules: <<~'DL',
        relation device(name: symbol).
        relation reg(id: symbol, device: device) some per device.
        device(name: :iob).
        device(name: :tv).
        device(name: :disk).
        reg(id: :r1, device: :iob).
      DL
      expect: { findings: [
        { missing: :reg, key: { device: :disk }, at: [2, 1] },
        { missing: :reg, key: { device: :tv }, at: [2, 1] }
      ] }
    ),
    Case.new(
      rule: :R17, title: "some without per requires a row",
      rules: "relation r(x: integer) some.\n",
      expect: { findings: [{ missing: :r, key: {}, at: [1, 1] }] }
    ),

    Case.new(
      rule: :R18, title: "one per a column reports both duplicates and missing values",
      rules: <<~'DL',
        relation doc(id: symbol).
        relation cites(doc: doc, n: integer) one per doc.
        doc(id: :a).
        doc(id: :b).
        cites(doc: :a, n: 1).
        cites(doc: :a, n: 2).
      DL
      expect: { findings: [
        { duplicate: :cites, key: { doc: :a },
          rows: [[:cites, { doc: :a, n: 1 }], [:cites, { doc: :a, n: 2 }]], at: [2, 1] },
        { missing: :cites, key: { doc: :b }, at: [2, 1] }
      ] }
    ),
    Case.new(
      rule: :R18, title: "one without per requires exactly one row",
      rules: "relation term(name: symbol) one.\nterm(name: :a).\nterm(name: :b).\n",
      expect: { findings: [
        { duplicate: :term, key: {}, rows: [[:term, { name: :a }], [:term, { name: :b }]] }
      ] }
    ),
    Case.new(
      rule: :R18, title: "one without per is missing on an empty relation",
      rules: "relation term(name: symbol) one.\n",
      expect: { findings: [{ missing: :term, key: {} }] }
    ),

    Case.new(
      rule: :R19, title: "a fact may give its columns in any order",
      rules: "relation r(a: integer, b: symbol).\nr(b: :x, a: 1).\n",
      expect: { rows: { r: [{ a: 1, b: :x }] } }
    ),
    Case.new(
      rule: :R19, title: "a fact missing a column is a program error",
      rules: "relation r(a: integer, b: symbol).\nr(a: 1).\n",
      expect: { error: :ProgramError, stage: :program }
    ),
    Case.new(
      rule: :R19, title: "a fact with an unknown column is a program error",
      rules: "relation r(a: integer).\nr(a: 1, c: 2).\n",
      expect: { error: :ProgramError, stage: :program }
    ),
    Case.new(
      rule: :R19, title: "a fact giving a column twice is a program error",
      rules: "relation r(a: integer).\nr(a: 1, a: 2).\n",
      expect: { error: :ProgramError, stage: :program }
    ),
    Case.new(
      rule: :R19, title: "a variable in a fact is a parse error",
      rules: "relation r(a: integer, b: symbol).\nr(a: x, b: :y).\n",
      expect: { error: :ParseError, stage: :program }
    ),
    Case.new(
      rule: :R19, title: "the column shorthand in a fact is a parse error",
      rules: "relation r(a: integer, b: symbol).\nr(a:, b: :y).\n",
      expect: { error: :ParseError, stage: :program }
    ),
    Case.new(
      rule: :R19, title: "an expression in a fact is a parse error",
      rules: "relation r(a: integer).\nr(a: 1 + 1).\n",
      expect: { error: :ParseError, stage: :program }
    ),

    Case.new(
      rule: :R20, title: "an integer outside its interval is a misfit",
      rules: "relation r(w: 1..32).\nr(w: 0).\nr(w: 32).\n",
      expect: { findings: [{ misfit: [:r, { w: 0 }], column: :w, at: [2, 1] }] }
    ),
    Case.new(
      rule: :R20, title: "a wrong base type in a domain column is a misfit, a value not in it dangles",
      rules: <<~'DL',
        relation dev(name: symbol).
        relation reg(dev: dev).
        dev(name: :iob).
        reg(dev: "iob").
        reg(dev: :tv).
      DL
      expect: { findings: [
        { misfit: [:reg, { dev: "iob" }], column: :dev, at: [4, 1] },
        { dangling: [:reg, { dev: :tv }], column: :dev, at: [5, 1] }
      ] }
    ),
    Case.new(
      rule: :R20, title: "a derived row outside its interval is a misfit at the rule",
      rules: <<~'DL',
        relation a(x: integer).
        relation b(x: 0..9).
        a(x: 5).
        a(x: 7).
        b(x: x + 4) if a(x:).
      DL
      expect: { findings: [{ misfit: [:b, { x: 11 }], column: :x, at: [5, 1] }] }
    ),
    Case.new(
      rule: :R20, title: "a derived row outside its domain dangles at the rule",
      rules: <<~'DL',
        relation dev(name: symbol).
        relation seen(name: symbol).
        relation reg(dev: dev).
        dev(name: :iob).
        seen(name: :iob).
        seen(name: :tv).
        reg(dev: name) if seen(name:).
      DL
      expect: { findings: [{ dangling: [:reg, { dev: :tv }], column: :dev, at: [7, 1] }] }
    ),
    Case.new(
      rule: :R20, title: "each bad column of a row is its own finding",
      rules: <<~'DL',
        relation r(a: 0..1, b: string).
        r(a: 5, b: :s).
      DL
      expect: { findings: [
        { misfit: [:r, { a: 5, b: :s }], column: :a, at: [2, 1] },
        { misfit: [:r, { a: 5, b: :s }], column: :b, at: [2, 1] }
      ] }
    ),

    Case.new(
      rule: :R21, title: "inner facts take the head's first column",
      rules: <<~'DL',
        relation entry(id: symbol, name: string).
        relation cite(entry: entry, line: integer).
        relation mark(entry: entry, tag: symbol).
        entry(id: :r1, name: "first") {
          cite(line: 10).
          cite(line: 12).
          mark(tag: :checked).
        }
      DL
      expect: { rows: {
        entry: [{ id: :r1, name: "first" }],
        cite: [{ entry: :r1, line: 10 }, { entry: :r1, line: 12 }],
        mark: [{ entry: :r1, tag: :checked }]
      } }
    ),
    Case.new(
      rule: :R21, title: "an inner fact giving its first column is a program error",
      rules: <<~'DL',
        relation entry(id: symbol).
        relation cite(entry: entry, line: integer).
        entry(id: :r1) {
          cite(entry: :r1, line: 10).
        }
      DL
      expect: { error: :ProgramError, stage: :program }
    ),
    Case.new(
      rule: :R21, title: "a block inside a block is a parse error",
      rules: <<~'DL',
        relation entry(id: symbol).
        relation cite(entry: entry, line: integer).
        relation note(line: integer, text: string).
        entry(id: :r1) {
          cite(line: 10) {
            note(text: "x").
          }
        }
      DL
      expect: { error: :ParseError, stage: :program }
    ),
    Case.new(
      rule: :R21, title: "a rule inside a block is a parse error",
      rules: <<~'DL',
        relation entry(id: symbol).
        relation cite(entry: entry, line: integer).
        entry(id: :r1) {
          cite(line: 10) if entry(id: :r1).
        }
      DL
      expect: { error: :ParseError, stage: :program }
    ),
    Case.new(
      rule: :R21, title: "an empty block states its head",
      rules: "relation entry(id: symbol).\nentry(id: :r1) {\n}\n",
      expect: { rows: { entry: [{ id: :r1 }] } }
    ),
    Case.new(
      rule: :R21, title: "the value an inner fact takes is checked against its own column",
      rules: <<~'DL',
        relation entry(id: symbol).
        relation note(n: integer, text: string).
        entry(id: :e) {
          note(text: "x").
        }
      DL
      expect: { findings: [{ misfit: [:note, { n: :e, text: "x" }], column: :n, at: [4, 3] }] }
    ),

    Case.new(
      rule: :R22, title: "every statement after the first of a row is restated",
      rules: <<~'DL',
        relation r(x: integer).
        r(x: 1).
        r(x: 1).
        r(x: 1).
      DL
      expect: { findings: [
        { restated: [:r, { x: 1 }], first: [2, 1], at: [3, 1] },
        { restated: [:r, { x: 1 }], first: [2, 1], at: [4, 1] }
      ] }
    ),
    Case.new(
      rule: :R22, title: "a row stated in two facts sources is restated in the second",
      rules: "relation r(x: integer).\n",
      facts: ["r(x: 1).\n", "\nr(x: 1).\n"],
      expect: { findings: [{ restated: [:r, { x: 1 }], first: [1, 1], at: [2, 1] }] }
    ),
    Case.new(
      rule: :R22, title: "deriving a stated row is no restatement",
      rules: <<~'DL',
        relation a(x: integer).
        relation b(x: integer).
        a(x: 1).
        b(x: 1).
        b(x:) if a(x:).
      DL
      expect: { rows: { b: [{ x: 1 }] } }
    ),
    Case.new(
      rule: :R22, title: "inner facts of a block can be restated",
      rules: <<~'DL',
        relation entry(id: symbol).
        relation cite(entry: entry, line: integer).
        entry(id: :e) {
          cite(line: 1).
          cite(line: 1).
        }
      DL
      expect: { findings: [{ restated: [:cite, { entry: :e, line: 1 }], first: [4, 3], at: [5, 3] }] }
    ),

    Case.new(
      rule: :R23, title: "a facts source may not state a derived relation",
      rules: <<~'DL',
        relation a(x: integer).
        relation b(x: integer).
        a(x: 1).
        b(x:) if a(x:).
      DL
      facts: ["b(x: 2).\n"],
      expect: { error: :ProgramError, stage: :database }
    ),
    Case.new(
      rule: :R23, title: "a facts source may not state a relation a rules source states",
      rules: "relation k(x: symbol).\nk(x: :a).\n",
      facts: ["k(x: :b).\n"],
      expect: { error: :ProgramError, stage: :database }
    ),
    Case.new(
      rule: :R23, title: "a facts source may state a relation the rules only declare",
      rules: "relation k(x: symbol).\nrelation j(x: symbol).\nj(x:) if k(x:).\n",
      facts: ["k(x: :b).\n"],
      expect: { rows: { k: [{ x: :b }], j: [{ x: :b }] } }
    )
  ].freeze
end
