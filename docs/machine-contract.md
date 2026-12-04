# Machine contract

This contract states what one step of the CADR processor does, as the
microinstruction emulator T0 performs it (`docs/microcode-engine.md`
section 3, cited here as "engine 3.2"). It is the prose over
`profiles/100/cadr.json`, which holds every hardware fact with its
citations, its status and, for a disputed fact, its default and the basis
of that default (engine 4.2). It is written for the implementer of the
step function, who works from this document and the profile tables alone
and reads neither the reference simulator nor the microcode.

Sections 1 to 7 give the machine state, the step, the four instruction
classes, the functional sources and destinations, the ALU, the BYTE
instruction, and the JUMP and DISPATCH instructions with everything that
changes the order of execution. Sections 8 to 12 give the memory
interface, the instruction stream, the fetch source and reset.

**Conventions.** Numbers are decimal unless marked octal. Bit 0 is the
least significant; a field is written high-low (`word` `bit_numbering`).
A name in code font inside a rule, such as `dest_m_address`, is a field
of `cadr.json` `fields`, which gives its bits; this contract does not
repeat them. A citation in parentheses names the `cadr.json` table and
entry that hold the fact, as (`m_sources` `Q-R`). In formulas AND, OR,
XOR and NOT are bitwise on 32-bit words, `rot(x, n)` is `x` rotated left
by `n` bits in 32 bits, and `x[h-l]` is bits h to l of `x`.

**Defaults.** Where the documents and the reference simulator usim
disagree, or the documents are silent, the rule here is the entry's
`default` (engine 4.2), and lockstep against usim running the real
microcode settles it. Such a rule carries the mark **[D]**; section 13
lists every one.

## 1. Machine state

The state is engine 3.1's. Widths are those of `cadr.json` `sizes` and
`fields`.

| Element | Size | Fact | Rules |
|---|---|---|---|
| Control store | 16,384 words of 48 bits; the parity bit (48) is not held | `sizes` `control_store`, `word` | 7.6, 11 |
| PROM | 512 words of 48 bits [D] | `reset_and_boot` `prom_geometry` | 11 |
| Dispatch memory | 2,048 words; bits 16-0 are held, the parity bit (17) is not | `sizes` `dispatch_memory`, `dispatch_memory` | 7.4, 7.7 |
| A memory | 1,024 words of 32 bits | `sizes` `a_memory` | 4 |
| M memory | 32 words of 32 bits, an array of its own | `sizes` `m_memory`, `sequencing` `m_writes_a` | 4 |
| PDL buffer | 1,024 words of 32 bits; a 10-bit pointer; a 10-bit index | `sizes` `pdl_buffer`, `pdl_buffer` `geometry` | 4, 9 |
| SPC stack | 32 words of 19 bits; a 5-bit pointer | `sizes` `spc_stack`, `spc_stack` `geometry` | 7.1 |
| Q, VMA, MD | 32 bits each | `m_sources` `Q-R`, `memory_interface` `vma`, `md` | 5, 8 |
| LC | 26 bits, and the need-fetch flag | `instruction_stream` `lc`, `need_fetch` | 4, 10 |
| Interrupt control | 4 bits, numbered 29-26: byte mode, bus reset, interrupt enable, sequence break | `interrupt_control` `register` | 4.2, 10 |
| Dispatch constant | 10 bits | `dispatch` `constant` | 4.1, 7.4 |
| OPC registers | eight of 14 bits; under the default only slot 0 is written or read, and slots 1-7 stay zero [D] | `opc` `registers`; `docs/state-contract.md` | 2.1, 4.1 |
| Level-1 and level-2 maps | 2,048 entries of 5 bits; 1,024 entries of 24 bits | `sizes` `map_level_1`, `map_level_2` | 8 |
| Page-fault flag | one flag: the last started memory cycle was refused | `memory_interface` `page_fault_flag` | 7.3, 8 |
| Halt | one flag: set when the machine stops itself | `misc_functions` `HALT-CONS` | 2.1, 12 |
| Mode register | 8 bits | `spy_registers` `Mode register` | 12 |
| `upc` | 14 bits: the address of the next instruction to execute | `sequencing` `pc` | 2.1 |
| Pending group | what one step leaves for the next; listed below | engine 3.1 | 2 |
| Counts | `steps`, and the time counts of engine section 9 | engine 3.1 | 2.1 |
| Physical memory, devices | | `sizes` `physical_memory` | 8, `docs/device-contract.md` |

The pending group holds:

| Field | Size | Written by | Read by |
|---|---|---|---|
| `unpc` | 14 bits: the address the step after the next fetches from | every step; a transfer (7) | 2.1 |
| `inhibit` | 1 bit | a transfer whose N bit is set (7) | 2.1 |
| `oa` | 48 bits, zero when no modification waits: bits 25-0 the low half, bits 47-26 the high half | destinations 14 and 15 (4.2) | 2.1 |
| control-store write | present or absent; a 14-bit address and a 48-bit word | a JUMP with R and P set (7.6) | 2.1 |
| read in flight | section 8 | section 8 | 2.1 |
| PROM-disable change | section 11 | section 12 | 2.1 |

`oa` needs no flag saying whether a modification waits: ORing a zero half
into a word changes nothing, so a nonzero `oa` is a pending one
(`docs/state-contract.md`).

T0 holds the bits a program can observe and no others. usim keeps 32
bits in each SPC word, each dispatch-memory word and interrupt control,
and reads only the bits this table gives, so a comparison with the
reference is made on those bits.

The write marks and the count of 2.4 are not machine state. They belong
to T0's measurement structure, which no step's result reads and no image
holds (engine 6.1).

**No index can leave its array.** Every index into an internal memory is
a bit field exactly as wide as the memory is long, and every pointer is
reduced modulo its memory's length when it changes (engine 3.1). The one
field wider than its memory in the reference simulator, the A write
address, is closed by stop form S3 of 2.3.

## 2. One step

The CADR looks one instruction ahead: while an instruction executes, the
next is already fetched, so the instruction after a taken transfer
executes too unless the transfer's N bit inhibits it (`sequencing`
`lookahead`). `upc`, `unpc` and `inhibit` reproduce that sequence
(engine 3.2).

### 2.1 The step

`fetch(a)` is the fetch source of section 11: the 48-bit word that
address `a` holds, in the control store or the PROM. A step does the
following, in this order.

1. **Fetch.** `w = fetch(upc)`.
2. **Modify and check.** If `inhibit` is clear, `w = w OR oa`
   (`sequencing` `oa_modification` [D]), and if `w` has a stop form of
   2.3 the step ends here with the stop `UNIMPLEMENTED`. No state has
   changed: `upc`, `oa` and every pending field are as they were.
