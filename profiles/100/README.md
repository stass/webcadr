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
(`"list"`), cites where it is defined, and holds `"entries"`. Every entry
carries a citation of the line it was read from:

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
  string naming the experiment that will. No value is ever guessed.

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

## Tables

| Table | Source | Content |
|---|---|---|
| `word.json` | `sys/cold/qcom.lisp` | data types, CDR codes, word fields, fixnum range (derived), header types and fields, array types, array header and leader fields, array element sizes |
