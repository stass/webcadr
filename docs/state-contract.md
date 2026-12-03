# Machine state contract

This contract fixes the machine state of the microinstruction engine
([engine](microcode-engine.md) section 3.1) element by element, with each
element's width and encoding, and the file that holds it: state image
version 3 (engine 6.2, design.md 6.2). It states the framing, every
section's layout, the CPU record, every rule a reader applies with the
sample that proves the rule is checked, the refusals of a load, and what
the image does not hold. The device record's per-device fields belong to
the [device contract](device-contract.md); this contract gives the
record's framing and the rules every device field obeys.

Numbers are decimal unless marked octal; bus addresses are octal. Bit 0
is the least significant. Widths come from `profiles/100/cadr.json`
(cited as `cadr.json` with the entry's key); a width or behaviour that
`cadr.json` marks unverified is labelled provisional here with the
default it gives. Version 2 of the image is specified by this document
at the git tag `macro-interpreter`; nothing reads it.

## 1. The machine state

Every element of engine 3.1 is held once, in one machine structure, and
the image records every field of that structure (engine 6.1). Each value
is stored little-endian in the field the layout of section 3 gives it; the
bits above its width are zero in the image, and a reader rejects a value
with any of them set (rule W1).

### 1.1 Memories

| Element | Size and width | Section | Source |
|---|---|---|---|
| Control store | 16,384 words of 48 bits, one u64 each | IMEM | `cadr.json` `word` (48 bits; parity not modelled), `sequencing` `pc` (14-bit micro-PC) |
| Dispatch memory | 2,048 words of 17 bits, one u32 each: bits 13-0 the target address, 14 N, 15 P, 16 R. A write's parity bit 17 is discarded (engine 3.1) | DMEM | `cadr.json` `dispatch_memory` |
| A-memory | 1,024 words of 32 bits | AMEM | `cadr.json` `fields` `a_source` (bits 41-32) |
| M-memory | 32 words of 32 bits | CPU | `cadr.json` `fields` `m_address` (bits 30-26) |
| PDL buffer | 1,024 words of 32 bits | PDLB | `cadr.json` `pdl_buffer` `geometry` |
| SPC stack | 32 words of 19 bits, one u32 each: bits 13-0 a return address, bits 18-14 software bits | CPU | `cadr.json` `spc_stack` `geometry`, `word` |
| Level-1 map | 2,048 entries of 5 bits, one u8 each | MAPS | `cadr.json` `map` `level_1` |
| Level-2 map | 1,024 entries of 24 bits, one u32 each: 23 access, 22 write, 21-14 software, 13-0 physical page | MAPS | `cadr.json` `map` `level_2`, `level_2_entry` |
| Physical memory | The configured frames, 1 to 15,360, of 256 words of 32 bits | PMEM | `cadr.json` `map` `physical_address` (22-bit physical address); engine 8.1: memory lies below Xbus I/O at physical 17000000 octal, frame 15,360 |

A write to M location n also writes A location n, but a write to A
location n does not write M location n, so the two are recorded
separately and may differ.

The PROM is machine state (engine 3.1) that the image does not hold:
it is the profile's fixed image, supplied to every load (section 5),
and IDNT names it by its SHA-256.

### 1.2 Registers

| Element | Width | CPU field | Source |
|---|---|---|---|
| `upc`, the address of the next instruction to execute | 14 | `upc` | `cadr.json` `sequencing` `pc` |
| Q | 32 | `q` | `cadr.json` `word`, `q_control` |
| VMA | 32 | `vma` | `cadr.json` `memory_interface` `vma` |
| MD | 32 | `md` | `cadr.json` `memory_interface` `md` |
| LC | 26 | `lc` | `cadr.json` `instruction_stream` `lc` |
| Need-fetch | 1 | `bits` bit 1 | `cadr.json` `instruction_stream` `need_fetch` (provisional; default the memo's rule) |
| Interrupt control | bits 29-26 at their own positions: 26 sequence break, 27 interrupt enable, 28 bus reset, 29 byte mode | `intctl` | `cadr.json` `interrupt_control` `register` |
| Dispatch constant | 10 | `dispatch_constant` | `cadr.json` `fields` `dispatch_constant`, `m_sources` `READ-I-ARG` |
| PDL pointer, PDL index | 10 each | `pdl_pointer`, `pdl_index` | `cadr.json` `pdl_buffer` `geometry` |
| SPC pointer | 5 | `spc_pointer` | `cadr.json` `spc_stack` `geometry` |
| Page-fault latches: a cycle refused for lack of access permission, a write refused for lack of write permission | 1 each | `bits` bits 3 and 4 | Engine 3.1, 3.4; `cadr.json` `memory_interface` `page_fault_flag`. Provisional: under `cadr.json`'s defaults only the two latches' OR is observable (JUMP conditions 4 to 6; `map` `map_data_fault_bits` is computed from the entry), and `reset_and_boot` `reset_fault_flag` names one flag, which this contract encodes as the access-fault latch. H9b confirms what reset leaves |
| Halt | 1 | `bits` bit 2 | Set when the machine stops itself (engine 10, `HALT`); reset clears it (engine 3.7; `cadr.json` `reset_and_boot` `reset`, provisional, default usim's). While it is set, `lm_run` executes no step and stops `HALT`; the boot signal runs the machine again (engine 10) |
| OPC registers | eight of 14 bits, slot 0 the newest | `opc` | `cadr.json` `opc` `registers`, provisional: usim keeps one register, the address of the instruction being executed, and that is the default, under which slot 0 holds it and slots 1-7 stay zero |
| Mode register | 8, held by the fetch source (engine 3.6, 3.7) | `mode` | `cadr.json` `unibus_addresses` (766012), `reset_and_boot` |

The mode register is in the CPU record and not in the device record: no
device holds it (engine 8.2).

### 1.3 The pending group

What one step leaves for the next (engine 3.2). Every item is
provisional to the extent its `cadr.json` entry is: the group follows
usim where the memo differs, and H5, H6a, H9c and H17 test whether the
CADR delays anything else. A missing effect is a wrong model, which
lockstep finds; adding or removing an item changes the CPU record and
therefore the image version.

| Item | Encoding | Source |
|---|---|---|
| `unpc` | 14 bits | Engine 3.2 |
| `inhibit` | `bits` bit 0 | Engine 3.2; `cadr.json` `sequencing` `lookahead` |
| OA register | u64, bits 25-0 the low half and bits 47-26 the high half, ORed into the next word that executes and then cleared | Engine 3.2, 3.6; `cadr.json` `sequencing` `oa_modification` (provisional; default usim's: an inhibited step leaves OA pending) |
| A read's word due in MD | `md_due`, the number of steps until the word replaces MD at the start of a step: 0 (none), 1 or 2; `md_word`, the word | Engine 3.4; `cadr.json` `memory_interface` `cycle_timing`, `refused_cycle` (provisional; default usim's: delivery at the start of the second step after the start, 0 for a refused read) |
| A control-store write due in the next step | `bits` bit 5; `cs_address` (14 bits); `cs_word` (48 bits) | Engine 3.2, 3.6; `cadr.json` `transfer_types` (usim's timing) |
| A PROM-disable change due after the next step's fetch | `bits` bit 6; bit 7 the PROM-disable value fetches use until the change completes. The mode register field holds the register as last written, so its bit 5 is the value the change brings | Engine 3.6, 3.7; `cadr.json` `reset_and_boot` `prom_exit` (provisional; default usim's) |

Whether OA waits for a step that is not inhibited (engine 3.1) is not a
separate field: an inhibited step leaves OA and the next step that
executes takes it (engine 3.2), so a nonzero OA is a pending one.

An absent item's fields are zero: with `md_due` 0, `md_word` is 0; with
bit 5 clear, `cs_address` and `cs_word` are 0; with bit 6 clear, bit 7
is 0. Each state therefore has one encoding, so an image read and
written again is byte-identical and a comparison is bit for bit (rule
C2).

The marks of the previous step's PDL-buffer, SPC and map writes, which
engine 3.1 also lists in the group, feed only the H18 count. This
contract keeps them out of the image (section 6); that is decision O3,
open, and its alternative adds them to the CPU record.

### 1.4 Counts

| Count | Width | Meaning |
|---|---|---|
| `steps` | u64 | Steps executed since power-on, inhibited ones included; no step reads it (engine 6.1) |
| `icount` | u64 | Macroinstruction boundaries since power-on, the time base (engine 9) |
| `vtime` | u64 | Virtual time in microseconds (engine 9.1, 9.2) |
| `next_tick` | u64 | Virtual time of the next 60 Hz tick, a multiple of 16,667 |
| `timer_due` | u64 | Virtual time the interval timer fires, 0 when not armed |
| `events_delivered` | u64 | Logged inputs delivered in deterministic mode |

`next_tick` starts at 16,667 with `vtime` at 0, and each tick moves it to
the next multiple of 16,667 above `vtime`. `vtime` only grows, so
`next_tick` is never more than 16,667 above it. Inside a
macroinstruction `vtime` advances at each clock read while the tick
waits for the next boundary (engine 9.1), and an interactive host
advances `vtime` with its own clock (engine 9.2), so `next_tick` may lie
at or below `vtime` in an image. The same holds for `timer_due`. Rule C3
checks what holds after every step.

Every count, and DISK's write generation, is below 2^63 (rule C4). At
one step per nanosecond that is about 290 years of running, and the bound
keeps every sum the engine forms from a count, such as `vtime` + 16,667,
free of wrap-around.

Every count, and DISK's write generation, is below 2^63 (rule C4). At
one step per nanosecond that is about 290 years of running, and the bound
leaves every sum the engine forms from a count, such as `vtime` +
16,667, free of wrap-around.

### 1.5 Devices

Every device register of engine 8.2, and the TV memory, is in the device
record, DEVS (section 3.8): the disk controller, TV, keyboard, mouse,
clock and beeper, Chaosnet interface and bus interface, with the bus
interface's interrupt status and error status. The device record always holds a
value for every register (engine 8.2). The disk's written blocks are in
DISK (section 3.7).

## 2. Framing

An image is a byte string: a header, then sections, each a section
header and its payload. All integers are little-endian.

**Header**, 32 bytes:

| Offset | Field |
|---|---|
| 0 | Magic, the 8 bytes `LMSTATE` and NUL |
| 8 | u32 version, 3 |
| 12 | u32 section count, the number of sections that follow |
| 16 | u64 file size, the image's length in bytes |
| 24 | u64 reserved, 0 |

**Section**: a 16-byte header, then the payload.

| Offset | Field |
|---|---|
| 0 | Tag, 4 bytes of ASCII, NUL-padded |
| 4 | u32 reserved, 0 |
| 8 | u64 payload length, a multiple of 8 |
| 16 | The payload |

Every payload length is a multiple of 8, so sections follow each other
with no padding and every section header is 8-byte aligned. design.md
6.2 describes zero padding after a payload; because every version 3
payload is a multiple of 8 long, that padding is always empty, and a
reader rejects a length that would need it (rule F8).

The sections appear in this order, each once:

| Tag | Section | Payload length |
|---|---|---|
| `IDNT` | Identity (3.1) | 256 |
| `CPU\0` | CPU record (3.2) | 384 |
| `AMEM` | A-memory (3.3) | 4,096 |
| `PDLB` | PDL buffer (3.3) | 4,096 |
| `MAPS` | Both map levels (3.4) | 6,144 |
| `IMEM` | Control store (3.5) | 131,072 |
| `DMEM` | Dispatch memory (3.5) | 8,192 |
| `PMEM` | Physical memory (3.6) | 16 + 1,032 per recorded frame |
| `DISK` | Disk blocks (3.7) | 32 + 1,032 per recorded block |
| `DEVS` | Device record (3.8) | 8 + the record body's length |
| `END\0` | Digest (3.9) | 32 |

A complete image holds all eleven. A partial image (CPU flags bit 1) may
omit IMEM, DMEM or both, and then holds ten or nine (engine 6.2, 7.4).
No other section may be omitted, and no other tag exists in version 3.

**The maximum image** has 15,360 recorded frames and 421,000 recorded
blocks (`LM_DISK_MAX_BLOCKS`, the largest disk a label describes,
`include/lm/disk_layout.h`), and is 450,478,048 bytes plus DEVS's
payload length. A reader refuses a larger header file size before it
reads any section (rule F2), and a host bounds the file to that size
before it reads it into memory.

## 3. Sections

### 3.1 IDNT

256 bytes.

| Offset | Field |
|---|---|
| 0 | Profile name, 16 bytes, NUL-padded: `100` |
| 16 | u32 microcode version word: the running microload's `A-VERSION` word, 0 when the writer does not know it; descriptive, read and checked by nothing |
| 20 | u32 bytes per disk block, 1,024 |
| 24 | u32 disk blocks, 1 to 421,000 |
| 28 | u32 reserved, 0 |
| 32 | SHA-256 of the base disk image, 32 bytes |
| 64 | Current band partition, 48 bytes (below) |
| 112 | Current microload partition, 48 bytes |
| 160 | SHA-256 of the PROM image, 32 bytes |
| 192 | SHA-256 of the control-store contents, 32 bytes |
| 224 | SHA-256 of the dispatch-memory contents, 32 bytes |

A partition, as the disk label names it:

| Offset | Field |
|---|---|
| 0 | Name, 4 bytes of printable ASCII (32-126), NUL-padded, at least one character |
| 4 | u32 first block |
| 8 | u32 length in blocks |
| 12 | u32 reserved, 0 |
| 16 | SHA-256 of the partition's blocks in the base image, 32 bytes |

The PROM digest is the SHA-256 of the PROM image file, which the
profile pins (`profiles/100/sources.lock`, `promh.mcr`, 20,480 bytes).
The control-store digest is the SHA-256 of IMEM's payload: 16,384 u64
words, little-endian, bits 63-48 zero. The dispatch-memory digest is the
SHA-256 of DMEM's payload. These encodings are also the ones the fetch
source hashes (engine 3.6) and the profile's `ucode` table is keyed by,
so a digest means the same contents everywhere.

The digests identify; nothing trusts them in place of contents. A
reader checks IMEM and DMEM against them (rule M2), a load checks a
supplied PROM, control store or dispatch memory against them (section
5), and whatever depends on the control store is keyed on the digest the
fetch source computes from the words loaded (engine 3.6).

### 3.2 CPU

384 bytes: the fields of sections 1.2 to 1.4, the SPC stack and M-memory.

| Offset | Field | Width |
|---|---|---|
| 0 | u64 `steps` | 64 |
| 8 | u64 `icount` | 64 |
| 16 | u64 `vtime` | 64 |
| 24 | u64 `next_tick` | 64 |
| 32 | u64 `timer_due` | 64 |
| 40 | u64 `events_delivered` | 64 |
| 48 | u64 OA register | 48 |
| 56 | u64 `cs_word` | 48 |
| 64 | u32 flags: bit 0 deterministic time, bit 1 partial image | 2 |
| 68 | u32 `bits`: 0 `inhibit`, 1 need-fetch, 2 halt, 3 access-fault latch, 4 write-fault latch, 5 control-store write due, 6 PROM-disable change due, 7 the PROM-disable value it brings | 8 |
| 72 | u32 Q | 32 |
| 76 | u32 VMA | 32 |
| 80 | u32 MD | 32 |
| 84 | u32 `md_word` | 32 |
| 88 | u32 LC | 26 |
| 92 | u32 `intctl` | bits 29-26 only |
| 96 | u16 `upc` | 14 |
| 98 | u16 `unpc` | 14 |
| 100 | u16 `cs_address` | 14 |
| 102 | u16 dispatch constant | 10 |
| 104 | u16 PDL pointer | 10 |
| 106 | u16 PDL index | 10 |
| 108 | u8 SPC pointer | 5 |
| 109 | u8 `md_due` | 0 to 2 |
| 110 | u8 mode register | 8 |
| 111 | u8 reserved | 0 |
| 112 | 8 x u16 OPC registers, slot 0 first | 14 each |
| 128 | 32 x u32 SPC stack, entry 0 first | 19 each |
| 256 | 32 x u32 M-memory, location 0 first | 32 each |

Flags bit 0 records the time mode the image was taken in (decision O2);
bit 1 marks a partial image (sections 2, 3.6 and 3.7).

### 3.3 AMEM and PDLB

AMEM is the 1,024 A-memory words, location 0 first, one u32 each. PDLB
is the 1,024 PDL buffer words, location 0 first. Any 32-bit value is
valid in both.

### 3.4 MAPS

The 2,048 level-1 entries, one u8 each (bits 7-5 zero), then the 1,024
level-2 entries, one u32 each (bits 31-24 zero): 6,144 bytes.

A level-2 entry may name a physical page at or above the configured
frame count. The machine can be in that state, and a use of the entry
reaches the bus access, which checks every physical address (engine
8.1), so a reader accepts it.

### 3.5 IMEM and DMEM

IMEM is the 16,384 control-store words, address 0 first, one u64 each
with bits 63-48 zero. DMEM is the 2,048 dispatch-memory words, address 0
first, one u32 each with bits 31-17 zero.

### 3.6 PMEM

| Offset | Field |
|---|---|
| 0 | u32 words per frame, 256 |
| 4 | u32 configured frames, 1 to 15,360 |
| 8 | u32 recorded frames, n |
| 12 | u32 reserved, 0 |
| 16 | n frame records, frame numbers strictly increasing |

A frame record is 1,032 bytes: u32 frame number (below the configured
frame count), u32 reserved 0, then the frame's 256 words. The payload
length is 16 + 1,032 n, computed in 64 bits.

In a complete image an unrecorded frame is all zero, and a recorded
frame is never all zero, so each memory has one encoding. In a partial
image an unrecorded frame is absent: it has no contents, and an engine
that reaches it by any access stops `FAULT` naming it. A writer of a
partial image therefore records every present frame, all-zero ones
included. A reader does not check which frames a partial image holds.

The configured frame count is part of the machine: the bus access checks
physical addresses against it. Whether a load adopts the image's count
or refuses one that differs from the count `lm_init` bound is decision
O1.

### 3.7 DISK

| Offset | Field |
|---|---|
| 0 | u32 bytes per block, 1,024 |
| 4 | u32 recorded blocks, n |
| 8 | u64 write generation, the number of block writes since the base image |
| 16 | Overlay identifier, 16 bytes |
| 32 | n block records, block numbers strictly increasing |

A block record is 1,032 bytes: u32 block number (below IDNT's disk
blocks), u32 reserved 0, then the block's bytes. The payload length is
32 + 1,032 n, computed in 64 bits.

A zero identifier means the records are the disk's own: in a complete
image every block written since the base image, each written at least
once, so n is at most the write generation; in a partial image the
present blocks, an unrecorded block being absent, and an engine that
starts a transfer touching an absent block, read or write, stops
`FAULT` naming it. A nonzero identifier names the host's persistent
overlay at that write generation; no blocks are recorded, and a partial
image never has one.

### 3.8 DEVS

| Offset | Field |
|---|---|
| 0 | u32 record version, the device contract's |
| 4 | u32 reserved, 0 |
| 8 | The record body, whose layout and length the device contract gives for that version |

The device contract defines one record version at a time, and a reader
knows exactly that one. Its body length is a multiple of 8 (the record
pads with reserved zero bytes). For every field the device contract
states its width or range, and for every buffer three things: its
capacity, the field holding its length, and the fields that index it,
each with whether the index may equal the length. Every other field
outside its range is rejected (rule V3); buffer lengths and indexes obey
one rule (V4): the length
is at most the capacity, every index is below the length (or at most
the length where the contract allows it), and every slot from the
length to the capacity is zero. Buffers that are not a power of two
long, such as the Chaosnet buffers, are checked and never masked.

### 3.9 END

The SHA-256 of every byte of the image before END's section header.
Nothing follows END's payload.

## 4. Reader rules

A reader takes the whole image in memory and treats every byte as
untrusted. It checks the framing (the F rules, in their table's order,
the section-header rules F7 to F10 at each section header), then the
digest (rule D1), then the sections in file order, and only then delivers
anything: a rejected image changes nothing. Within a section it checks
the length first (L1 or L2), then R1 and W1, then the section's other
rules in their table's order. No field is used as a length, count,
offset or index before the rule that bounds it has passed; every sum
and product of fields is computed in 64 bits after its operands are
bounded; and every array index the engine later derives from loaded
state is a bit field as wide as its array (engine 3.1). The C reader
(`lm_load_state`) and the Ruby validator (`tools/state-image`) apply the
same rules and report the rule's identifier.

**Samples.** Each rule names one or more rejected samples. A sample is
built from one of two valid base images, each change made by the test
harness from the layout above:

* **V**, complete: every section; flags 0; `vtime` 0, `next_tick`
  16,667 and the other counts 0; two recorded nonzero frames
  (0 and 1) of a configured 4; two recorded blocks with write generation
  2 and a zero identifier; every pending item absent; the device record
  the device contract gives for a machine after reset.
* **Vp**, partial: V with flags bit 1, IMEM and DMEM omitted (count 9)
  and frame 1 all zero.

Every sample but those of rules D and F has its END digest recomputed
after the change, and changes any other field the rule does not cover
so that it violates exactly one rule (for example, a sample that sets
an IMEM bit also updates IDNT's control-store digest). Both readers
accept V and Vp; a sample passes only when a reader rejects it with the
sample's rule.

### 4.1 Framing

| Rule | A reader rejects | Samples |
|---|---|---|
| F1 | A supplied size below 32 bytes, or a header file size that differs from the supplied size | `short-header`: V's first 31 bytes. `size-mismatch`: V with the header's file size plus 8 |
| F2 | A header file size above the maximum image (section 2); checked after F1's 32-byte minimum and before its comparison | `size-over-max`: V with the header's file size set to the maximum plus 8 (the file unchanged) |
| F3 | A magic other than `LMSTATE` NUL | `bad-magic`: V with byte 0 `X` |
| F4 | A version other than 3 | `version-2`: V with version 2 |
| F5 | A nonzero header reserved field | `header-reserved`: V with byte 24 set to 1 |
| F6 | A section count outside 9 to 11 | `count-8`, `count-12`: V with count 8, 12 |
| F7 | A section header that does not fit in the bytes after the previous section; a payload length past the end of the file (compared as lengths, so no sum can wrap) | `header-cut`: V truncated after DEVS's payload, the file size updated. `length-past-end`: V with END's length 40. `length-huge`: V with PMEM's length 2^64 - 8 |
| F8 | A payload length that is not a multiple of 8, checked when its section header is read | `length-unaligned`: V with IDNT's length 257 |
| F9 | A nonzero section reserved field | `section-reserved`: V with CPU's section header byte 4 set to 1 |
| F10 | A tag that is not the next the order allows (only IMEM and DMEM may be skipped), so a section missing, repeated or out of place; the last of `count` sections not END; END before the last | `tag-swap`: V with the AMEM and PDLB tags exchanged. `tag-repeat`: V with PDLB's tag `AMEM`. `missing-amem`: V without AMEM, count 10 and the file size updated. `count-10`: V with count 10. `end-early`: Vp with count 10 |
| F11 | END's length other than 32 | `end-length`: V with END's length 40, 8 zero bytes appended and the file size updated |
| F12 | Any byte after END | `trailing`: V with 8 zero bytes appended and the file size updated |

### 4.2 Digest

| Rule | A reader rejects | Samples |
|---|---|---|
| D1 | An END payload that is not the SHA-256 of every byte before END's section header. Checked before any section is interpreted | `digest-body`: V with one bit of AMEM flipped, END unchanged. `digest-end`: V with one bit of END flipped |

### 4.3 Section contents

Rules W1 and R1 are one rule each over a table of every field: the CPU
fields of 3.2 with their widths, the array elements of 3.3 to 3.5, and
every reserved field. Their samples are generated from that table, one
per entry, so a field missing from a reader's table fails its sample.

| Rule | A reader rejects | Samples |
|---|---|---|
| L1 | A fixed section (IDNT, CPU, AMEM, PDLB, MAPS, IMEM, DMEM) whose length is not the table's in section 2 | `length-<tag>`, one per fixed section: V with 8 zero bytes added to its payload and its length and the file size updated; for IMEM and DMEM, IDNT's digest is that of the lengthened payload |
| L2 | A PMEM shorter than 16 bytes, a DISK shorter than 32 or a DEVS shorter than 8: the fixed part every later check of the section reads | `short-pmem`, `short-disk`, `short-devs`: V with the payload cut to 8, 24 and 0 bytes and the lengths updated |
| R1 | A nonzero reserved field in a payload: IDNT 28, each partition's 12, CPU 111, PMEM 12, each frame record's 4, each block record's 4, DEVS 4 | `reserved-<field>`, one per field: V with the field set to 1 (in the last frame and block record) |
| W1 | A value with a bit set that its field may not hold: every CPU field of 3.2 narrower than its storage (flags, `bits`, OA, `cs_word`, LC, `intctl`, `upc`, `unpc`, `cs_address`, dispatch constant, PDL pointer and index, SPC pointer, each OPC slot, each SPC entry), each level-1 and level-2 entry, each IMEM and DMEM word. `md_due` is rule C1 | `width-<field>`, one per CPU field and per array: V with the lowest bit the field may not hold set (bit 0 for `intctl`, the width otherwise); in an array, in the last element; the IMEM and DMEM samples also update IDNT's digest, and the `cs_address` and `cs_word` samples set `bits` bit 5 |
| I1 | A profile name other than `100` NUL-padded | `profile`: V with name `101` |
| I2 | Bytes per block other than 1,024 | `block-bytes`: V with 512 |
| I3 | Disk blocks 0 or above 421,000 | `disk-blocks-0`, `disk-blocks-over`: V with 0, 421,001 |
| I4 | A partition name that is not 1 to 4 printable ASCII characters NUL-padded, or whose first block plus length exceeds the disk blocks (summed in 64 bits) | `band-name-empty`: the band's name all NUL. `band-name-gap`: name `A\0B\0`. `microload-past-disk`: first block equal to the disk blocks, length 1. `band-wrap`: first block 2^32 - 1, length 2 |
| I5 | A PROM digest that is not the SHA-256 the profile pins (`sources.lock`) | `prom-digest`: V with one bit of the PROM digest flipped |
| C1 | `md_due` above 2 | `md-due-3`: V with `md_due` 3 |
| C2 | An absent pending item with a nonzero field (section 1.3) | `md-word-absent`: `md_word` 1 with `md_due` 0. `cs-address-absent`, `cs-word-absent`: `cs_address` 1, `cs_word` 1 with bit 5 clear. `prom-value-absent`: bit 7 set with bit 6 clear |
| C3 | A `next_tick` that is 0, not a multiple of 16,667, or more than 16,667 above `vtime` (compared as `next_tick` - 16,667 > `vtime` after the first two checks, so nothing wraps) | `tick-zero`: 0. `tick-unaligned`: `vtime` 1, `next_tick` 16,668. `tick-ahead`: `vtime` 0, `next_tick` 33,334 |
| C4 | A `steps`, `icount`, `vtime`, `timer_due` or `events_delivered`, or a DISK write generation, at or above 2^63 (section 1.4) | `count-<field>`, one per field: V with the field 2^63 (for `vtime`, with `next_tick` its next multiple of 16,667 below 2^63 + 16,667 so C3 holds) |
| M1 | An omitted IMEM or DMEM with flags bit 1 clear | `omit-imem-complete`, `omit-dmem-complete`: V without the section, count 10 and the file size updated |
| M2 | An IMEM or DMEM payload whose SHA-256 is not IDNT's digest for it | `imem-digest`, `dmem-digest`: V with one bit of IDNT's digest flipped |
| P1 | Words per frame other than 256 | `frame-words`: V with 512 |
| P2 | Configured frames 0 or above 15,360 | `frames-0`, `frames-over`: V with 0, 15,361 |
| P3 | A PMEM length other than 16 + 1,032 times the recorded frames (in 64 bits) | `frames-count`: V with recorded frames 3. `frames-count-huge`: 2^32 - 1 |
| P4 | Frame numbers that do not strictly increase | `frame-order`: V's two frames numbered 1 and 0. `frame-repeat`: both numbered 0 |
| P5 | A frame number at or above the configured frames | `frame-past-memory`: V's second frame numbered 4 |
| P6 | In a complete image, a recorded frame that is all zero | `zero-frame`: V with frame 1's words all zero |
| K1 | Bytes per block other than 1,024 | `disk-block-bytes`: V with 512 |
| K2 | A DISK length other than 32 + 1,032 times the recorded blocks (in 64 bits) | `blocks-count`: V with recorded blocks 3. `blocks-count-huge`: 2^32 - 1 |
| K3 | Block numbers that do not strictly increase | `block-order`, `block-repeat`: as P4 |
| K4 | A block number at or above IDNT's disk blocks | `block-past-disk`: V's second block numbered the disk blocks |
| K5 | A zero identifier in a complete image with a write generation below the recorded blocks | `disk-generation`: V with write generation 1 |
| K6 | A nonzero identifier with any recorded block, or in a partial image | `overlay-with-blocks`: V with identifier byte 0 set to 1. `overlay-partial`: Vp with identifier byte 0 set to 1 and no recorded blocks |
| V1 | A record version other than the one the device contract defines | `devs-version`: V with the version plus 1 |
| V2 | A DEVS length other than 8 plus that version's body length | `devs-length`: V with 8 zero bytes added to DEVS and the lengths updated |
| V3 | A device field outside the range the device contract gives it | `devs-<field>`, one per field the device contract lists, built as it says |
| V4 | A buffer length above the buffer's capacity; an index above its buffer's length, or equal to it where the device contract does not allow that; a nonzero slot at or after the length | `devs-length-over`, `devs-index-over`, `devs-tail`, one each per buffer the device contract lists: the length one above the capacity; an index one above the length, and `devs-index-equal`, an index equal to the length, for each index that may not equal it; a nonzero last slot with the length one below the capacity |

A reader does not reject a level-2 entry naming a page outside the
configured memory (3.4), any value of the microcode version word, Q,
VMA, MD, LC (bit 0 may be set in halfword mode after a change of byte
mode), M-memory, A-memory, the PDL buffer or physical memory, or
`timer_due`: the machine can hold any of them, and nothing uses them as
a size or an unchecked address.

## 5. Loading

`lm_load_state` builds a machine from a freshly initialised core and
the image, so a build with a different structure layout reads the same
image. Besides any reader rejection it refuses, with no machine built
or changed:

| Refusal | Samples |
|---|---|
| A PROM image whose size or SHA-256 is not the profile's (the check `lm_power_on` makes). By rule I5 it then also hashes to IDNT's digest | `prom-other`: V loaded with a PROM image one byte changed |
| A partial image with IMEM or DMEM omitted whose contents the caller does not supply, or supplies with a SHA-256 other than IDNT's | `imem-missing`, `dmem-missing`: Vp with no contents. `imem-other`, `dmem-other`: Vp with one word changed |
| An image for another disk: IDNT's base-image digest or disk blocks differ from those the host declares for the attached base (the host interface, design.md 10.1 and 10.2, says how the host names its base; the core does not hash the disk on load) | `disk-other`: V loaded with a base disk one byte changed |
| A nonzero overlay identifier other than the attached overlay's, or the same identifier at another write generation | `overlay-generation`: an image with identifier and generation g loaded against that overlay at g + 1 |

These are load tests of the C core only; the Ruby validator has no PROM,
disk or overlay to compare.

A load increments the fetch source's generation (engine 3.6). The image
is the machine as of its last completed step: the next `lm_run` executes
the step `upc` and the pending group describe.

The fork's export (engine 7.5) writes the same sections from the
reference's own structures. It does not flush the PDL buffer into
memory, and it never writes a partial image; a builder restricts an
export to a fixture (engine 7.4) by setting flags bit 1, dropping
unrecorded frames and blocks, and dropping IMEM or DMEM only when
IDNT's digest for it is that of the committed `MCR1` contents.

## 6. What the image does not hold

None of the following is machine state, and none is in an image:

* the fetch source's generation and its current control-store digest
  (engine 3.6); a load increments the one and recomputes the other on
  demand;
* the decode cache and any installed compiled module;
* the slice budget and the stop record; whether the machine halted is
  state (`bits` bit 2), the report of the stop that ended a slice is
  not;
* input the host has queued and no device has taken; the host keeps its
  queue across a checkpoint and loses it with the session (engine 8.2);
* the host's monotonic time origin in interactive mode: a loaded
  machine's `vtime` continues from the image's value (engine 9.2);
* the PROM image, the base disk and, with a nonzero identifier, the
  overlay's blocks, which the load is given and IDNT and DISK identify;
* T0's measurement counters (H12, H14 and the H18 count) and the H18
  write marks they read: no step's result depends on them (decision
  O3).

## 7. Tests

Each passing case is paired with a seeded failure that proves the code
under test ran.

| Test | Passes when | Seeded failure it must catch |
|---|---|---|
| Base images | Both readers accept V and Vp | A reader that rejects a partial image's all-zero frame (P6 applied to Vp) |
| Reader rules | Every sample of section 4 is rejected by both readers with its rule (`make check-seeded`) | Each rule's check removed in turn from either reader: that rule's sample is accepted or reported under another rule |
| Load refusals | Every sample of section 5 is refused | Each refusal removed in turn from `lm_load_state` |
| Round trip | An image read and written again is byte-identical, for V, Vp and an image taken with every pending item present | A writer that writes `md_word` as 0 |
| Resume after any step | Run T0 n steps, save, load into a fresh core, run m more: the image equals the one from n + m steps without the load, for n at each pending item's step in the H17 and H18 microprograms | A loader that drops the pending control-store write |
| Digest encoding | The control-store digest of IMEM equals the digest the fetch source computes for the loaded words | A fetch source that hashes words big-endian |
| Fuzz | The libFuzzer target on the C reader runs under ASan and UBSan, its inputs bounded well below the maximum image; F2 is covered by its sample | Not seeded: a sanitizer report is a failure |

## 8. Open decisions

* **O1. Configured memory on load.** The image's configured frame count
  can either replace the count `lm_init` bound or be required to equal
  it. Recommendation: refuse a load whose count differs. The host
  allocates memory from its configuration, and a load that changed the
  count would make the host's allocation depend on untrusted input.
* **O2. Time mode on load.** Flags bit 0 records the mode the image was
  taken in. Recommendation: an interactive machine loads either kind and
  continues from the image's `vtime`; a deterministic machine refuses an
  image with bit 0 clear, since its run would no longer be a function of
  the PROM, disk, configuration and event log alone.
* **O3. The H18 write marks.** Engine 3.1 lists them in the pending
  group. They feed only the H18 count, the reference does not hold them,
  so a comparison at a checkpoint would have to exclude them, and a load
  that clears them can miss at most one read in the H18 count.
  Recommendation: keep them with the measurement counters, outside the
  machine structure and the image, as section 6 states. The alternative
  adds a u16 PDL index, a u8 SPC index and three `bits` flags to the CPU
  record and an exclusion to engine 7.2.
* **O4. Saving after `FAULT`.** A machine stopped `FAULT` is not known to
  be whole, and an image does not hold the stop. Recommendation:
  `lm_save_state` refuses such a machine, so no image resurrects it as
  runnable; a diagnostic dump is a separate tool.
