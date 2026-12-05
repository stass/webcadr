# Machine contract

This contract states what one step of the CADR processor does, as the
microinstruction emulator T0 performs it (`docs/microcode-engine.md`
section 3, cited here as "engine 3.2"). It is the prose over
`profiles/100/strata/cadr.dl`, which holds every hardware fact with its
citations, its status and, for a disputed fact, its default and the basis
of that default (engine 4.2). It is written for the implementer of the
step function, who works from this document and the profile tables alone
and reads neither the reference simulator nor the microcode.

Sections 1 to 7 give the machine state, the step, the four instruction
classes, the functional sources and destinations, the ALU, the BYTE
instruction, and the JUMP and DISPATCH instructions with everything that
changes the order of execution. Sections 8 to 12 give memory cycles, the
map and the bus access; PDL buffer addressing; the instruction stream
and interrupts; the fetch source and its generation; and the mode
register, reset, the boot signal, the halt and power-on. Device
registers are the [device contract](device-contract.md)'s, and the
layout of a state image the [state contract](state-contract.md)'s.

**Conventions.** Numbers are decimal unless marked octal. Bit 0 is the
least significant; a field is written high-low (`word` `bit_numbering`).
A name in code font inside a rule, such as `dest_m_address`, is a field
of `cadr.dl` `fields`, which gives its bits; this contract does not
repeat them. A citation in parentheses names the `cadr.dl` section and
entry that hold the fact, as (`m_sources` `Q-R`). In formulas AND, OR,
XOR and NOT are bitwise on 32-bit words, `rot(x, n)` is `x` rotated left
by `n` bits in 32 bits, and `x[h-l]` is bits h to l of `x`.

**Defaults.** Where the documents and the reference simulator usim
disagree, or the documents are silent, the rule here is the entry's
`default` (engine 4.2), and lockstep against usim running the real
microcode settles it. Such a rule carries the mark **[D]**; section 13
lists every one.

## 1. Machine state

The state is engine 3.1's. Widths are those of `cadr.dl` `sizes` and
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
| stream advance due | 1 bit | a return through an SPC word whose bit 14 is set (7.2); reset clears it (12.2) | 2.1, 10.2 |
| PROM-disable change, `due` | 1 bit (11.1) | 2.1 step 9 and reset (11.3) | `fetch` (11.2) |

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
address, is closed by 4.2: the A write address is bits 23-14, and bit 24
never reaches it.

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
   2.3 the step ends here with the stop `UNIMPLEMENTED`. So it does if
   `inhibit` is clear, a stream advance is due, and `w` writes LC, or
   starts a memory cycle (granted or refused) while need-fetch is set
   (10.2). No state has changed: `upc`, `oa` and every pending field
   are as they were.
3. **Advance.** `this = upc`; `upc = unpc`; `unpc = (unpc + 1) mod 16384`
   (`sequencing` `pc`). Slot 0 of the OPC registers gets `this`, in an
   inhibited step too (`opc` `registers` [D]).
4. **Take the pending write and advance.** If the pending group holds a
   control-store write, remove it and keep it for step 8. If it holds a
   due stream advance, remove it: this step advances the stream (10.2).
5. **Deliver a read.** If a read's word is due in MD in this step, MD
   takes it (section 8).
6. **Inhibited step.** If `inhibit` is set: clear it, make the due
   advance if step 4 took one (10.2), and go to step 8. An inhibited
   DISPATCH makes no advance of its own (`dispatch` `advance` [D]).
   The instruction has no effect; `oa` is kept for the next step that
   executes (`sequencing` `lookahead`, `oa_modification` [D]).
7. **Execute.** Otherwise set `oa = 0`, then execute `w` as 2.2 gives.
   `oa` is cleared before the word executes, so an OA destination in
   this word writes into a zero `oa` (7.8). `w` is used for every field,
   class and POPJ included; the control store is not changed by the
   modification. Then make this step's stream advance, if any: one
   advance when step 4 took a due one, the word is a DISPATCH whose
   `misc` is not 2 with `dispatch_advance_stream` set (7.4 rule 6), or
   both (10.2). A dispatch-memory write (`misc` 2, 7.7) makes a due
   advance and none of its own.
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
| S3 | the class is ALU or BYTE, `dest_a_select` is 0 and `dest_unused_24` is 1 | `fields` `dest_unused_24` [D] |
| S4 | the class is ALU or BYTE, `dest_a_select` and `dest_unused_24` are 0, and `dest_functional` is 3-7, 20-23 or 28-31 | `functional_destinations_note` |
| S5 | the class is ALU or BYTE, `dest_a_select` and `dest_unused_24` are 0, `dest_functional` is 9, and the M source is functional source 20 | `pdl_buffer` `push_and_pop` [D] |
| S6 | the class is JUMP, `jump_transfer` is not 3, `jump_test_kind` is 1, and `jump_test` is 0 or 8-31 | `jump_conditions` `illegal_0` [D], `codes_8_to_31` [D]; `transfer_types` `WRITE-I-MEM` [D] |
| S7 | `popj` is 1 and the word is a DISPATCH with `misc` 2, or a JUMP with `jump_transfer` 3, or reads functional source 12, or is an ALU or BYTE word with `dest_a_select` and `dest_unused_24` 0 and `dest_functional` 13 | `sequencing` `popj_forbidden` [D] |

The forms are tested in the order S1 to S7 and the report names the
first that holds. An inhibited step is not checked: its word has no
effect. Section 8 adds the stops that depend on a bus address; they are
not forms of the word and this rule does not cover them.

An `UNIMPLEMENTED` stop, of this table or of 8.12, is terminal:
`lm_run` executes no further step and returns the stop again until a
boot signal or the load of a state image, and `lm_save_state` refuses
the machine (engine section 10; `docs/state-contract.md` 5).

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
3. A step adds at most one to the count. A word reads one M source, so
   item 2 holds at most once. A step also leaves at most one of the
   three marks: an ALU or BYTE word has one functional destination and
   pushes nothing, and a JUMP or a DISPATCH has no destination and can
   leave only the SPC mark, through its push. The next step can match
   only that one mark, so item 2 and the map rule of 8.11 never both
   hold in one step.
4. The count is an instrument. No rule of the machine reads it.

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
| 1 | 1 | as for `dest_unused_24` 0: A memory at `dest_a_address` (bits 23-14) gets O and nothing else is written; bit 24 has no effect | `fields` `dest_unused_24` [D] |
| 0 | 0 | the functional destination `dest_functional` gets O (table below); then M memory at `dest_m_address` gets O, and A memory at the same address gets O | `fields` `dest_a_select`; `sequencing` `m_writes_a` |
| 0 | 1 | stop form S3 | `fields` `dest_unused_24` [D] |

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

The functional destination is finished, the cycle it starts included
(8.3), before M memory and A memory at `dest_m_address` are written
(`sequencing` `destination_order` [D]). The order shows only when that
cycle reaches A memory through the pages of 8.6 at the word
`dest_m_address` names. A write cycle of destination 18 or 26 stores MD
there and O then replaces it, so the location ends holding O. A read
cycle of destination 17 or 25 takes the word the location held before O
is written.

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

1. Let `v = (unpc - n - b) mod 16384`. Push `v` (`transfer_types`
   `CALL`, `sequencing` `call_return_address`, `return_address_wrap`
   [D]).
2. `unpc = T`. If `n` is 1, set `inhibit`.

The pushed word is the address `v` with bits 18-14 zero. The reduction
matters only when `unpc` is below `n + b`: the instruction that follows
in execution is at address 16383, or, with `b`, at 16383 or 0. The
reference reduces the address the same way.

Without N the instruction after the call executes and the return
address is the one after it. With N the instruction after the call is
inhibited and is itself the return address. Neither is always `this + 1`
or `this + 2`: when a transfer is already in progress `unpc` is that
transfer's target, and the rule is the same.

**Return:**