3. **Advance.** `this = upc`; `upc = unpc`; `unpc = (unpc + 1) mod 16384`
   (`sequencing` `pc`). Slot 0 of the OPC registers gets `this`, in an
   inhibited step too (`opc` `registers` [D]).
4. **Take the control-store write.** If the pending group holds a
   control-store write, remove it and keep it for step 8.
5. **Deliver a read.** If a read's word is due in MD in this step, MD
   takes it (section 8).
6. **Inhibited step.** If `inhibit` is set: clear it, and go to step 8.
   The instruction has no effect; `oa` is kept for the next step that
   executes (`sequencing` `lookahead`, `oa_modification` [D]).
7. **Execute.** Otherwise set `oa = 0`, then execute `w` as 2.2 gives.
   `oa` is cleared before the word executes, so an OA destination in
   this word writes into a zero `oa` (7.8). `w` is used for every field,
   class and POPJ included; the control store is not changed by the
   modification.
8. **Store the control-store write.** If step 4 took one, store its word
   at its address through the fetch source (section 11). A write that
   step 7 requested is not stored here; it is the next step's.
9. **PROM-disable.** Complete the PROM-disable change that was due
   before this step; a change that a mode-register write of this step
   made is now due (section 11).
10. **Marks.** Replace the write marks by this step's (2.4).
11. **Count.** Add one to `steps`, for an inhibited step too (engine
    3.2). The time counts are engine section 9's.
12. **Halt.** If step 7 executed a JUMP whose `misc` is 1, set the halt
    flag; the step ends with the stop `HALT`, naming `this`
    (`misc_functions` `HALT-CONS`).
    Everything above has been done: the JUMP's transfer is complete.

The step keeps nothing outside the machine structure but the
measurement structure of 2.4. Whatever it must leave for the next step
is a field of the pending group (engine 3.2).

### 2.2 Executing a word

1. **Read the sources.** Read the M source, applying its side effect
   (4.1), then the A source. Call the two 32-bit values M and A. Every
   class reads both, whether or not it uses them, so a source's side
   effect happens in a JUMP and a DISPATCH as well, one that writes a
   memory included (`fields` `m_source`).
2. **Count an H18 read** (2.4).
3. **Do the class's work**, by `opcode` (`classes`):
   ALU, section 5; BYTE, section 6; JUMP, 7.3; DISPATCH, 7.4. An ALU or
   BYTE instruction ends by writing its destination (4.2).
4. **POPJ.** If `popj` is set and step 3 did not cancel it, perform a
   return (7.2). A return made this way never inhibits (`sequencing`
   `popj_bit` [D]).

Because the sources are read first, a source that moves a pointer has
moved it before any destination uses that pointer. A pop of the PDL
buffer through source 20 followed by a write through destination 8 in
the same word writes the location below the one read.

### 2.3 Stops

A step that reaches something T0 does not model stops `UNIMPLEMENTED`
and substitutes nothing (engine 3.3, section 10). In sections 1 to 7 the
cause is always a form of the executed word, so one check on `w`, made
in step 2 of 2.1 before the step has any effect, covers them all. The
report names `upc`, the 48-bit `w` as modified by `oa`, and the field.

| Form | The word stops when | Fact |
|---|---|---|
| S1 | `statistics` is 1 | `fields` `statistics`; engine 3.3 |
| S2 | `m_functional` is 1 and `m_address` is 4, 14-19 or 23-31 | `m_sources` `illegal_4` [D], `m_sources_note` |
| S3 | the class is ALU or BYTE, `dest_a_select` is 1 and `dest_unused_24` is 1 | `fields` `dest_unused_24` [D] |
| S4 | the class is ALU or BYTE, `dest_a_select` and `dest_unused_24` are 0, and `dest_functional` is 3-7, 20-23 or 28-31 | `functional_destinations_note` |
| S5 | the class is ALU or BYTE, `dest_a_select` and `dest_unused_24` are 0, `dest_functional` is 9, and the M source is functional source 20 | `pdl_buffer` `push_and_pop` [D] |
| S6 | the class is JUMP, `jump_transfer` is not 3, `jump_test_kind` is 1, and `jump_test` is 0 or 8-31 | `jump_conditions` `illegal_0` [D], `codes_8_to_31` [D]; `transfer_types` `WRITE-I-MEM` [D] |
| S7 | `popj` is 1 and the word is a DISPATCH with `misc` 2, or a JUMP with `jump_transfer` 3, or reads functional source 12, or is an ALU or BYTE word with `dest_a_select` and `dest_unused_24` 0 and `dest_functional` 13 | `sequencing` `popj_forbidden` [D] |

The forms are tested in the order S1 to S7 and the report names the
first that holds. An inhibited step is not checked: its word has no
effect. Section 8 adds the stops that depend on a bus address; they are
not forms of the word and this rule does not cover them.

`HALT` is the machine stopping itself and is not in this table (2.1
step 12).

### 2.4 Write marks and the H18 count

On the CADR a PDL-buffer or SPC word read as an M source in the cycle
after it was written returns the old word; T0, as usim, writes at once
and the read returns the new word (`sequencing` `pass_around` [D]). T0
counts the steps in which the two would differ (engine 4.5, H18). The
marks and the count are in T0's measurement structure (engine 6.1).

1. The marks are the PDL-buffer address and the SPC address the
   immediately preceding step wrote, each absent if that step wrote none
   or was inhibited, and the map mark of section 8. A step writes the PDL buffer through destinations
   8, 9 and 10, and the SPC stack through destination 13, a CALL's push
   and the control-store write's push (7.6). No word does two of either.
2. In step 2 of 2.2, add one to the H18 count if the M source is 5, 20
   or 21 and the PDL-buffer address it reads is the PDL mark, or the M
   source is 1 or 12 and the SPC pointer is the SPC mark. A pop made by
   a return is not counted: that path does see the previous write.
3. The count is an instrument. No rule of the machine reads it.

## 3. The instruction classes

A microinstruction is 48 bits (`word`). `opcode` selects the class
(`classes`): 0 ALU, 1 JUMP, 2 DISPATCH, 3 BYTE.

### 3.1 Fields of every class

| Field | Use | Fact |
|---|---|---|
| `unused_47` | no effect | `fields` `unused_47` |
| `statistics` | stop form S1 | `fields` `statistics` |
| `ilong` | no effect | `fields` `ilong`; engine 3.3 |
| `opcode` | the class | `classes` |
| `popj` | return after this instruction (7.5) | `sequencing` `popj_bit` |
| `a_source` | A = A memory at this address; in a DISPATCH the same bits are `dispatch_constant` | `fields` `a_source` |
| `m_functional`, `m_address` | M = M memory at `m_address` when `m_functional` is 0; functional source `m_address` when it is 1 (4.1) | `fields` `m_source` |
| `misc` | by class, below | `misc_functions` |

