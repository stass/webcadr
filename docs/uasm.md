# The microassembler

`tools/uasm` assembles a CADR microprogram into a microload, the format
`profiles/100/strata/cadr.dl` records under `microload_format`, so an experiment
microprogram (engine 4.3) can be loaded by the PROM or the oracle.

```
tools/uasm [--profile PROFILE_DIR] [--partition] -o OUT SOURCE
tools/uasm --read [--partition] MICROLOAD
```

The output is in `.mcr` file encoding (each 32-bit word as two 16-bit
halves, high half first, each least significant byte first); `--partition`
writes partition encoding (each word least significant byte first), as a
microload partition holds it. `--read` lists what a microload loads, one
`MEMORY ADDRESS WORD` line per location (`imem`, `dmem`, `main`, `amem`;
address and word in octal).

The assembler knows no field of its own. Classes, class codes, field
names, bit ranges, defaults and table links, the dispatch-memory word and
its parity rule, the code tables and the memory sizes are read from
`cadr.dl` when it runs (`tools/lib/lm/uasm/instruction_set.rb`,
`tools/lib/lm/microload.rb`).

## Syntax

One statement per line; source is ASCII. `;` starts a comment that runs to
the end of the line. A line may begin with a label, `NAME:`, which names
the control-store address of the next instruction, after any `.org` on the
same line. A label on a data line (`.a`, `.mem`, `.dmem`) also names the
next instruction's address, not the data's.

| Statement | Meaning |
| --- | --- |
| `CLASS field=value ...` | one instruction at the current control-store address, which then advances by one |
| `.org ADDRESS` | set the control-store address (a number) |
| `.a ADDRESS value ...` | A-memory words from `ADDRESS` on |
| `.mem ADDRESS value ...` | main-memory words from physical word `ADDRESS` on |
| `.dmem ADDRESS field=value ...` | one dispatch-memory word |

`CLASS` is a name from `cadr.dl` `classes` (`alu`, `jump`, `dispatch`,
`byte`; case ignored); it sets the `opcode` field. Each `field` is a
`cadr.dl` field name (lower case, as written there) that lists the
class. A field not given, and sharing no bit with a field given, takes
its default for the class (the `cadr_field` default, or the
`cadr_field_class_default` for the class where there is one): the value the release assembler fills. An ALU
word gets `output_bus` 1 (OUTPUT-SELECTOR-NORMAL), a BYTE word `byte_sr`
1 (an LDB) and `a_source` 2, a DISPATCH word `ilong` 1; every other field
defaults to 0. Giving a field, even as 0, overrides the default of every
field that shares a bit with it. The release assembler also picks an ALU
word's operation from its operands (SETA or SETM); uasm does not, so an
ALU word without `alu_function` is SETZ.
A `.dmem` field is a name from `dispatch_memory.fields`; the parity bit is
computed by `dispatch_memory.parity` (odd parity over bits 17-0, so it is
1 when bits 16-0 hold an even number of ones) and may not be given.

A value is one of:

* a number: decimal digits, or `0x`, `0o` or `0b` followed by hex, octal
  or binary digits (`017` is decimal 17);
* a label, the control-store address it names;
* `TABLE.NAME`, the code of the one entry named `NAME` in the `cadr.dl`
  code table `TABLE`, such as `alu_functions.SETM`,
  `functional_destinations.VMA-START-READ` or
  `jump_conditions.JUMP-ALWAYS`. Table and entry names are matched
  exactly, case included; every coded entry has a name. In a
  `field=value` the table must be one the field links (`cadr_field_codes`),
  so the code goes in the field the table describes, which the source
  must name. The selector fields the link names
  (`cadr_field_codes_when`) must hold its
  values in the word, given or by default, and are set separately (a
  functional source is `m_functional=1 m_address=m_sources.VMA`, not
  `m_source=m_sources.VMA`). An entry limited to classes (`cadr_in_class`) is refused in a word
  of another class (`transfer_types.FALL-THROUGH` is DISPATCH only).

```
start:  alu m_source=3 dest_a_select=1 dest_a_address=20 alu_function=alu_functions.SETM
        jump jump_new_pc=start jump_test_kind=1 jump_test=jump_conditions.JUMP-ALWAYS
        .dmem 5 target=start n=1
        .a 32 0o17 0xffff
```

The assembler writes bits, not meanings: fields that alias one another
(`m_source` and `m_address`, `destination` and its parts) are all
accepted, and setting two that cover a common bit is an error. Other
errors are a field or class `cadr.dl` does not define, a field of
another class, a value too wide for its field, an unknown label or table
entry, a table entry in a field not linked to its table, of another
class or without its selector values, a label bound twice, and a
location loaded twice or outside its memory (main memory is the 22-bit
physical word space). Each names the line.

## Layout

The microload holds one control-memory section per run of consecutive
instructions and one dispatch-memory section per run of entries, then one
main-memory section per run of consecutive 256-word pages that hold a
`.mem` word, then the A-memory section, which ends the load. The A section
spans the lowest to the highest `.a` address (it is empty, at 0, when the
program has none); the PROM copies the whole PDL buffer to A and M memory
after it, so locations the program does not load are not defined by it.
The main-memory blocks follow the sections, and the stream is padded with
zeros to whole 256-word blocks. Within a loaded A span or main page, a
location the program does not write is 0. The stream is at most the
reader's bound of 1,024 blocks; the assembler does not check `.mem`
addresses against the physical address width or the stream against the
size of the partition it will be copied to.