1. Pop a word `x` (7.1).
2. `T = x[13-0]`.
3. If bit 14 of `x` is 1, the return ends a macroinstruction: bit 1 of
   `T` is set if need-fetch is clear once this step has written its
   destinations (a write of LC sets it, 10.1). An advance this step
   makes itself, due or a DISPATCH's, comes at its end and does not
   count (10.2). An advance of the
   instruction stream becomes due at the end of the next step (10.2;
   `transfer_types` `RETURN`; `instruction_stream` `advance`,
   `advance_timing`).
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
6. **Advance.** If `dispatch_advance_stream` is 1 the step advances the
   instruction stream at its end (2.1 step 7, section 10). No return
   address is altered, and a RETURN transfer of this DISPATCH through
   a bit-14 word takes bit 1 from need-fetch before this advance (7.2
   rule 3, 10.2; `dispatch` `advance` [D]).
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
   is 1 (an advance already due is made, 2.1 step 7), no dispatch word
   is read, and there is no transfer and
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

The processor reaches main memory and every device through one
operation, the memory cycle. VMA holds the address and MD the data; the
map turns the address into a physical one and says whether the cycle is
allowed; the bus access performs it. T0 does all of this in the step
that starts the cycle (`memory_interface` `cycle_timing` [D]). The one
effect left for later steps is a read's word, which reaches MD two steps
on (8.4). There are no waits, no clock phases and no memory parity
(`memory_interface` `parity_trap`; engine 3).

In sections 8 to 12 physical addresses, Unibus addresses, page numbers
and register values written with a leading address are octal; bit
numbers and everything else are decimal unless marked.

### 8.1 VMA and MD

VMA and MD are 32-bit registers. Sources 8 and 10 read them and
destinations 16-19 and 24-27 load them (4.1, 4.2; `memory_interface`
`vma`, `md`). The map uses bits 23-0 of an address and ignores bits
31-24. VMA bits 31-24 are stored and read back; only a map write uses
them (8.9).

A cycle takes its address from VMA and a write takes its data from MD,
whichever register the destination loaded. The destination loads its
register first and then starts what it starts (`memory_interface`
`destinations`):

| Destination | Loads | Then |
|---|---|---|
| 17 VMA-START-READ | VMA | a read at the new VMA |
| 18 VMA-START-WRITE | VMA | a write of MD at the new VMA |
| 19 VMA-WRITE-MAP | VMA | a map write: controls and data from the new VMA, address from MD (8.9) |
| 25 MD-START-READ | MD | a read at VMA as it stands; MD holds O until the word arrives (8.4) |
| 26 MD-START-WRITE | MD | a write of the new MD at VMA as it stands |
| 27 MD-WRITE-MAP | MD | a map write: address from the new MD, controls and data from VMA |

### 8.2 The map

The map is two memories (`map` `level_1`, `level_2`; `sizes`
`map_level_1`, `map_level_2`):

* level 1: 2,048 entries of 5 bits, one for each block of 32 pages;
* level 2: 1,024 entries of 24 bits.

A page is 256 words. For a 32-bit word `a`, of which bits 23-0 are
used, `map(a)` is the pair (`l1`, `l2`):

```
l1 = level_1[a[23-13]]
l2 = level_2[l1 * 32 + a[12-8]]
```

Both indexes are fields exactly as wide as their memories, so no value
of `a` or of a level-1 entry addresses outside them (section 1).

A level-2 entry holds (`map` `level_2_entry`):

| Bits | Field | Meaning |
|---|---|---|
| 23 | access | 1: a cycle is permitted (`map` `permission_polarity` [D]) |
| 22 | write | 1: a write is permitted, when access is too [D] |
| 21-14 | software | not used by a cycle; a map dispatch reads bits 18 and 19 (7.4) |
| 13-0 | page | the physical page number |

The map is used with VMA by a cycle (8.3) and with MD by source 9
(8.10), by a map dispatch (7.4) and by a map write (8.9)
(`memory_interface` `map_address`). Nothing else reads or writes it: the
microcode loads it from the guest's page tables, and the runtime never
reads those tables (engine 3.4). At power-on every entry is 0, so every
page refuses every cycle until the PROM maps it.

### 8.3 Starting a cycle

`start(kind)`, with `kind` read or write, is the one routine behind
destinations 17 and 25 (read), 18 and 26 (write) and the fetch the
instruction stream makes (read, 10.2). It does the following in order.

1. `(l1, l2) = map(VMA)`.
2. The cycle is **granted** if `l2` bit 23 is 1 and, for a write, `l2`
   bit 22 is 1 as well (`map` `permission_polarity` [D]).
3. The page-fault flag becomes 1 if the cycle is not granted and 0 if it
   is, replacing whatever it held (8.5).
4. A cycle that is not granted is **refused**: nothing reaches the bus,
   memory and every device are unchanged, and no error bit is set
   (`memory_interface` `refused_cycle` [D]). A refused read takes the
   word 0.
5. A granted cycle goes where 8.6 sends it. A read takes the word that
   comes back; a write sends MD.
6. A read, granted or refused, puts its word in flight (8.4).

A write changes nothing of the read in flight, and neither kind changes
MD in the step that starts it.

A step starts at most one cycle: its destination's, or the fetch of
the stream advance it makes at its end (2.1 steps 6 and 7, 10.2). The
two never meet: a DISPATCH, the only word with an advance of its own,
writes no destination, and a step with a due advance that starts a
cycle while need-fetch is set stops before it has any effect (2.1 step
2). A word that starts a cycle and returns through a bit-14 SPC word
(by its POPJ bit, say) starts its cycle in its own step, s; the fetch,
if the advance makes one, is made at the end of step s + 1. A later
cycle's VMA, page-fault flag and read in flight replace an earlier
one's, so the fetch replaces those the word's cycle left. A read the
word started is due in MD at the start of step s + 2 (8.4); the fetch
replaces it first, so its word never reaches MD. Step s + 1 reads MD
before any of this: the word's own read is not yet due there, so MD is
as step s left it or takes the word of a read started in step s - 1.

### 8.4 The read in flight

The pending group holds one read in flight: `md_due`, the number of step
starts until the word replaces MD (0 for none, else 1 or 2), and
`md_word`, the word (`docs/state-contract.md` 1.3; `memory_interface`
`cycle_timing` [D]).

* A read started in step s sets `md_due` to 2 and `md_word` to its word.
  A read already in flight is replaced: its word never reaches MD.
* Step 5 of 2.1, in every step, inhibited or not: if `md_due` is not 0,
  subtract 1; if it is then 0, MD takes `md_word` and `md_word` becomes
  0.

So step s + 1 still reads the old MD, and step s + 2 reads the word,
from its first source on. An MD load in step s + 1, or by the starting
step itself (destination 25), is overwritten at the start of step s + 2.
A read started in step s + 1 puts the count back to 2, and the first
read's word is lost. A refused read delivers 0 the same way
(`memory_interface` `refused_cycle` [D]).

The memo has the machine wait when an instruction touches VMA, MD or the
map while a cycle is in progress; T0 never waits. H6a tests whether any
order of instructions tells the two apart.

### 8.5 The page-fault flag

One flag: the last started cycle was refused (`memory_interface`
`page_fault_flag`; `docs/state-contract.md` 1.2). It is written by step
3 of 8.3 at every start, by a destination or by the instruction stream,
and by reset, which sets it (12.2; `reset_and_boot` `reset_fault_flag`
[D]). Nothing else changes it: a map write, source 9 and a map dispatch
leave it alone.

JUMP conditions 4, 5 and 6 read it (7.3). A JUMP has no destination, so
the only cycle that can start in a JUMP's step is a stream fetch, made
at the end of the step (10.2) after the condition has been evaluated;
the condition therefore sees the flag as the previous steps left it.

Read and write permission differ, so a write to an address a read was
just granted can still be refused; the flag after the write is the
write's.

### 8.6 Where a granted cycle goes

With `page` = `l2[13-0]`, the first row that applies decides:

| When | The cycle reaches | Fact |
|---|---|---|
| `page` is 35774 to 35777 | A memory, word (`page` - 35774) * 256 + VMA[7-0], which is 0 to 1023. A write stores MD there and does not write M memory, even below location 32 | `bus_address_space` `xbus_memory_top` [D]; `sequencing` `m_writes_a` |
| `page` is 36000 | the bus access (8.7) at physical address 17000000 + VMA[14-0], inside the TV memory | `bus_access` `tv_page_rule` [D] |
| otherwise | the bus access at physical address `page` * 256 + VMA[7-0], a 22-bit address | `map` `physical_address` |