Parity (bit 48) is not modelled: no memory holds a parity bit and no
parity error occurs (`word` `parity`; engine 3.3).

### 3.2 The miscellaneous function by class

| `misc` | ALU | BYTE | JUMP | DISPATCH | Fact |
|---|---|---|---|---|---|
| 0 | none | none | none | none | `misc_functions` `normal` |
| 1 | none | none | the machine halts after this step (2.1 step 12), whether or not the JUMP transfers and also when it writes the control store | none | `misc_functions` `HALT-CONS` |
| 2 | none | none | none | write dispatch memory instead of dispatching (7.7) | `misc_functions` `WRITE-DISPATCH-RAM` |
| 3 | none | the rotation count is modified by LC (6.1) | none [D] | the rotation count is modified by LC (6.1) | `misc_functions` `INSTRUCTION-STREAM`; `jump_conditions` `lc_rotate_jump` [D] |

### 3.3 Fields by class

Every bit of each class is one of the fields of 3.1 or of this table. A
field marked "no effect" is not read.

| Class | Fields | Rules |
|---|---|---|
| ALU | `destination` (as `dest_a_select`, `dest_unused_24`, `dest_a_address`, `dest_functional`, `dest_m_address`), `output_bus`, `alu_unused_9` (no effect), `alu_conditional`, `alu_function`, `carry_in`, `q_control` | 4.2, 5 |
| BYTE | `destination` as in ALU, `byte_mr`, `byte_sr`, `byte_length_minus_1`, `rotation` | 4.2, 6 |
| JUMP | `jump_new_pc`, `jump_r`, `jump_p`, `jump_n`, `jump_invert`, `jump_test_kind`, `jump_test` | 7.3, 7.6 |
| DISPATCH | `dispatch_constant`, `dispatch_push_own_address`, `dispatch_advance_stream`, `dispatch_unused_23` (no effect), `dispatch_address`, `dispatch_map`, `dispatch_length`, `rotation` | 7.4, 7.7 |

`alu_conditional` is bit 8 and `alu_function` bits 7-3 (`fields`
`alu_conditional` [D]). A JUMP and a DISPATCH have no destination: bits
25-12 are theirs.

## 4. Functional sources and destinations

### 4.1 The M source

With `m_functional` 0, M is M memory at `m_address`. With `m_functional`
1, `m_address` is a functional source (`m_sources`; codes are decimal,
`m_sources_note`). Bits the table does not name read 0.

| Code | Name | Value of M | Side effect |
|---|---|---|---|
| 0 | READ-I-ARG | the dispatch constant in bits 9-0 | none |
| 1 | MICRO-STACK-PNTR-AND-DATA | the SPC pointer in bits 28-24; the SPC word at the pointer in bits 18-0 | none |
| 2 | PDL-BUFFER-POINTER | the PDL pointer in bits 9-0 | none |
| 3 | PDL-BUFFER-INDEX | the PDL index in bits 9-0 | none |
| 4 | | stop form S2 [D] | |
| 5 | C-PDL-BUFFER-INDEX | the PDL-buffer word at the index | none |
| 6 | C-OPC-BUFFER | the OPC register in bits 13-0, which is `this` [D] | none |
| 7 | Q-R | Q | none |
| 8 | VMA | VMA | none |
| 9 | MEMORY-MAP-DATA | the map entry for the address in MD, as section 8 lays it out (`map` `map_data_source`) | none |
| 10 | READ-MEMORY-DATA | MD | none |
| 11 | LOCATION-COUNTER | LC in bits 25-0, with bit 0 reading 0 unless interrupt-control bit 29 is set; interrupt control in bits 29-26; need-fetch in bit 31 | none |
| 12 | MICRO-STACK-PNTR-AND-DATA-POP | as source 1 | then the SPC pointer is decremented modulo 32 |
| 13 | | 0 [D] (`m_sources` `reserved_13`) | none |
| 14-19 | | stop form S2 | |
| 20 | C-PDL-BUFFER-POINTER-POP | the PDL-buffer word at the pointer | then the PDL pointer is decremented modulo 1024 |
| 21 | C-PDL-BUFFER-POINTER | the PDL-buffer word at the pointer | none |
| 22 | | 0 [D] (`m_sources` `reserved_22`) | none |
| 23-31 | | stop form S2 | |

Neither pointer is checked for overflow or underflow (`spc_stack`
`no_pointer_write`, `pdl_buffer` `no_bounds`).

### 4.2 The destination of an ALU or BYTE instruction

O is the 32-bit value written: the output bus of an ALU instruction
(5.5) or the result of a BYTE instruction (6.3).

| `dest_a_select` | `dest_unused_24` | Effect | Fact |
|---|---|---|---|
| 1 | 0 | A memory at `dest_a_address` gets O. Nothing else is written; M memory is not, even for an address below 32 | `fields` `dest_a_select`; `sequencing` `m_writes_a` |
| 1 | 1 | stop form S3 | `fields` `dest_unused_24` [D] |
| 0 | 0 | the functional destination `dest_functional` gets O (table below); then M memory at `dest_m_address` gets O, and A memory at the same address gets O | `fields` `dest_a_select`; `sequencing` `m_writes_a` |
| 0 | 1 | no functional destination is written, whatever `dest_functional` holds; M memory and A memory at `dest_m_address` get O | `fields` `dest_unused_24` [D] |

Every ALU and BYTE instruction therefore writes: a word whose
destination field is 0 writes O to M location 0 and A location 0
(`functional_destinations` `none`).

Functional destinations (`functional_destinations`; codes are decimal,
`functional_destinations_note`):

