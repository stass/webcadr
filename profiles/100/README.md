# System 100 profile tables

The machine profile (design.md section 3.1): facts about the System 100.0 /
microcode 323 machine, extracted from the pinned release sources. The tables
hold names, numbers and layouts with citations; they contain no source text.

## Regenerating

    tools/fetch                     # fetch and verify the pinned artifacts
    profiles/100/extract [TABLE...] # rewrite the tables from the sources

`extract` reads `sys-100-0.tar.gz` from `$LM_SOURCES` (default
`./var/sources`, or `--sources DIR`), checks its size and SHA-256 against
`sources.lock`, and reads release files straight out of it. Output is
deterministic: running it twice gives byte-identical files.

## Format

One pretty-printed JSON file per table, `<table>.json`, with keys in a fixed
order. The header names the table and the archive the facts come from:

```json
{
  "table": "word",
  "archive": { "name": "sys-100-0.tar.gz", "sha256": "..." },
  ...sections...
}
```

Each section describes one list of the release. It names the list
(`"list"`), cites where it is defined, and holds `"entries"`. A section
read from a series of top-level forms instead names the form (`"form"`)
and has no citation of its own. Every entry carries a citation of the line
it was read from:

```json
"citation": { "file": "sys/cold/qcom.lisp", "line": 54, "sha256": "<file digest>" }
```

`file` is the path inside the archive and `sha256` the digest of that file,
so a citation stays checkable when only one file is at hand.

An entry read directly from the source has no `status`. Otherwise:

* `"status": "derived"`: computed from cited facts by a stated `"rule"`,
  listing them in `"derived_from"`, with a `"confirm"` string naming the
  experiment that checks it against the running machine.
* `"status": "unverified"`: a value no source settles, with a `"confirm"`
  string naming the experiment that will. No value is ever guessed. An
  entry that conflicts with others is kept as read, marked unverified and
  lists them in `"conflicts_with"` (name and line).

## Value conventions

* Integers are written in decimal, whatever base the source used.
* Enumerated lists (`DEFCONST X '(A B C ...)`) get their values from the
  release's `ASSIGN-VALUES` call for the list, which is cited as the
  section's `"assignment"`: the i-th symbol has `code` = init + i*delta and
  `value` = code shifted left by shift (sys/sys/qmisc.lisp). `code` is what
  the field holds; `value` is the symbol's value.
* In alternating lists (name value ...), a name starting with `%%` is a byte
  specifier, an octal PPSS number: `position` = value / 64 and `size` =
  value mod 64 are given alongside `value`. Other names are plain values.
* In association lists ((name . value) ...), a value of NIL in the source
  is written as `null` (for example the bits per element of Q-type arrays).
* Each `DEFMIC` form (name number arglist lisp-function-p [no-qintcmp]) is
  one misc entry: `name` is the Lisp function and `instruction` the
  instruction, which differ when the source writes (function .
  instruction); `number` is the misc number; `arguments` counts the
  argument symbols before `&REST` (all of them without it) and
  `rest_arguments` those after it (`null` without `&REST`).
  `arguments` is not the minimum argument count of a `&REST` entry: the
  cold-load generator (sys/cold/coldut.lisp) gives such an entry at least
  `arguments + rest_arguments - 1` arguments and at most 63. For example
  an arglist of `&REST` followed by two symbols has `arguments` 0 and
  takes at least one argument. `lisp_function` is lisp-function-p;
  `qintcmp` is true when no-qintcmp is absent or NIL, so the compiler may
  compile calls to the name as the instruction. Entries with different
  names that agree on everything else are aliases of one instruction; any
  other entries sharing a number, or a symbol as name or instruction,
  conflict.

## Tables

| Table | Source | Content |
|---|---|---|
| `misc.json` | `sys/cold/defmic.lisp` | miscellaneous instructions: number, function and instruction names, argument counts, Lisp-function and QINTCMP flags |
| `word.json` | `sys/cold/qcom.lisp` | data types, CDR codes, word fields, fixnum range (derived), header types and fields, array types, array header and leader fields, array element sizes |