The first two rows belong to the cycle, not to the bus: they apply
whatever the configured memory is. A disk transfer makes no cycle and
does not use the bus access: it reads and writes main memory through
the physical-memory store routine of 8.7, with the device contract's own
rule for an address outside the configured memory (device contract
6.6), so it meets neither these rows nor the tables of 8.7.

### 8.7 The bus access

The bus access is one routine pair, a read and a write of a 22-bit
physical word address, and the only path from guest addresses to host
memory outside the internal memories (engine 8.1, 8.3). With `frames`
the configured memory in pages (`docs/state-contract.md` 3.6):

| Physical address | Read | Write | Fact |
|---|---|---|---|
| below `frames` * 256 | the store's word, by checked index | stores the word | `bus_address_space` `xbus_memory` |
| from `frames` * 256 to 16777777 | 37777777777 (all ones); no error bit | dropped; no error bit | `bus_access` `nonexistent_memory` [D] |
| 17000000-17377777 | Xbus I/O, below | | `bus_address_space` `xbus_io` |
| 17400000-17777777 | the Unibus, below | | `bus_address_space` `unibus` |

One write routine is the single writer of physical memory while the
machine runs; the bus access and the disk controller's transfers both
call it, and only a load also resets frames. In a partial
state image a frame the image does not record is absent, and a cycle
that reaches it stops `FAULT` (`docs/state-contract.md` 3.6).

**Xbus I/O.** A register is 32 bits. The first row that applies:

| Physical address | Reaches | Fact |
|---|---|---|
| 17000000-17077777 | the TV memory (device contract 8) | `xbus_io_devices` `tv_memory` [D] |
| 17377760-17377767 | the TV control registers (device contract 8) | `xbus_io_devices` `tv_control` [D] |
| 17377774-17377777 | the disk controller (device contract 6) | `xbus_io_devices` `disk_controller` |
| any other | unclaimed: a read gives 0, a write is dropped, and each sets Xbus NXM, bit 0 of the bus interface's error status, and no other bit | `bus_access` `nonexistent_memory` [D] |

The unclaimed addresses the boot or the system is known to reach are
17377400, which the PROM reads and rewrites once per boot
(`xbus_io_devices` `prom_parity_fix_word` [D]), the color TV's ranges
(`color_tv_memory`, `color_tv_control` [D]) and the second disk
controller's (device contract 1).

**The Unibus.** Word n of the range is Unibus byte address 2n, so the
Unibus address is (physical address - 17400000) * 2, always even. A
register is 16 bits: a read returns it in bits 15-0 with bits 31-16
zero, and a write sends bits 15-0 of MD (`bus_address_space` `unibus`).
The first row that applies:

| Unibus address | Reaches | Fact |
|---|---|---|
| 140000-177777 | the Unibus map's window: stop (8.12) | `unibus_addresses` `unibus_map_window`; engine 3.3 |
| 764000-764176 | the I/O board and the Chaosnet interface (device contract 7, 9) | `unibus_addresses` `iob` |
| 766000-766036 | the diagnostic interface (8.8) | `unibus_addresses` `diagnostic_interface` |
| 766040-766136 | the bus interface (device contract 3), whose debugger link at 766100-766116 stops | `unibus_addresses` `bus_interface` |
| 766140-766176 | the Unibus map registers: stop (8.12) | `unibus_addresses` `unibus_map_registers`; engine 3.3 |
| 772520-772532 | a tape controller usim models and T0 does not: stop (8.12) | `unibus_addresses` `tape_controller` [D] |
| any other | unclaimed: a read gives 0, a write is dropped, and each sets Unibus NXM, bit 3 of the error status | `bus_access` `unclaimed_unibus` [D] |

Inside a device's range the device contract says what each address
does, the addresses the device leaves undecoded included. The error
status is the bus interface's register (`bus_interface_registers`
`error_status` [D]; device contract 3): the bus access sets its bits and
the guest reads and clears it there. Since every Unibus-map access
stops, the memo's path from a Unibus-map write to MD (`unibus_map`
`md_path`) is never taken.

### 8.8 The diagnostic interface

The diagnostic interface is part of the processor and no device holds
it. T0 answers four accesses as usim does and stops on the rest
(`spy_registers`; engine 3.3):

| Unibus address | Access | Result | Fact |
|---|---|---|---|
| 766012 | write | the mode register takes the word (12.1) | `spy_registers` `Mode register` [D] |
| 766020 | read | 174377 | `spy_registers` `Flag Register 1` [D] |
| 766022 | read | bit 3 is the complement of the page-fault flag (8.5) and every other bit is 0 | `spy_registers` `Flag Register 2` [D] |
| 766006 | write of the 16-bit value 1 | accepted; nothing changes | `spy_registers` `Clock control` [D] |
| 766006 | write of any other value | stop (8.12) | `spy_registers` `Clock control` [D] |
| any other address from 766000 to 766036, either direction | | stop (8.12) | `unibus_addresses` `diagnostic_interface` [D]; `spy_registers` `OPC control` [D] |

A read of 766012 is the diagnostic PC register, not the mode register,
and stops like the others.

The value of 766022 is computed from the flag when the register is
read. The register is reached only by a granted cycle, which cleared the
flag in step 3 of 8.3 before the access, so it reads 10. The bus access
entered with the flag set, which no cycle does, returns 0.

### 8.9 The map write

Destinations 19 and 27 write the map in their own step, after the load
of 8.1 (`map` `map_write_fields`, `write_timing` [D]). MD gives the
address and VMA the controls and the data:

1. If VMA bit 26 is 1: `level_1[MD[23-13]] = VMA[31-27]`.
2. If VMA bit 25 is 1: `level_2[level_1[MD[23-13]] * 32 + MD[12-8]] =
   VMA[23-0]`.

Rule 1 comes first, so with both bits set the level-2 write is indexed
by the level-1 entry just written (`map` `write_both_levels` [D]). VMA
bit 24 is not used. With neither bit set nothing is written. A map
write starts no cycle and leaves the page-fault flag and the read in
flight alone. The next step's use of the map sees the new entries.

### 8.10 Source 9

Source 9 reads the map for the address in MD. With `(l1, l2) = map(MD)`
(`map` `map_data_source`):

| Bits | Value | Fact |
|---|---|---|
| 31 | NOT `l2` bit 22: a write to this page would be refused for want of write permission | `map` `map_data_fault_bits` [D] |
| 30 | NOT `l2` bit 23: any cycle to this page would be refused | `map` `map_data_fault_bits` [D] |
| 29 | 1 | `map` `map_data_bit_29` [D] |
| 28-24 | `l1` | |
| 23-0 | `l2` | |

Bits 31 and 30 are computed from the entry MD addresses and have nothing
to do with the page-fault flag or the last cycle; the memo's version,
which reports the last cycle, is the discrepancy.

### 8.11 The map mark

The memo applies a map write one cycle late and forbids the next
instruction to use the map; T0 writes at once (8.9). The map mark of
2.4 counts the steps that could tell the two apart (`map` `write_timing`
[D]; engine 4.5, H18). A step that executes destination 19 or 27 with
VMA bit 26 or bit 25 set leaves the mark set; every other step, an
inhibited one included, leaves it clear. A step that finds the mark set
and uses the map adds one to the H18 count, once however many uses it
makes. The uses are the reads of the map through MD in the step's own
cycle: source 9 and a map dispatch with `dispatch_map` not 0. A started
cycle (8.3) and a map write are not uses: on the CADR each reaches the
map in the cycle after its step, when the previous step's write has
landed, so it sees the new entry as T0's does (memo "Accessing Memory";
for a level-2 write's level-1 index an inference from the memo, which
the PROM assumes; `profiles/100/evidence/H18.md`). Like the other marks it is in the
measurement structure and no rule of the machine reads it.

### 8.12 Stops that depend on an address

The stops of 8.7 and 8.8, and the stops a device makes for an address or
a value it does not model (device contract 1), depend on what the step
computes, so the check of 2.3 cannot make them before the step has any
effect. Each is decided before the access changes anything, and a cycle
that reaches one behaves as follows.

1. The access does nothing: no register or device is read or written, a
   read puts no word in flight and leaves the one already in flight, and
   no error bit or interrupt is raised. Steps 1 to 3 of 8.3 have been
   done, so the page-fault flag is 0.
2. The step goes on to its end as if the cycle had completed: the rest
   of 2.2 and of the stream advance (10.2), and steps 8 to 11 of 2.1.