| Code | Name | Effect |
|---|---|---|
| 0 | none | none |
| 1 | LOCATION-COUNTER | LC = O[25-0]; then LC bit 0 is cleared unless interrupt-control bit 29 is set; need-fetch is set |
| 2 | INTERRUPT-CONTROL | interrupt-control bits 29-26 = O[29-26]; if O bit 28 is 1 the busses are reset (section 10; `interrupt_control` `bus_reset` [D]) |
| 3-7 | | stop form S4 |
| 8 | C-PDL-BUFFER-POINTER | the PDL-buffer word at the pointer = O |
| 9 | C-PDL-BUFFER-POINTER-PUSH | the PDL pointer is incremented modulo 1024; then the PDL-buffer word at the pointer = O |
| 10 | C-PDL-BUFFER-INDEX | the PDL-buffer word at the index = O |
| 11 | PDL-BUFFER-INDEX | the PDL index = O[9-0] |
| 12 | PDL-BUFFER-POINTER | the PDL pointer = O[9-0] |
| 13 | MICRO-STACK-DATA-PUSH | push O[18-0] on the SPC stack (7.1) |
| 14 | OA-REG-LOW | `oa` bits 25-0 = O[25-0] (7.8) |
| 15 | OA-REG-HIGH | `oa` bits 47-26 = O[21-0] (7.8) |
| 16 | VMA | VMA = O |
| 17 | VMA-START-READ | VMA = O; then a read starts (section 8) |
| 18 | VMA-START-WRITE | VMA = O; then a write of MD starts (section 8) |
| 19 | VMA-WRITE-MAP | VMA = O; then the map is written (section 8; `map` `map_write_fields`) |
| 20-23 | | stop form S4 |
| 24 | MD | MD = O |
| 25 | MD-START-READ | MD = O; then a read starts at VMA (section 8) |
| 26 | MD-START-WRITE | MD = O; then a write of MD starts at VMA (section 8) |
| 27 | MD-WRITE-MAP | MD = O; then the map is written (section 8) |
| 28-31 | | stop form S4 |

All these writes take effect in the step that makes them, and the next
step's sources see them (`sequencing` `pass_around` [D]).

## 5. The ALU instruction

An ALU instruction computes a result R and a sign bit S from M, A,
`carry_in` (c) and Q, updates Q, forms the output bus O, and writes O to
the destination (4.2). The ALU keeps no carry or overflow flag: nothing
but R and S leaves it, and S is used only by the right shift of 5.5.

### 5.1 Which operation

| `alu_conditional` | `alu_function` bits 1-0 (word bits 4-3) | Operation | Fact |
|---|---|---|---|
| 0 | any | the function `alu_function` (5.2) | `alu_functions` |
| 1 | 0 | multiply step (5.3); word bits 7-5 and c have no effect | `conditional_alu` `decode` [D] |
| 1 | 1 | divide step (5.3), modified by word bits 6 and 5; word bit 7 and c have no effect | `conditional_alu` `decode` [D] |
| 1 | 2 or 3 | the function `alu_function` (5.2), all five bits, as if `alu_conditional` were 0 | `conditional_alu` `decode` [D] |

### 5.2 The 32 functions

Codes 0-15 are logical and ignore c; codes 16-31 are arithmetic
(`alu_mode_bit` [D]). The table copies the `result` of each
`alu_functions` entry, which is the authority.

| Code | Name | R | Code | Name | Exact value E |
|---|---|---|---|---|---|
| 0 | SETZ | 0 | 16 | | c - 1 |
| 1 | AND | M AND A | 17 | | (M AND A) - 1 + c |
| 2 | ANDCA | M AND NOT A | 18 | | (M AND NOT A) - 1 + c |
| 3 | SETM | M | 19 | | M - 1 + c |
| 4 | ANDCM | NOT M AND A | 20 | | (M OR NOT A) + c |
| 5 | SETA | A | 21 | | (M OR NOT A) + (M AND A) + c |
| 6 | XOR | M XOR A | 22 | M-A-1 | M - A - 1 + c |
| 7 | IOR | M OR A | 23 | | (M OR NOT A) + M + c |
| 8 | ANDCB | NOT M AND NOT A | 24 | | (M OR A) + c |
| 9 | EQV | NOT (M XOR A) | 25 | ADD | M + A + c |
| 10 | SETCA | NOT A | 26 | | (M OR A) + (M AND NOT A) + c |
| 11 | ORCA | M OR NOT A | 27 | | (M OR A) + M + c |
| 12 | SETCM | NOT M | 28 | | M + c |
| 13 | ORCM | NOT M OR A | 29 | | M + (M AND A) + c |
| 14 | ORCB | NOT M OR NOT A | 30 | | M + (M AND NOT A) + c |
| 15 | SETO | all ones | 31 | M+M | M + M + c |

1. **Logical function.** R is the table's value. S is bit 31 of R
   (`output_bus` `OUTPUT-SELECTOR-RIGHTSHIFT-1` [D]).
2. **Arithmetic function.** Take M, A and each parenthesised bitwise
   term as signed 32-bit two's-complement integers and compute E over
   the integers, without wrapping: every term is sign-extended before
   the sum, and no partial sum is reduced to 32 bits. R is E modulo
   2^32. S is 1 if E is negative and 0 otherwise, which is bit 32 of E
   in two's complement: the sign the result would have with no overflow
   (`alu_functions_note`; `output_bus` `OUTPUT-SELECTOR-RIGHTSHIFT-1`
   [D]).

For example, ADD of M = A = 2^31 - 1 with c = 0 gives R = 2^32 - 2, whose
bit 31 is 1, and S = 0; ADD of M = A = -2^31 gives R = 0 and S = 1.

### 5.3 The multiply and divide steps

Both read Q bit 0 as Q stands before this instruction's Q operation.

**Multiply step** (`conditional_alu` `MULTIPLY-STEP`, `carry` [D]). If Q
bit 0 is 1, R and S are those of E = M + A (rule 2 of 5.2, with no
carry-in). Otherwise R = M and S is bit 31 of M.

**Divide step** (`conditional_alu` `DIVIDE-STEP`,
`DIVIDE-REMAINDER-CORRECTION-STEP`, `DIVIDE-FIRST-STEP`, `carry` [D]).
Let `s` be 1 if Q bit 0 is 1 or word bit 6 is 1, and `neg` be bit 31 of
A.

| `s` | word bit 5 | `neg` | Result |
|---|---|---|---|
| 1 | 1 | either | R = M; S is bit 31 of M |
| 1 | 0 | 0 | E = M - A |
| 1 | 0 | 1 | E = M + A |
| 0 | either | 0 | E = M + A |
| 0 | either | 1 | E = M - A |

Where the table gives E, R and S follow rule 2 of 5.2; the sum has no
carry-in and the difference is the true difference. In words: the step
subtracts the magnitude of A when `s` is 1 and adds it when `s` is 0,
except that bit 5 with `s` 1 passes M through. With word bits 6 and 5
both set, `s` is 1 and the first row applies whatever Q bit 0 is
(`conditional_alu` `divide_bits_6_and_5` [D]).

The named forms are the same rule: DIVIDE-STEP is bits 6 and 5 clear,
DIVIDE-FIRST-STEP is bit 6, DIVIDE-REMAINDER-CORRECTION-STEP is bit 5.
The shifts the assembler pairs with each step are ordinary `q_control`
and `output_bus` values of the same word and need no rule of their own.

As values of `alu_function` with `alu_conditional` set (`conditional_alu`
`decode` [D]):

| `alu_function` | Operation |
|---|---|
| 0, 4, 8, 12, 16, 20, 24, 28 | multiply step |
| 1, 17 | DIVIDE-STEP |
| 5, 21 | DIVIDE-REMAINDER-CORRECTION-STEP |
| 9, 25 | DIVIDE-FIRST-STEP |
| 13, 29 | divide step with bits 6 and 5: R = M |
| every other code | the function of that code (5.2) |

### 5.4 Q

Q is updated from R, never from O (`q_control`).

| `q_control` | Name | New Q |
|---|---|---|
| 0 | none | Q |
| 1 | SHIFT-Q-LEFT | Q shifted left one; bit 0 = NOT (bit 31 of R) |
| 2 | SHIFT-Q-RIGHT | Q shifted right one; bit 31 = bit 0 of R |
| 3 | LOAD-Q | R |

### 5.5 The output bus

`Qold` is Q as it stood before 5.4 (`output_bus`).

| `output_bus` | Name | O |
|---|---|---|
| 0 | byte extractor | `rot(M, w[4-0])`: M rotated by the word's low five bits as they stand, with no mask and no merge; `misc` 3 does not modify the count [D] |
| 1 | OUTPUT-SELECTOR-NORMAL | R |
| 2 | OUTPUT-SELECTOR-RIGHTSHIFT-1 | R shifted right one, with S in bit 31 [D] |
| 3 | OUTPUT-SELECTOR-LEFTSHIFT-1 | R shifted left one, with bit 31 of `Qold` in bit 0 [D] |

With `output_bus` 0 the ALU still computes R and Q is still updated from
it. In an ALU word bits 4-0 are `alu_function` bits 1-0, `carry_in` and
`q_control`: the `rotation` field belongs to BYTE and DISPATCH, and
selector 0 reads the same five bits of an ALU word as its count
(`output_bus` `byte_extractor` [D]).

### 5.6 Order

1. Compute R and S from M, A, c and Q (5.1 to 5.3).
2. Compute the new Q from R and Q (5.4) and O from R, S, M and Q (5.5),
   both from Q as it stood before this instruction.
3. Store the new Q.
4. Write O to the destination (4.2).

## 6. The BYTE instruction

A BYTE instruction rotates M, builds a mask, merges M into A under the
mask and writes the result to the destination. It has no ALU, no carry
and no Q operation: bits 2-0 are part of the rotation count, and bits
13-12 are the mode, not an output selector (`byte_mask` `output_bus`,
`no_q`).

### 6.1 The rotation count

The count `n` is used by BYTE and DISPATCH. It is `rotation` unless
`misc` is 3, when LC modifies it so that the word selects the unit of
the instruction stream LC names:

| Interrupt-control bit 29 | `n` bits 2-0 | `n` bit 3 | `n` bit 4 | Fact |
|---|---|---|---|---|
| 0 (halfwords) | `rotation` bits 2-0 | `rotation` bit 3 | `rotation` bit 4 XOR NOT (LC bit 1) | `instruction_stream` `lc_rotate_halfword` [D] |
| 1 (bytes) | `rotation` bits 2-0 | `rotation` bit 3 XOR LC bit 0 | `rotation` bit 4 XOR LC bit 1 XOR LC bit 0 | `instruction_stream` `byte_mode` [D] |

LC is read as it stands when the instruction's sources have been read.
A JUMP that tests a bit does not use this rule (7.3).

### 6.2 The mask

Let `L` be `byte_length_minus_1`, and `r` be `n` if `byte_mr` is 1 and 0
otherwise (`byte_mask` `mask`).

1. `l = (r + L) mod 32`.
2. The right mask has ones in bits 31 to `r`; the left mask has ones in
   bits `l` to 0.
3. The mask is the AND of the two.

When `r + L` is 32 or more, `l` is below `r` and the mask is 0
(`byte_mask` `overflow`).

### 6.3 The four modes

`byte_mode` is `byte_mr` and `byte_sr` as one code (`byte_modes`).

| `byte_mode` | MR | SR | Name | O |
|---|---|---|---|---|
| 0 | 0 | 0 | | 0 [D] (`byte_modes` `unnamed_0`) |
| 1 | 0 | 1 | LDB | (`rot(M, n)` AND mask) OR (A AND NOT mask), the mask at bit 0 |
| 2 | 1 | 0 | SELECTIVE-DEPOSIT | (M AND mask) OR (A AND NOT mask), the mask at bit `n` |
| 3 | 1 | 1 | DPB | (`rot(M, n)` AND mask) OR (A AND NOT mask), the mask at bit `n` |

O is written to the destination (4.2).

### 6.4 Edge cases

Each follows from 6.1 to 6.3; none is a separate rule.

| Case | Result |
|---|---|
| LDB, any `n` and `L` | the mask is bits `L` to 0 and never overflows; `L` = 31 gives O = `rot(M, n)` |
| LDB with `n` = 0 | the low `L + 1` bits of M over A |
| DPB or SELECTIVE-DEPOSIT with `n + L` >= 32 | the mask is 0 and O = A; no bit of M is deposited, and the byte does not wrap to bit 0 |
| DPB or SELECTIVE-DEPOSIT with `n + L` = 31 | the mask is bits 31 to `n` |
| `byte_mode` 0 | O = 0 whatever M, A, `n` and `L` are, and the destination is still written |
| `misc` 3 | only `n` changes; with LDB the mask stays at bit 0 |
| A BYTE word with no A source | the assembler's default `a_source` is 2; the processor reads whatever A location 2 holds (`fields` `a_source`) |

## 7. Transfers

### 7.1 The SPC stack

The stack is 32 words of 19 bits with a 5-bit pointer (`spc_stack`
`geometry`). A word holds a return address in bits 13-0 and five
software bits in bits 18-14; bit 14 marks the main loop's return address
(`spc_stack` `word`).

* **Push x:** the pointer is incremented modulo 32; then the word at the
  pointer gets x (`spc_stack` `push`).
* **Pop:** the value is the word at the pointer; then the pointer is
  decremented modulo 32 (`spc_stack` `pop`).

Nothing sets the pointer directly and nothing detects overflow or
underflow (`spc_stack` `no_pointer_write`). The stack is pushed by
destination 13, by a CALL and by the control-store write, and popped by
source 12, by a return and by the control-store write.

### 7.2 Call and return

Both are written in terms of `unpc` as it stands during execution: after
step 3 of 2.1 it is the address two instructions after `this` in the
order of execution.

**Call with N bit `n`, own-address bit `b` and target T.** `b` is 0
except in a DISPATCH (7.4 rule 5).

1. Let `v = unpc - n - b`, computed over the integers. Push `v` modulo
   2^19 (`transfer_types` `CALL`, `sequencing` `call_return_address`,
   `return_address_wrap` [D]).