3. The step then ends with the stop `UNIMPLEMENTED`. The report names
   `this`, the 48-bit word, the physical address, whether the access was
   a read or a write, and a detail where the device contract names one
   (the disk controller's command word). If the step also halts (2.1 step
   12), the halt flag is set and the stop reported is `UNIMPLEMENTED`.

Nothing is substituted for the access, and the stop is terminal, as
every `UNIMPLEMENTED` stop is (2.3): the machine never runs on past a
dropped access and is not saved. It is left between two steps, so a
boot signal after the stop starts from a whole machine (12.3). Decision
4 of section 15 is this rule.

A `FAULT` (an absent frame, a host failure inside a device) ends the
step at once; the machine is then not known to be whole and is not run
or saved again (engine section 10). No rule says what such a step
leaves. What it had changed stays changed, and what it had taken from
the pending group is not put back: a control-store write taken in step
4 of 2.1 is neither stored nor pending. Neither the guest nor an image
sees the difference, since the machine accepts no step, save or boot
signal; the host powers on or loads an image.

## 9. PDL buffer addressing

The PDL buffer is 1,024 words of 32 bits with two 10-bit registers, the
pointer and the index (`pdl_buffer` `geometry`; `sizes` `pdl_buffer`).
The microcode keeps the top of the Lisp stack in it; to the processor it
is a memory addressed in two ways. The operations are those of 4.1 and
4.2:

| Addressed by | Read | Written | Register read | Register loaded |
|---|---|---|---|---|
| the pointer | source 21; source 20, which then decrements the pointer | destination 8; destination 9, which first increments the pointer | source 2 | destination 12, from O[9-0] |
| the index | source 5 | destination 10 | source 3 | destination 11, from O[9-0] |

1. The pointer addresses the top valid word: a pop reads and then
   decrements, a push increments and then writes (`pdl_buffer`
   `push_pop`).
2. The pointer counts modulo 1,024 in both directions: a push at 1023
   writes location 0 and a pop at 0 leaves the pointer at 1023. Overflow
   and underflow are not detected, and nothing links the buffer to main
   memory: the microcode moves words between them (`pdl_buffer`
   `no_bounds`).
3. The index never counts; only destination 11 changes it.
4. A word that pops through source 20 and pushes through destination 9
   is stop form S5 (`pdl_buffer` `push_and_pop` [D]). Source 4 is stop
   form S2 (`m_sources` `illegal_4` [D]).
5. Sources are read before destinations are written (2.2), so a word
   that pops through source 20 and writes through destination 8 writes
   the location below the one it read, and a word that loads the pointer
   or the index through destination 12 or 11 reads through the old
   value.
6. A write takes effect in its own step and the next step's read
   returns the new word (`sequencing` `pass_around` [D]); the PDL mark
   of 2.4 counts the reads for which the CADR would return the old one.

## 10. Instruction stream and interrupts

### 10.1 LC and need-fetch

LC is 26 bits and holds the byte address of the next unit of
macrocode: a 16-bit halfword, or a byte when interrupt-control bit 29
is set (`instruction_stream` `lc`, `byte_mode` [D]). A memory word holds
two halfwords, the first in bits 15-0, and LC divided by 4 is the
word's address. Need-fetch is one flag: the next advance must read a new
word (`instruction_stream` `need_fetch` [D]).

Destination 1 loads LC and sets need-fetch, and source 11 reads both
with interrupt control (4.1, 4.2). `misc` 3 makes the rotator select
the unit LC names (6.1). Nothing else but the advance touches them.

### 10.2 The advance

A step advances the stream at most once, at its end: after its
instruction has executed (2.1 step 7) or been inhibited (step 6)
(`instruction_stream` `advance`, `advance_timing`;
evidence/H17.md). It does when either holds, and makes one advance when
both do:

* **A due advance.** The previous step returned through an SPC word
  whose bit 14 is set (7.2 rule 3), which made the advance due
  (the pending group, section 1). The step's instruction, executed or
  not, reads LC and VMA as the return left them. MD is as 8.4 gives it:
  a read in flight whose word is due at this step's start is delivered
  first (2.1 step 5), so a read started in the step before the return
  is seen here.
* **A DISPATCH** that executes (2.1 step 7), whose `misc` is not 2,
  with `dispatch_advance_stream` set (7.4 rule 6). An inhibited
  DISPATCH and a dispatch-memory write (7.7) make no advance of their
  own (`dispatch` `advance`, `write` [D]).

The advance reads LC, need-fetch and interrupt-control bit 29 as they
were when the step began. Of the step's own effects it overrides only
a VMA write, below. A step with a due advance that writes LC, or that
starts a memory cycle while need-fetch is set, stops before it has any
effect (2.1 step 2): the memo forbids both in that step (`cadr.text`
lines 1133-1136), and evidence/H17.md gives what the hardware would do.
The advance does the following in order.

1. `old` = LC.
2. LC = (LC + 2) mod 2^26, or (LC + 1) mod 2^26 when interrupt-control
   bit 29 is set (`instruction_stream` `lc_wrap`). Nothing but LC
   changes: interrupt control is not touched by a wrap.
3. If need-fetch is set: clear it, set VMA = `old` divided by 4 (a
   24-bit value; VMA bits 31-24 become 0), replacing a VMA the step
   wrote, and start a read (8.3). The advance fetches. The read is a
   cycle like any other: it writes the page-fault flag and puts its word in flight, due in MD at
   the second step after this one.
4. Otherwise the advance does not fetch: VMA, MD, the page-fault flag
   and the read in flight are as the step left them.
5. Need-fetch becomes 1 if the new LC points at the first unit of a
   word, and 0 otherwise: in halfwords when LC bit 1 is 0, in bytes when
   LC bits 1 and 0 are both 0, the unit being the one interrupt-control
   bit 29 gave as the step began (`instruction_stream` `need_fetch`,
   `byte_mode` [D]).

Step 5 follows step 3, so an advance that fetches can leave need-fetch
set again: after LC is loaded with the address of a word's second
halfword, two advances in a row fetch.

Bit 1 of a main-loop return's target (7.2 rule 3) is decided in the
return's own step from need-fetch as that step began, or as its LC
write set it. An advance the returning step makes itself, due or a
DISPATCH's, is made at the step's end and is not seen: on the CADR the
bit comes from a gate on need-fetch, which LC, a flag set by an LC
write and the step's own LC write give, and LC changes only at the
step's end (evidence/H17.md, The return target and the step's own
advance). Bit 1 skips the two microinstructions that test for a fault
and take the fetched word.

When the returning step makes no advance of its own, bit 1 is set
exactly when the advance it makes due will not fetch: the next step
cannot change need-fetch before that advance without stopping (it
would have to write LC). A returning step that also advances decides
bit 1 before that advance, so bit 1 and the fetch of the advance it
makes due can disagree; T0 makes each as given, and nothing stops.
This happens in two ways:

* A DISPATCH with `dispatch_advance_stream` whose RETURN pops a bit-14
  word. In halfword mode with LC = 6 and need-fetch clear it sets bit 1
  of the target; its own advance leaves LC = 8 and need-fetch set; the
  due advance at the end of the next step fetches with VMA = 2 and
  leaves LC = 10.
* A return through a bit-14 word in step n + 1 after one in step n.
  Its bit 1 comes from need-fetch before step n's advance, which is
  made at the end of step n + 1; its own advance is due at the end of
  step n + 2.

A due advance and a DISPATCH's own advance in one step are one advance.

At a boundary (engine 7.1) no advance is due, so LC is the address of
the unit after the macroinstruction being dispatched, and the boundary
record takes `pc` as LC minus 2. A due step is the one after a bit-14
return: the returning word's successor in the control store, or the
target of a transfer whose delayed word returns. In microcode 323 the
return targets are `QMLP`, `DMLP`, `SINGLE-STEP` and `STEP-BREAK`, or
those plus 2 when bit 1 is forced, and the boundary DISPATCHes through
`OPDTB` (`QMLP` + 2, `DMLP-1` and the one in `SINGLE-STEP`) follow words
that do not return; `QMLP` + 2 is named only by the forced return, and
the one jump to `DMLP-1` has no `XCT-NEXT`. So a boundary DISPATCH is
the return's target or comes after it, at least two steps after the
return, and the advance has been made by then. The exception would be
two bit-14 returns in consecutive steps, which needs two bit-14 words on
the SPC stack: the microcode pushes one only where the last has been
popped (evidence/H17.md, The boundary; a reading of the source, which no
run has checked).