2. `unpc = T`. If `n` is 1, set `inhibit`.

Whenever `v` is not negative the pushed word is the address `v` with
bits 18-14 zero. `v` is negative only when `unpc` is below `n + b`: the
instruction that follows in execution is at address 16383, or, with
`b`, at 16383 or 0. The pushed word then has bits 18-14 set, as the
reference pushes it, and a return through it advances the instruction
stream.

Without N the instruction after the call executes and the return
address is the one after it. With N the instruction after the call is
inhibited and is itself the return address. Neither is always `this + 1`
or `this + 2`: when a transfer is already in progress `unpc` is that
transfer's target, and the rule is the same.

**Return:**

1. Pop a word `x` (7.1).
2. `T = x[13-0]`.
3. If bit 14 of `x` is 1, the instruction stream advances in this step
   (section 10), and if the advance started no fetch, bit 1 of `T` is
   set (`transfer_types` `RETURN`; `instruction_stream` `advance`,
   `advance_timing` [D]).
4. `unpc = T`.

The return of a JUMP, of a DISPATCH and of the POPJ bit are this one
rule. Bits 18-15 of `x` have no effect.

### 7.3 JUMP

1. If `jump_transfer` is 3, the JUMP writes the control store (7.6) and
   rules 2 to 5 do not apply.
2. **Condition.**
   * `jump_test_kind` 0: the condition is bit 0 of `rot(M, jump_test)`,
     so a count of 0 tests bit 0 and a count of 1 tests bit 31
     (`jump_conditions` `bit_test`). `misc` 3 does not change the count
     (`jump_conditions` `lc_rotate_jump` [D]).
   * `jump_test_kind` 1: `jump_test` selects the condition below. Values
     0 and 8-31 are stop form S6.

   | `jump_test` | Name | True when | Fact |
   |---|---|---|---|
   | 1 | JUMP-LESS-THAN | M < A, both as signed 32-bit integers [D] | `jump_conditions` `JUMP-LESS-THAN` |
   | 2 | JUMP-LESS-OR-EQUAL | M <= A, signed [D] | `jump_conditions` `JUMP-LESS-OR-EQUAL` |
   | 3 | JUMP-EQUAL | M = A | `jump_conditions` `JUMP-EQUAL` |
   | 4 | JUMP-ON-PAGE-FAULT | the page-fault flag is set (section 8) | `jump_conditions` `JUMP-ON-PAGE-FAULT`; `memory_interface` `page_fault_flag` |
   | 5 | | condition 4, or the interrupt request of section 10 while interrupt-control bit 27 is set [D] | `jump_conditions` `JUMP-ON-PAGE-FAULT-OR-INTERRUPT-PENDING`; `interrupt_control` `request` |
   | 6 | | condition 5, or interrupt-control bit 26, whatever bit 27 is [D] | `jump_conditions` `JUMP-ON-PAGE-FAULT-OR-INTERRUPT-PENDING-OR-SEQUENCE-BREAK` |
   | 7 | JUMP-ALWAYS | always | `jump_conditions` `JUMP-ALWAYS` |

   The comparisons use M and A directly; a JUMP has no ALU.
3. `jump_invert` 1 complements the condition, of either kind
   (`jump_conditions` `invert`).
4. **Not taken.** If the condition is false the JUMP does nothing more.
   A `popj` bit takes effect (`sequencing` `jump_taken`).
5. **Taken.** By `jump_transfer` (`transfer_types`), with `jump_n` as N
   and `jump_new_pc` as T:

   | `jump_transfer` | R | P | Name | Effect |
   |---|---|---|---|---|
   | 0 | 0 | 0 | BRANCH | `unpc = T`; if N, set `inhibit` |
   | 1 | 0 | 1 | CALL | call with N to T (7.2) |
   | 2 | 1 | 0 | RETURN | return (7.2), `jump_new_pc` ignored; then if N, set `inhibit` |

   A taken JUMP cancels the `popj` bit (`sequencing` `popj_bit` [D]).

### 7.4 DISPATCH

If `misc` is 2 the DISPATCH writes dispatch memory (7.7) and none of the
following applies. Otherwise, in this order:

1. **Byte.** With `n` from 6.1, take the low `dispatch_length` bits of
   `rot(M, n)`: none when the length is 0, at most seven (`dispatch`
   `byte`).
2. **Address.** `a = dispatch_address` OR the byte of rule 1. If
   `dispatch_map` is not 0, find the level-2 map entry for the address
   in MD (section 8) and OR into bit 0 of `a`: its bit 18 for
   `dispatch_map` 1, its bit 19 for 2, the OR of the two for 3
   (`dispatch` `map_select` [D]). `a` is 11 bits (`dispatch` `address`).
3. **Dispatch word.** `d` is dispatch memory at `a`: T = `d[13-0]`, N =
   bit 14, P = bit 15, R = bit 16 (`dispatch_memory` `fields`).
4. **Constant.** The dispatch constant gets `dispatch_constant`
   (`dispatch` `constant`). M was read before this, so a DISPATCH whose
   M source is READ-I-ARG dispatches on the old constant.
5. **Own address.** `b` is 1 if `dispatch_push_own_address` is 1 and N
   is 1, and 0 otherwise (`dispatch` `push_own_address` [D]).
6. **Advance.** If `dispatch_advance_stream` is 1 the instruction stream
   advances (section 10). Nothing is done with whether it started a
   fetch: no return address is altered (`dispatch` `advance`).
7. **Inhibit.** If N is 1, set `inhibit`, for every transfer type
   (`dispatch` `n_bit`).
8. **Transfer**, by R and P (`transfer_types`):

   | R | P | Name | Effect | `popj` bit |
   |---|---|---|---|---|
   | 0 | 0 | BRANCH | `unpc = T` | cancelled |
   | 0 | 1 | CALL | call with N, `b` and T (7.2) | cancelled |
   | 1 | 0 | RETURN | return (7.2); T is ignored | cancelled: one pop, not two |
   | 1 | 1 | FALL-THROUGH | `unpc = (unpc - b) mod 16384` (`sequencing` `own_address_wrap` [D]) | takes effect |

   (`dispatch` `popj` [D]; `sequencing` `popj_bit` [D].)

With `b` set, a CALL pushes the DISPATCH's own address, so the DISPATCH
executes again on return, and a FALL-THROUGH makes the inhibited
instruction be fetched again, so it executes after one empty step. A
BRANCH and a RETURN replace `unpc`, and `b` has no effect on them.

### 7.5 POPJ

After the instruction's own work (2.2 step 4), a `popj` bit that was not
cancelled performs a return (7.2) and sets no `inhibit`: the instruction
after this one still executes, and the one after that is the return
address (`sequencing` `popj_bit` [D]).