In usim LC shares a variable with a copy of interrupt-control bits
29-26, and the advance wraps its sum modulo 2^26, leaving that copy
alone, as T0 does. Only macrocode running off the last word of the
24-bit address space reaches the wrap (`instruction_stream` `lc_wrap`;
decision 7 of section 15).

### 10.3 Interrupt control

Interrupt control is four stored bits, written by destination 2 from
O[29-26] and read back in bits 29-26 of source 11 (`interrupt_control`
`register`):

| Bit | Name | Effect |
|---|---|---|
| 29 | byte mode | the stream's unit is a byte (10.1, 10.2, 6.1), from the write on |
| 28 | bus reset | a write with this bit 1 resets the busses (10.5); the bit is stored like the others and has no other effect |
| 27 | interrupt enable | lets the interrupt request reach JUMP conditions 5 and 6 |
| 26 | sequence break | read by JUMP condition 6 |

The processor only stores and tests the sequence-break bit. When a
sequence break is wanted, deferred or taken is the microcode's
business, kept in A memory (`interrupt_control`
`sequence_break_protocol`).

### 10.4 The interrupt request

The interrupt request is one derived bit: the OR of bits 14 (Xbus) and
15 (Unibus) of the bus interface's interrupt status (`interrupt_control`
`request` [D]; `devices.dl` `interrupts` `processor_request`). It is
not stored in the processor: a JUMP reads the interrupt status as it is
when its condition is evaluated.

| JUMP condition | True when | Fact |
|---|---|---|
| 4 | the page-fault flag is set | `jump_conditions` `JUMP-ON-PAGE-FAULT` |
| 5 | condition 4, or the request is 1 while interrupt-control bit 27 is 1 | `jump_conditions` `JUMP-ON-PAGE-FAULT-OR-INTERRUPT-PENDING` [D] |
| 6 | condition 5, or interrupt-control bit 26 is 1, whatever bit 27 is | `jump_conditions` `JUMP-ON-PAGE-FAULT-OR-INTERRUPT-PENDING-OR-SEQUENCE-BREAK` [D] |

That is the whole of the processor's part. An interrupt forces no
transfer, saves nothing and fetches no vector: the microcode tests the
conditions where it chooses, reads the interrupt status at Unibus 766040
and services the device, so interrupts are taken exactly where the
microcode takes them (engine 3.5).

The two status bits are the devices' to set and clear (device contract
4):

* Bit 15, with the vector in bits 9-2, is set when a Unibus device
  raises an interrupt while interrupt-status bit 10 is set
  (`devices.dl` `interrupts` `unibus_acceptance` [D]).
* Bit 14 is the Xbus interrupt-request line, not stored: it reads 1
  while the disk controller's stored command has bit 11 set outside
  its reset condition or TV mode bits 3 and 4 are both set (device
  contract 4; `devices.dl` `interrupts` `xbus_line` [D]).

A device changes them inside the step whose cycle writes one of its
registers, or when the run loop delivers time or input, at the points
engine section 9 gives.

### 10.5 Bus reset

Every execution of destination 2 with O bit 28 set resets the busses,
in that step, after the four bits are stored (`interrupt_control`
`bus_reset` [D]; `devices.dl` `bus_reset` `trigger`). A write with bit
28 clear resets nothing, whatever the bit held before; the memo's reset
on the change from 1 to 0 is the discrepancy.

A bus reset calls each device's reset entry, with the effect the device
contract gives (device contract 5; `devices.dl` `bus_reset`): the bus
interface's error status is cleared and its interrupt status kept [D],
and the disk controller, the I/O board, the TV and the Chaosnet
interface keep their state [D]. It does not reach the processor: not the
mode register, the page-fault flag, the halt flag, the map, any internal
memory or main memory.

## 11. Fetch source and generation

### 11.1 What it is

The word a step executes comes from the fetch source: the control
store, the PROM and the mode register, whose PROM-disable bit chooses
between the two for every address (engine 3.6). It is a member of the
machine structure that one module owns: no other code reads or writes
its storage, so every change to what an address fetches goes through
the functions of this section.

| Held | Size | Machine state | Fact |
|---|---|---|---|
| Control store | 16,384 words of 48 bits | yes | `sizes` `control_store` |
| PROM | 512 words of 48 bits; a word the image does not supply is 0 | yes; not in a state image, which names it by digest | `reset_and_boot` `prom_geometry` (`words`, `word_bits`) [D] |
| Mode register | 8 bits | yes | `spy_registers` `Mode register` [D] |
| `due`: a PROM-disable change is due | 1 bit, `bits` bit 6 of the state image | yes | `reset_and_boot` `prom_exit` [D] |
| Generation | 64 bits | no | engine 3.6 |
| Digest of the control store, and the generation it was computed at | | no | engine 3.6 |

There is no second copy of PROM-disable: the value a fetch uses is
derived from the mode register and `due` (11.3), as
`docs/state-contract.md` 1.3 records them.

Dispatch memory is not part of the fetch source. It is a member of the
machine structure like A memory, written only by the dispatch write of
7.7 and read by every DISPATCH of every tier at run time. No fetched
word depends on it and nothing is derived from it, so a write to it
changes no generation.

### 11.2 Fetch

`fetch(a)`, for a 14-bit address `a`:

```
disabled = mode bit 5, complemented while due is set
fetch(a) = control_store[a]            if disabled
         = prom[a]                     if not disabled and a < 512
         = 0                           if not disabled and a >= 512
```

While the PROM is enabled every address fetches from it, the addresses
above its 512 words reading 0 (`reset_and_boot` `prom_geometry` [D]; the
memo has the PROM replace locations 0-1023 only). A fetch changes
nothing.

### 11.3 PROM-disable: one rule

**Whenever mode bit 5 is given a new value, the next step's fetch still
uses the value it would have used, and every fetch after it uses the new
bit** (`reset_and_boot` `prom_exit` [D]). This is usim fetching each
word one step ahead, from the source selected when that step starts. The
rule covers a write of the mode register (12.1) and reset (12.2) alike,
and there is no other way to change the bit.

In state, `due` is 1 exactly when the next fetch uses the complement of
mode bit 5. Between steps the pair is kept so by two rules:

1. **Step 9 of 2.1.** At the end of every step, `due` becomes 1 if mode
   bit 5 differs from what it was when the step began, and 0 otherwise.
   That one assignment completes a change made in the step before and
   makes due a change made in this step. A step makes at most one bus
   write, so "differs" is "this step's mode-register write changed bit
   5"; the step carries that fact from the write to step 9 in a local,
   and the write itself does not touch `due`.
2. **Reset**, which happens between steps: `due` becomes the value the
   next fetch would have used, and then the mode register becomes 0
   (12.2).

A PROM-disable write in step w is therefore seen first by the fetch of
step w + 2. At the PROM's exit the PROM writes 44 to the mode register
in the delay slot of a jump to location 6: the next step executes PROM
location 6, and every step after it fetches from the control store.

Every combination of mode bit 5 and `due` is a valid state, and a state
image taken between any two steps carries both.

### 11.4 The store of a control-store word

The control-store write of 7.6 reaches the store through one function,
called by step 8 of 2.1 with the address and word the step before left
pending: `control_store[address] = word`. The address is 14 bits and the
word 48, so the store cannot leave the array. The address and word in
flight are fields of the pending group (section 1), not of the fetch
source, since no fetch depends on them until they are stored.

### 11.5 The generation

The generation is a 64-bit count that never decreases. **Every function
of the module that changes what some address fetches increments it**,
and anything derived from fetched words (a digest, an installed compiled
module) records the generation it was derived at and
is used only while the two are equal (engine 3.6). The functions are:

| Function | When | Increments |
|---|---|---|
| The store of 11.4 | step 8 of 2.1 | always |
| The end-of-step rule of 11.3 | step 9 of 2.1 | when `due` was set as the step began: the next fetch uses another source than this step's did |
| Installing the PROM image | power-on (12.5) | always |
| Loading a state image | `lm_load_state` | always |