| Instruction carrying `popj` | Returns |
|---|---|
| ALU, BYTE | yes |
| JUMP, condition false | yes |
| JUMP, taken | no |
| DISPATCH with BRANCH, CALL or RETURN | no |
| DISPATCH with FALL-THROUGH | yes; an N bit still inhibits the next instruction |
| DISPATCH writing dispatch memory; JUMP writing the control store; a word reading source 12 or writing destination 13 | stop form S7 |

### 7.6 The control-store write

A JUMP with `jump_transfer` 3 (`transfer_types` `WRITE-I-MEM` [D]):

1. Makes a control-store write pending: the address is `jump_new_pc`,
   the word has A[15-0] in bits 47-32 and M in bits 31-0. M is the M
   source as read, not rotated.
2. Pushes `unpc` and pops it again (7.1). The pointer ends where it
   started and the word above it holds `unpc` with bits 18-14 zero.
3. Does nothing else. The condition is not evaluated, so `jump_invert`,
   `jump_test_kind` and `jump_test` are not read; there is no
   transfer and no inhibit, and `jump_n` has no effect.

The word is stored at the end of the next step, after that step has
fetched (2.1 steps 4 and 8). The instruction after the JUMP therefore
executes, with its old word if it is the one written, and the control
store never changes inside a step (engine 3.2). A writing JUMP whose
`misc` is 1 halts with its write still pending; the reference has stored
the word by then, so a comparison at that halt sees the difference.

### 7.7 The dispatch-memory write

A DISPATCH with `misc` 2 (`dispatch` `write` [D]):

1. Dispatch memory at `dispatch_address` gets A[16-0], where A is A
   memory at `a_source`. No byte of M and no map bit enters the address.
2. Does nothing else: the dispatch constant is unchanged, the
   instruction stream does not advance even if `dispatch_advance_stream`
   is 1, no dispatch word is read, and there is no transfer and
   no inhibit.

### 7.8 OA modification

Destinations 14 and 15 set a half of `oa` (4.2). The next step that
executes ORs `oa` into its word before anything is decoded and clears
`oa`; an inhibited step leaves it (2.1 steps 2, 6 and 7; `sequencing`
`oa_modification` [D]). A destination loads its half. `oa` is zero when
a word executes (2.1 step 7), so loading a half and ORing into it give
the same `oa`, and the half the word did not write stays zero. One
instruction writes one destination, so one instruction sets one half.

### 7.9 Worked sequences

Addresses are decimal and each line is one step.

**CALL.** 100 holds a taken JUMP, CALL to 500; 510 holds a RETURN
without N.

| N of the CALL | Steps | Pushed |
|---|---|---|
| 0 | 100 (push, `unpc` = 500), 101 executes, 500 ... 510 (pop), 511 executes, 102 | 102 |
| 1 | 100 (push, `unpc` = 500, inhibit), 101 inhibited, 500 ... 510 (pop), 511 executes, 101 executes | 101 |

**DISPATCH with `dispatch_push_own_address`.** 200 holds the DISPATCH
and the dispatch word has N set, so `b` is 1. During its execution
`unpc` is 202.

| Dispatch word | Steps |
|---|---|
| CALL to 600 | 200 (push 202 - 1 - 1 = 200, `unpc` = 600, inhibit), 201 inhibited, 600 ..., and the return goes to 200 |
| FALL-THROUGH | 200 (`unpc` = 201, inhibit), 201 inhibited, 201 executes, 202 |

**Control-store write.** 300 holds a JUMP that writes word W at 301.
Step 300 makes the write pending. Step 301 fetches and executes the old
word at 301, then stores W. A later fetch of 301 reads W.

## 8. Memory cycles and the map

Part 2 of this contract (plan S2.1b). Part 1 relies on it for: the
delivery of a read's word to MD (2.1 step 5); the cycles and the map
write that destinations 17-19 and 25-27 start (4.2); the layout of
source 9 (4.1); the level-2 entry a map dispatch reads (7.4 rule 2); the
page-fault flag JUMP conditions 4 to 6 test (7.3); the map's write mark
(2.4); and the stops that depend on a bus address (2.3).

## 9. PDL buffer addressing

Part 2 of this contract (plan S2.1b). The pointer and index operations
of the sources and destinations are in 4.1 and 4.2.

## 10. Instruction stream and interrupts

Part 2 of this contract (plan S2.1b). Part 1 relies on it for: the
advance, and whether it started a fetch (7.2 rule 3, 7.4 rule 6); the
interrupt request (7.3); and the bus reset that a write of interrupt
control with bit 28 set makes (4.2).

## 11. Fetch source and generation

Part 2 of this contract (plan S2.1b). Part 1 relies on it for `fetch`
(2.1 step 1), the store of a control-store word (2.1 step 8) and the
PROM-disable change (2.1 step 9).

## 12. Mode register, reset and the boot signal

Part 2 of this contract (plan S2.1b).

## 13. Defaults in force

Each row is a `cadr.json` entry whose status is `unverified` or
`oracle-only` and on which a rule of sections 1 to 7 rests. The rule is
the entry's `default`. The entry's `default_basis` gives the basis and
its `confirm` the experiment that closes it, by the letters of engine
4.5's register; this table does not repeat them. If an experiment
cannot answer, the default stays: lockstep against usim holds either
way, and `docs/compatibility.md` lists a fact whose only source is usim
(engine 4.2).

| Entry | Rule |
|---|---|
| `fields` `dest_unused_24` | 2.3 S3, 4.2 |
| `fields` `alu_conditional` | 3.3 |
| `m_sources` `illegal_4` | 2.3 S2 |
| `m_sources` `reserved_13`, `reserved_22` | 4.1 |
| `output_bus` `byte_extractor` | 5.5 |
| `output_bus` `OUTPUT-SELECTOR-RIGHTSHIFT-1` | 5.2, 5.5 |
| `output_bus` `OUTPUT-SELECTOR-LEFTSHIFT-1` | 5.5 |
| `alu_mode_bit` | 5.2 |
| `conditional_alu` `decode`, `carry`, `divide_bits_6_and_5` | 5.1, 5.3 |
| `byte_modes` `unnamed_0` | 6.3 |
| `jump_conditions` `illegal_0`, `codes_8_to_31` | 2.3 S6 |
| `jump_conditions` `JUMP-LESS-THAN`, `JUMP-LESS-OR-EQUAL` | 7.3 |
| `jump_conditions` `JUMP-ON-PAGE-FAULT-OR-INTERRUPT-PENDING`, `JUMP-ON-PAGE-FAULT-OR-INTERRUPT-PENDING-OR-SEQUENCE-BREAK`; `interrupt_control` `request` | 7.3 |
| `jump_conditions` `lc_rotate_jump` | 3.2, 7.3 |
| `transfer_types` `WRITE-I-MEM` | 2.3 S6, 7.6 |
| `dispatch` `map_select` | 7.4 |
| `dispatch` `write` | 7.7 |
| `dispatch` `push_own_address` | 7.4 |
| `dispatch` `popj` | 7.4, 7.5 |
| `sequencing` `popj_bit` | 7.3, 7.5 |
| `sequencing` `popj_forbidden` | 2.3 S7 |
| `sequencing` `oa_modification` | 2.1, 7.8 |
| `sequencing` `pass_around` | 2.4, 4.2 |
| `sequencing` `return_address_wrap` | 7.2 |
| `sequencing` `own_address_wrap` | 7.4 |
| `pdl_buffer` `push_and_pop` | 2.3 S5 |
| `opc` `registers` | 1, 2.1, 4.1 |
| `instruction_stream` `need_fetch` | 4.1, 4.2 |
| `instruction_stream` `lc_rotate_halfword` | 6.1 |
| `instruction_stream` `byte_mode` | 4.1, 4.2, 6.1 |
| `instruction_stream` `advance_timing` | 7.2 |
| `interrupt_control` `bus_reset` | 4.2 |
| `reset_and_boot` `prom_geometry` | 1 |

## 14. Tests

Engine section 12 pairs each passing case with a seeded failure, and its
rows for the ALU, byte and Q, for sequencing and for delayed effects
cover sections 5 to 7. The pairs below are those this contract adds or
makes exact. A seed is a build in which the one named thing is wrong;
the test must fail under it.

| Rule | Passing case | Seeded failure it must catch |
|---|---|---|
| 2.1 step 2, 2.3 | One word of each form S1 to S7, executed directly and built by `oa`: the stop names the form, and the whole machine state equals the state before the step | The check made after the sources are read (the pop of S5 and S7 moves a pointer); one form dropped from the check; the form tested on the word before `oa` |
| 2.1 steps 6, 7 | An inhibited step between an OA write and the next executed word, built by setting the pending group directly: the word after the inhibited step is modified | `oa` cleared in the inhibited step |
| 2.1 step 12 | A taken JUMP with `misc` 1 and a CALL: the stop is `HALT`, `unpc` is the target and the stack holds the return address | The halt taken before the transfer |
| 2.4 | A push to the PDL buffer followed by a read of the same word, and the same with one step between: the H18 count is 1, then 0 | The mark kept for two steps; the mark not cleared by an inhibited step |
| 4.1 | Each source code over chosen state; the pop sources read before they decrement | The decrement made before the read; source 11 without the interrupt-control bits |
| 4.2 | Each destination code; an M-memory write appears in A memory, an A-memory write below 32 does not appear in M memory; a word with destination field 0 changes M and A location 0 | The A copy omitted; an A write copied to M; `dest_unused_24` with `dest_a_select` 0 writing the functional destination |
| 5.2, 5.5 | H2 vectors: the right shift of an overflowing ADD and of each logical function | S taken as bit 31 of R; S taken as the carry out of bit 31 |
| 5.3 | H3 vectors over the 32 conditional codes, both signs of A and both values of Q bit 0 | Q bit 0 read after the Q shift; the two rows for negative A exchanged |
| 5.4, 5.5 | A divide step with bits 31 and 30 of Q differing; LOAD-Q with a shifting output bus | The left shift taking the new Q; LOAD-Q taking O |
| 6.2, 6.4 | H4 vectors over all 32 by 32 rotation and length pairs in each mode | The left index not reduced modulo 32, so an overflowing byte wraps; mode 0 merging |
| 6.1 | `misc` 3 with LC bit 1 at 0 and at 1, in BYTE and in DISPATCH | The XOR taken with LC bit 1 itself; the rule applied to a JUMP |
| 7.3 | The signed conditions over boundary operands; a writing JUMP whose condition field is 0 | An unsigned compare; S6 applied to the writing JUMP |
| 7.4 | A map dispatch with length 1, M bit 0 set and each `dispatch_map` value; bit 25 with each transfer type (the sequences of 7.9) | The map bit replacing bit 0; the constant loaded before M is read; `b` set without N |
| 7.2, 7.4 | A JUMP CALL with N executed at 16382: the pushed word is all ones in 19 bits, and the return through it advances the stream. A DISPATCH with `b` 1 while `unpc` is 0: a CALL pushes 2^19 - 2, and a FALL-THROUGH makes the next fetch address 16383 | The return address reduced modulo 16384; the FALL-THROUGH's `unpc` not reduced |
| 7.8 | A word modified through its high half that itself writes OA-REG-LOW: the next word is modified in its low half only | `oa` cleared after the word executes, so the write is lost; `oa` not cleared, so the high half is applied again |
| 7.6, 7.7 | The sequences of 7.9; a dispatch write with a nonzero length and bit 24 set | The M byte ORed into the write address; the stream advanced; the control-store word stored in the JUMP's own step |

## 15. Decisions for the owner

1. **The state after a word-form stop.** This contract checks the forms
   of 2.3 before the step has any effect, so the machine stops in the
   state before the offending word and `steps` does not count it. The
   alternative is to stop where each form is met, leaving the state
   partly advanced. Recommended: as written. Every form of sections 1 to
   7 is a function of the word alone, so one check serves all seven, a
   state image taken at the stop shows the machine about to execute the
   word the report names, and no later rule has to say what a
   half-executed step leaves. A control-store write the step before
   requested is then still pending in that image, not lost; the
   reference has stored it by then.
2. **The return address at the wrap.** The reference subtracts from its
   next-fetch address without reducing the result, so a call with N
   whose following instruction is at 16383 pushes a word with bits
   18-14 set, and a FALL-THROUGH with the own-address bit there fetches
   outside the reference's control store. The contract follows the
   reference for the pushed word (7.2) and reduces the fetch address
   for safety (7.4). Recommended: reduce the address in the reference
   fork wherever it is decremented, then make `sequencing`
   `return_address_wrap` the documents' rule, a 14-bit address with
   zero software bits. That removes the oracle's out-of-range fetch and
   one rule that exists only to match it. No word of the PROM or
   microcode 323 is known to reach the case, and no census has looked.
3. **Bit 24 of the destination with bit 25 clear.** `fields`
   `dest_unused_24` gives usim's behaviour, in which the functional
   destination is dropped and M and A are still written, while a
   reserved destination code with bit 24 clear stops (S4). Recommended:
   make the form a stop as well, on the `unused` basis the census
   supports (no word of the PROM or microcode 323 sets bit 24), so that
   every destination no document defines is treated one way. The
   contract follows the profile entry.