What does not increment it: a mode-register write (nothing a fetch uses
changes until step 9), reset (the next fetch uses what it would have
used, 11.3), a dispatch-memory write (11.1) and a fetch.

Both increments inside a step come in steps 8 and 9, after the step's
word has been fetched and executed. The generation therefore changes
between steps and never between a step's fetch and its execution, and a
lookup made before a step describes the source that step's word comes
from. The generation is not machine state and is not in an image.

The digest of the control store, the lookup of a microload's facts by
that digest and its cost are engine 3.6's; this contract adds nothing
to them.

## 12. Mode register, reset and the boot signal

### 12.1 The mode register

The mode register is 8 bits, held by the fetch source (11.1). A write of
Unibus 766012 stores bits 7-0 of the 16-bit word written and discards
bits 15-8 (`spy_registers` `Mode register` [D]). It cannot be read: a
read of 766012 stops (8.8).

| Bits | Name in the memo | Effect in T0 |
|---|---|---|
| 7 | boot | stored; none. The memo's boot is the discrepancy [D] |
| 6 | reset | stored; none. The memo's reset is the discrepancy [D] |
| 5 | PROM-disable | selects the fetch source by the rule of 11.3 |
| 4 | parity-trap enable | stored; none: memory parity is not modelled (`memory_interface` `parity_trap`) |
| 3 | statistics-halt enable | stored; none: the statistics counter is not modelled |
| 2 | error stop | stored; none: no hardware error occurs |
| 1-0 | speed | stored; none: the model has no cycle time |

The values known to be written are 4 and 44 by the PROM and 46 by the
microcode's warm-boot path (`reset_and_boot` `prom_exit`;
`profiles/100/evidence/H20.md`). Only reset and a write change the
register; a bus reset does not (10.5).

### 12.2 Reset

Reset is an operation between steps. It is usim's (`reset_and_boot`
`reset` [D]):

1. the halt flag becomes 0;
2. the page-fault flag becomes 1, so JUMP condition 4 is true until the
   first cycle starts (`reset_and_boot` `reset_fault_flag` [D]);
3. `due` becomes the value the next fetch would have used, and the mode
   register becomes 0 (11.3 rule 2): the PROM is enabled for every fetch
   after the next.

It changes nothing else: no memory, no other register, no device, no
count, and no field of the pending group but the stream advance due,
which it clears (lcc 74S175 3E12 is cleared by `-RESET`;
evidence/H17.md), so `unpc`, `inhibit`, `oa`, a read in flight and a
pending control-store write are as they were. The
memo's reset also clears the pipeline flags, which is the discrepancy.

Nothing but the boot signal performs a reset: mode bit 6 is inert
(12.1).

### 12.3 The boot signal

The boot signal is reset followed by a trap to location 0. It is raised
between steps, by power-on (12.5) and by the host's `lm_boot_signal`
(engine 5.2). In order:

1. Reset (12.2).
2. `unpc` = 0 and `inhibit` = 1 (`reset_and_boot` `boot_trap` [D]).
3. `oa` = 0 (`reset_and_boot` `boot_oa` [D]).

Step 2 is the state a taken transfer to location 0 with its N bit set
would leave, so the steps that follow need no rule of their own:

* The first step after the signal fetches at `upc`, the address the
  machine was about to execute, from the source chosen before the signal
  (11.3), and is inhibited: it has no effect, it is counted, and it
  delivers a read that is due and stores a pending control-store write
  as any step does.
* The second step executes location 0. Its fetch uses mode bit 5, which
  reset cleared, so the word is PROM word 0, and because the signal
  cleared `oa` it executes as the PROM holds it.

Nothing is pushed on the SPC stack, and the SPC pointer, every memory,
every register not named above, the counts and the devices are as they
were: the signal clears no main memory and no disk state, and the PROM
and the microcode do the rest (`reset_and_boot` `boot_sequence`,
`prom_duties`).

Step 3 discards a pending OA value, so the word at location 0 executes
as the PROM holds it; the memo's reset clears such flags, and usim's
boot clears it too. The boot signal is the host's recovery from a
machine stuck in a loop and must not depend on the step it falls on
(`reset_and_boot` `boot_oa` [D]; decision 6 of section 15).

`lm_boot_signal` takes a kind, cold or warm, and refuses any other
value. With the trap, before any step runs, it presents a keyboard word
to the I/O board: 077600046 for cold and 077600062 for warm, with the
keyboard-ready bit set and the keyboard interrupt raised as the device
contract gives (device contract 7.2; `profiles/100/evidence/H20.md`).
The PROM takes no notice of it; the microcode's boot path reads the
word: a code of 46 in its low six bits, or a keyboard that is not ready,
is a cold boot, and any other code is a warm boot. Power-on presents no word, so its boot is
cold. `lm_boot_signal` is refused on a machine stopped `FAULT` and
accepted after any other stop (engine 10).

The memo's other sources of the signal are not modelled: mode bit 7 is
inert (12.1), and a boot by Chaosnet packets or a panel button does not
exist (`reset_and_boot` `boot_sources`).

### 12.4 The halt

The halt flag is set in one way: step 12 of 2.1, after a step that
executed a JUMP with `misc` 1 (`misc_functions` `HALT-CONS`). The memo's
error halts (a parity error with error stop set, a statistics-counter
overflow) cannot occur, since neither is modelled (12.1).

While the flag is set `lm_run` executes no step and stops `HALT`
(engine 10; `docs/state-contract.md` 1.2). Only reset clears it, so only
a boot signal runs a halted machine again. The flag is machine state and
is in a state image; the report of a stop is not.

`UNIMPLEMENTED` and `FAULT` are stops of the run and do not set the
flag.

### 12.5 Power-on

`lm_power_on` builds the machine in this order (engine 5.1;
`reset_and_boot` `boot_sequence`):

1. Every element of section 1's machine state is 0: every memory,
   register, flag, pending field and count, except `next_tick`, which is
   16,667 (`docs/state-contract.md` 1.4). The map is therefore all 0 and
   every page refuses every cycle. The fetch source's generation is not
   machine state and is not reset.
2. Each device has its power-on state (device contract; the bus
   interface's two registers are 0). The bus reset the memo makes at
   power-on changes nothing in that state (10.5).
3. The PROM image, already checked against the profile's size and
   SHA-256 (engine 8.3), is installed in the fetch source, which
   increments the generation (11.5).
4. The boot signal is raised (12.3), with no keyboard word.

The state `lm_power_on` returns is then: `upc` 0, `unpc` 0, `inhibit`
1, the page-fault flag 1, the halt flag 0, the mode register 0, `due`
0, and everything else as steps 1 and 2 left it. Step 0 is inhibited and executes no word, leaving `upc` 0 and `unpc` 1; step 1 executes
PROM word 0. This is the reference's record of the first two steps
(`docs/micro-record.md` 3).

## 13. Defaults in force

Each row is a `cadr.dl` entry, or a `devices.dl` entry where the
row says so, whose status is `unverified` or `oracle-only` and on which
a rule of sections 1 to 12 rests. The rule is
the entry's `default`. The entry's `default_basis` gives the basis and
its `confirm` the experiment that closes it, by the letters of engine
4.5's register; this table does not repeat them. If an experiment
cannot answer, the default stays: lockstep against usim holds either
way, except for a `deviation` entry until the fork adopts it (its
`TODO.md` item), and `docs/compatibility.md` lists a fact whose only source is usim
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
| `jump_conditions` `JUMP-ON-PAGE-FAULT-OR-INTERRUPT-PENDING`, `JUMP-ON-PAGE-FAULT-OR-INTERRUPT-PENDING-OR-SEQUENCE-BREAK`; `interrupt_control` `request` | 7.3, 10.4 |
| `jump_conditions` `lc_rotate_jump` | 3.2, 7.3 |
| `transfer_types` `WRITE-I-MEM` | 2.3 S6, 7.6 |
| `dispatch` `map_select` | 7.4 |
| `dispatch` `write` | 7.7 |
| `dispatch` `push_own_address` | 7.4 |
| `dispatch` `popj` | 7.4, 7.5 |
| `sequencing` `popj_bit` | 7.3, 7.5 |
| `sequencing` `popj_forbidden` | 2.3 S7 |
| `sequencing` `oa_modification` | 2.1, 7.8 |
| `sequencing` `pass_around` | 2.4, 4.2, 9 |
| `sequencing` `destination_order` | 4.2 |
| `sequencing` `return_address_wrap` | 7.2 |
| `sequencing` `own_address_wrap` | 7.4 |
| `pdl_buffer` `push_and_pop` | 2.3 S5, 9 |
| `opc` `registers` | 1, 2.1, 4.1 |
| `instruction_stream` `need_fetch` | 4.1, 4.2, 10.1, 10.2 |
| `instruction_stream` `lc_rotate_halfword` | 6.1 |
| `instruction_stream` `byte_mode` | 4.1, 4.2, 6.1, 10.1, 10.2 |
| `dispatch` `advance` | 2.1, 7.4, 10.2 |
| `interrupt_control` `bus_reset` | 4.2, 10.5 |
| `memory_interface` `cycle_timing` | 8, 8.4 |
| `memory_interface` `refused_cycle` | 8.3, 8.4 |
| `map` `permission_polarity` | 8.2, 8.3 |
| `map` `map_data_fault_bits`, `map_data_bit_29` | 8.10 |
| `map` `write_both_levels`, `write_timing` | 8.9, 8.11 |
| `bus_address_space` `xbus_memory_top` | 8.6 |
| `bus_access` `tv_page_rule` | 8.6 |
| `bus_access` `nonexistent_memory`, `unclaimed_unibus` | 8.7 |
| `xbus_io_devices` `tv_memory`, `tv_control`, `color_tv_memory`, `color_tv_control`, `prom_parity_fix_word` | 8.7 |
| `unibus_addresses` `tape_controller` | 8.7 |
| `unibus_addresses` `diagnostic_interface` | 8.8 |
| `bus_interface_registers` `error_status` | 8.7 |
| `spy_registers` `Mode register` | 8.8, 11.1, 12.1 |
| `spy_registers` `Flag Register 1`, `Flag Register 2`, `Clock control`, `OPC control` | 8.8 |
| `devices.dl` `interrupts` `unibus_acceptance`, `xbus_line` | 10.4 |
| `devices.dl` `bus_reset` `bus_interface`, `disk_controller`, `iob`, `tv`, `chaosnet` | 10.5 |
| `reset_and_boot` `prom_geometry` | 1, 11.1, 11.2 |
| `reset_and_boot` `prom_exit` | 11.3 |
| `reset_and_boot` `reset` | 12.2 |
| `reset_and_boot` `reset_fault_flag` | 8.5, 12.2 |
| `reset_and_boot` `boot_trap`, `boot_oa` | 12.3 |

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
| 4.2 | Each destination code; an M-memory write appears in A memory, an A-memory write below 32 does not appear in M memory; a word with destination field 0 changes M and A location 0 | The A copy omitted; an A write copied to M; a word with `dest_unused_24` set and `dest_a_select` 0 executed instead of stopped (S3) |
| 2.3, 4.2, 7.8 | Microcode 323 at 22404-22405 with M-Q 0, as TV-DRAW-CHAR runs it for a font of raster width 32: the ALU word at 22404 writes M-Q minus A location 576 (the constant 40), 37777777740 (octal; -40), to OA-REG-LOW, then the BYTE word 600111001110000 (octal; LDB of M location 22 into M location 22, length 1, rotation 0) executes as 600111377777740: a DPB of length 32 and rotation 0 into A location 1777. With M location 22 holding X and A location 1777 not X: no stop, A location 1777 holds X, M and A location 22 hold X, no functional destination is written, and `oa` is 0 after the step. Repeated with `dest_a_address` 1 and bits 25 and 24 set: A location 1 changes and M location 1 does not | A stop S3; A location 3777 or 777 written; M location 22 written; `oa` left set |
| 5.2, 5.5 | H2 vectors: the right shift of an overflowing ADD and of each logical function | S taken as bit 31 of R; S taken as the carry out of bit 31 |
| 5.3 | H3 vectors over the 32 conditional codes, both signs of A and both values of Q bit 0 | Q bit 0 read after the Q shift; the two rows for negative A exchanged |
| 5.4, 5.5 | A divide step with bits 31 and 30 of Q differing; LOAD-Q with a shifting output bus | The left shift taking the new Q; LOAD-Q taking O |
| 6.2, 6.4 | H4 vectors over all 32 by 32 rotation and length pairs in each mode | The left index not reduced modulo 32, so an overflowing byte wraps; mode 0 merging |
| 6.1 | `misc` 3 with LC bit 1 at 0 and at 1, in BYTE and in DISPATCH | The XOR taken with LC bit 1 itself; the rule applied to a JUMP |
| 7.3 | The signed conditions over boundary operands; a writing JUMP whose condition field is 0 | An unsigned compare; S6 applied to the writing JUMP |
| 4.2, 8.6 | Destination 18 with VMA mapped to an A-memory page at word n, `dest_m_address` n and MD different from O: A location n holds O afterwards. Destination 17 the same way: the word delivered to MD is the one location n held before | M and A memory written before the functional destination |
| 7.4 | A map dispatch with length 1, M bit 0 set and each `dispatch_map` value; bit 25 with each transfer type (the sequences of 7.9) | The map bit replacing bit 0; the constant loaded before M is read; `b` set without N |
| 7.2, 7.4 | A JUMP CALL with N executed at 16382: the pushed word is all ones in 19 bits, and the return through it advances the stream. A DISPATCH with `b` 1 while `unpc` is 0: a CALL pushes 2^19 - 2, and a FALL-THROUGH makes the next fetch address 16383 | The return address reduced modulo 16384; the FALL-THROUGH's `unpc` not reduced |
| 7.8 | A word modified through its high half that itself writes OA-REG-LOW: the next word is modified in its low half only | `oa` cleared after the word executes, so the write is lost; `oa` not cleared, so the high half is applied again |
| 7.6, 7.7 | The sequences of 7.9; a dispatch write with a nonzero length and bit 24 set | The M byte ORed into the write address; the stream advanced; the control-store word stored in the JUMP's own step |
| 8.3, 8.5 | A read and a write of a page mapped with each of the four values of bits 23 and 22: the flag, the word delivered, and memory unchanged by a refused write; then a granted cycle clears the flag | A write granted on bit 22 alone; a granted cycle leaving the flag set; a refused write reaching the store |
| 8.4 | H6a: MD read in the step after a read starts and in the step after that; an MD load in the step between; the step between inhibited; a second read started in the step between; a refused read with a known word in MD | The word delivered one step after the start; an inhibited step not counted; the second read's count not restarted; a refused read leaving MD |
| 8.6 | A mapped write and read of pages 35774 and 35777 at offset 0 and 255, with M and A location 3 differing; a page mapped to 36000 at a virtual address with bits 14-8 not 0 | The alias writing M memory; the alias index taken from the physical address; the TV address formed from VMA bits 7-0 |
| 8.7 | A read and a write one word past the configured memory: all ones, no error bit, the store unchanged (under ASan); 17377400 and an unclaimed Unibus address: 0 and error-status bit 0 or bit 3 alone; a Unibus read with a register holding 177777 gives bits 31-16 zero | The store indexed without the check; an error bit set for memory; Xbus parity error set with Xbus NXM |
| 8.8 | Reads of 766020 and 766022 (174377 and 10); a write of 1 and of 3 to 766006; a read of 766012 and of 766010 | Flag register 2 formed from the flag before the read's cycle; clock control accepting 3; the PC register returning a value |
| 8.9, 8.10 | A map write with each pair of VMA bits 26 and 25, the level-1 entry changing in the both-set case; source 9 for entries with each permission, read after a refused cycle to another page | Level 2 indexed by the old level-1 entry; the address taken from VMA; source 9's bits 31 and 30 taken from the last cycle; bit 29 zero |
| 8.11 | A map write followed by source 9, by a map dispatch, and source 9 with one step between: the H18 count is 1, 1, then 0; a level-1 map write followed by a level-2 map write, and a level-2 map write followed by a started read: the count is 0 | The mark kept for two steps; a map write with neither enable bit setting the mark; a map write or a started cycle counted as a use |
| 8.12 | A write to Unibus 772520 by a word that also pops the PDL buffer and returns: the stop names the address and direction, and the state equals that of the same step with the destination's cycle removed, flag 0; a second `lm_run` returns the stop again and `lm_save_state` refuses, until a boot signal | A word put in flight by a stopped read; the step ended at the cycle, so the pending control-store write is lost; a second `lm_run` that executes the next step |
| 9 | A push at pointer 1023 and a pop at pointer 0; source 20 with destination 8 in one word; destination 12 in a word that reads source 21 | The pointer not reduced modulo 1,024; the destination written through the pointer before the pop |
| 10.2 | H7 and H17: LC loaded with the address of each halfword of a word and advanced four times, recording which advances fetch, VMA, and bit 1 of the return target; the same in byte mode; an advance from 377777776; a return through a bit-14 word with and without `XCT-NEXT` whose next step reads LC, VMA and MD and writes VMA, with need-fetch set and clear; a due advance in a DISPATCH with `dispatch_advance_stream`; a DISPATCH with `dispatch_advance_stream` in halfword mode with LC = 6 and need-fetch clear whose RETURN pops a bit-14 word: bit 1 set, LC = 8 after its step, a fetch with VMA = 2 and LC = 10 after the next; two consecutive bit-14 returns; a dispatch-memory write with bit 24 with and without a due advance (one advance, none); a due step in halfword mode with LC = 2 that writes interrupt control with bit 29 set: LC = 4 and need-fetch set; a read started in the step before the return, seen in MD by the due step; a word that starts a read and returns through a bit-14 word with need-fetch set: the fetch's VMA, flag and word replace the read's; the two stops | Need-fetch computed from the old LC; VMA formed from the new LC; the carry out of LC reaching interrupt control or need-fetch; the advance made in the return's own step or skipped in an inhibited step; a VMA write kept over the fetch address; bit 1 decided after the step's own advance; two advances made in one step; the write form advancing or dropping a due advance; the advance using the byte mode the step wrote (LC = 3, need-fetch clear); MD frozen at the return's value |
| 10.4 | H8: the request raised by a device with interrupt-control bit 27 clear and set, and bit 26 set with bit 27 clear, tested by conditions 4, 5 and 6 | The request seen without the enable; the sequence break gated by the enable |
| 10.5 | Destination 2 with O bit 28 set after an unclaimed access, twice running, then with it clear: the error status is cleared by each of the first two, the interrupt status and the mode register are kept, bit 28 reads back in source 11 | The reset made on the change from 1 to 0; the reset clearing the mode register or the interrupt status |
| 11.3 | The PROM's exit: the mode-register write's step, the next step from the PROM, the one after from the control store; a write that leaves bit 5 as it is; two writes in consecutive steps; a state image saved and loaded after each step | The change made at the write; the change made two steps late; `due` not cleared when the second write restores the bit |
| 11.5 | Each function of the table increments the generation, and a mode-register write, a reset, a dispatch-memory write and a fetch do not (engine section 12 removes each increment in turn) | An increment made at the mode-register write, inside its step; the increment omitted when a PROM-disable change completes |
| 12.1 | A write of 177777 to 766012: the register holds 377, the machine neither boots nor resets, and the step after the next fetches from the control store | Bit 7 raising the boot signal; bit 6 resetting; bits 15-8 kept |
| 12.3, 12.5 | Power-on: step 0 is inhibited with `upc` 0, `unpc` 1 and the page-fault flag set, and step 1 executes PROM word 0. A boot signal on a machine running with the PROM disabled, raised after a step that wrote OA and pushed nothing: the next step is inhibited and fetched from the control store, the one after executes PROM word 0 unmodified, and the SPC stack and pointer are unchanged | A boot signal without the inhibited step; a boot signal that pushes a return address; `oa` kept, so PROM word 0 executes modified; reset clearing `due`, so the inhibited step's fetch is from the PROM |
| 12.4 | A halted machine: `lm_run` executes no step and stops `HALT`; after a boot signal it runs; an image of it loads halted | Reset leaving the halt flag set; the flag not saved |

## 15. Decisions

The owner has decided each of these, and the rules above are as the
decisions leave them. Decisions 8 to 10 are not rules of this contract;
they are recorded with the rest, and each names the document that
states it.

| | Decision | Reason |
|---|---|---|
| 1 | **The state after a word-form stop.** The forms of 2.3 are checked before the step has any effect, so the machine stops in the state before the offending word and `steps` does not count it | Every form of sections 1 to 7 is a function of the word alone, so one check serves all seven; the machine at the stop is about to execute the word the report names, and no later rule has to say what a half-executed step leaves. A control-store write the step before requested is still pending, not lost; the reference has stored it by then |
| 2 | **The return address at the wrap.** The documents' rule: a call pushes a 14-bit return address with zero software bits, the next-fetch address reduced modulo 16384 wherever it is decremented (7.2, 7.4; `sequencing` `return_address_wrap`, `own_address_wrap`). The reference fork reduces it the same way | The rule removes the oracle's fetch outside its control store and a pushed word that exists only to match it. No word of the PROM or microcode 323 is known to reach the case, and no census has looked |
| 3 | **Bit 24 of the destination.** The owner approves this rule. With bit 25 set, bit 24 has no effect: the word writes A memory at bits 23-14 (4.2), as the memo gives the A write address. With bit 25 clear, an ALU or BYTE word with `dest_unused_24` set stops (S3). The entry's basis is `deviation` for the bit-25 form (`fields` `dest_unused_24`): usim indexes A memory with bits 24-14, so bit 24 takes the index outside its 1,024-word array; the bit-25-clear stop keeps an unseen form, which the fork is not asked to adopt; there usim drops the functional destination and still writes M and A | Microcode 323 builds the bit-25 form at run time (TV-DRAW-CHAR at 22405 and 22434, through OA-REG-LOW, for a font of raster width 32), so a stop there halts ordinary drawing, while the memo names the one location the CADR writes. No word with bit 25 clear has been seen, and there the memo (bit 24 unused) and usim (an unknown functional destination) disagree; the stop reports such a word rather than choosing |
| 4 | **The state after a stop that depends on an address.** The access does nothing, the step finishes, and the stop `UNIMPLEMENTED` is reported at its end and is terminal (8.12) | Such a step cannot be stopped before it has any effect, as a word-form stop is: its sources have been read and their pointers moved. The machine is then always between two steps, so a boot signal after the stop starts from a whole machine, and no rule has to say which of the step's later effects a half-finished step keeps. The machine never runs on past the dropped access |
| 5 | **Reset's enabling of the PROM.** Reset's clearing of mode bit 5 is a change like any other and takes effect after the next step's fetch (11.3 rule 2), as in the reference, which fetches one word ahead | One rule serves every change of the bit, and reset is not among the functions that change the generation. The alternative, a reset that enables the PROM at once, differs only in the source of one inhibited fetch after a boot signal on a running machine, which no lockstep run compares |
| 6 | **A pending OA value at the boot signal.** The boot signal clears it (12.3), as the reference fork's boot does (`reset_and_boot` `boot_oa`) | The boot signal is the user's way out of a stuck machine and must not depend on the step it falls on. A boot signal inside a lockstep run compares |
| 7 | **LC at the end of the address space.** LC wraps modulo 2^26 (10.2), and the wrap does not touch interrupt control; the reference fork masks its sum the same way, and `instruction_stream` `lc_wrap` is settled by the memo's width | The machine state holds LC as 26 bits and could hold a carry out of LC only with five more bits of state that exist to match it |
| 8 | **The mouse.** The I/O board's mouse is the documents' 12-bit counters, which the reference fork applies (device contract 7.3; `devices.dl` `mouse_input`) | upstream usim's host writes into A memory give the host a path into the processor's internal memory, which no device has |
| 9 | **The boundary stop.** `BOUNDARY` is a resumable stop taken before any of a boundary's work, and never before the first step of a call to `lm_run`; the reference fork's adapter exports before its deliveries (engine 7.1 and section 10) | The stop needs no state, and an image cut at it is the machine before the boundary, which is what the fork then exports |
| 10 | **The meaning of `deviation`.** A departure from usim that the reference fork is to adopt: the entry gives usim's behaviour as its `discrepancy`, and a `TODO.md` item names the entry for the fork change (engine 4.2) | A deviation is not a question left open. It ends when the fork changes: the entry is then settled if a document or schematic sheet shows the fork's behaviour, and otherwise its basis is `usim` |
