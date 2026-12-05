# Machine state contract

This contract fixes the machine state of the microinstruction engine
([engine](microcode-engine.md) section 3.1) element by element, with each
element's width and encoding, and the file that holds it: state image
version 3 (engine 6.2, design.md 6.2). It states the framing, every
section's layout, the CPU record, every rule a reader applies with the
sample that proves the rule is checked, the refusals of a load and a
save, and what the image does not hold. The device record's per-device
fields belong to the [device contract](device-contract.md); this contract
gives the record's framing and the rules every device field obeys.

Numbers are decimal unless marked octal; bus addresses are octal. Bit 0
is the least significant. Widths come from `profiles/100/strata/cadr.dl`
(cited as `cadr.dl` with the section and entry name); a width or behaviour that
`cadr.dl` marks unverified is labelled provisional here with the
default it gives. Version 2 of the image is specified by this document
at the git tag `macro-interpreter`; the version 3 reader does not read
it.

## 1. The machine state

Every element of engine 3.1 is held once, in one machine structure, and
the image records every field of that structure (engine 6.1). Each value
is stored little-endian in the field the layout of section 3 gives it;
the bits its field may not hold are zero in the image, and a reader
rejects a value with any of them set (rule W1).

### 1.1 Memories

| Element | Size and width | Section | Source |
|---|---|---|---|
| Control store | 16,384 words of 48 bits, one u64 each | IMEM | `cadr.dl` `word` (48 bits; parity not modelled), `sequencing` `pc` (14-bit micro-PC) |
| Dispatch memory | 2,048 words of 17 bits, one u32 each: bits 13-0 the target address, 14 N, 15 P, 16 R. A write's parity bit 17 is discarded (engine 3.1) | DMEM | `cadr.dl` `dispatch_memory` |
| A-memory | 1,024 words of 32 bits | AMEM | `cadr.dl` `fields` `a_source` (bits 41-32) |
| M-memory | 32 words of 32 bits | CPU | `cadr.dl` `fields` `m_address` (bits 30-26) |
| PDL buffer | 1,024 words of 32 bits | PDLB | `cadr.dl` `pdl_buffer` `geometry` |
| SPC stack | 32 words of 19 bits, one u32 each: bits 13-0 a return address, bits 18-14 software bits | CPU | `cadr.dl` `spc_stack` `geometry`, `word` |
| Level-1 map | 2,048 entries of 5 bits, one u8 each | MAPS | `cadr.dl` `map` `level_1` |
| Level-2 map | 1,024 entries of 24 bits, one u32 each: 23 access, 22 write, 21-14 software, 13-0 physical page | MAPS | `cadr.dl` `map` `level_2`, `level_2_entry` |
| Physical memory | The configured frames, 1 to 15,360, of 256 words of 32 bits | PMEM | `cadr.dl` `map` `physical_address` (22-bit physical address); engine 8.1: memory lies below Xbus I/O at physical 17000000 octal, frame 15,360 |

A write to M location n also writes A location n, but a write to A
location n does not write M location n, so the two are recorded
separately and may differ.

The PROM is machine state (engine 3.1) that the image does not hold:
it is the profile's fixed image, supplied to every load (section 5),
and IDNT names it by its SHA-256.

### 1.2 Registers

| Element | Width | CPU field | Source |
|---|---|---|---|
| `upc`, the address of the next instruction to execute | 14 | `upc` | `cadr.dl` `sequencing` `pc` |
| Q | 32 | `q` | `cadr.dl` `word`, `q_control` |
| VMA | 32 | `vma` | `cadr.dl` `memory_interface` `vma` |
| MD | 32 | `md` | `cadr.dl` `memory_interface` `md` |
| LC | 26 | `lc` | `cadr.dl` `instruction_stream` `lc` |
| Need-fetch | 1 | `bits` bit 1 | `cadr.dl` `instruction_stream` `need_fetch` (provisional; default the memo's rule) |
| Interrupt control | bits 29-26 at their own positions: 26 sequence break, 27 interrupt enable, 28 bus reset, 29 byte mode | `intctl` | `cadr.dl` `interrupt_control` `register` |
| Dispatch constant | 10 | `dispatch_constant` | `cadr.dl` `fields` `dispatch_constant`, `m_sources` `READ-I-ARG` |
| PDL pointer, PDL index | 10 each | `pdl_pointer`, `pdl_index` | `cadr.dl` `pdl_buffer` `geometry` |
| SPC pointer | 5 | `spc_pointer` | `cadr.dl` `spc_stack` `geometry` |
| Page-fault flag: the last started memory cycle was refused, held until the next cycle starts | 1 | `bits` bit 3 | `cadr.dl` `memory_interface` `page_fault_flag` (the memo and usim agree on one flag); reset sets it (`reset_and_boot` `reset_fault_flag`, provisional, H9b) |
| Halt | 1 | `bits` bit 2 | Set when the machine stops itself (engine 10, `HALT`); reset clears it (engine 3.7; `cadr.dl` `reset_and_boot` `reset`, provisional, default usim's). While it is set, `lm_run` executes no step and stops `HALT`; the boot signal runs the machine again (engine 10) |
| OPC registers | eight of 14 bits, slot 0 the newest | `opc` | `cadr.dl` `opc` `registers`, provisional: usim keeps one register, the address of the instruction being executed, and that is the default, under which slot 0 holds it and slots 1-7 stay zero |
| Mode register | 8, held by the fetch source (engine 3.6, 3.7) | `mode` | `cadr.dl` `unibus_addresses` (766012), `reset_and_boot` |

The mode register is in the CPU record and not in the device record: no
device holds it (engine 8.2).

### 1.3 The pending group

What one step leaves for the next (engine 3.2). Every item is
provisional to the extent its `cadr.dl` entry is: the group follows
usim where the memo differs, except the stream advance, which follows
the memo and the schematics (H17, `profiles/100/evidence/H17.md`), and
H5, H6a and H9c test whether the CADR delays anything else. A missing effect is a wrong model, which
lockstep finds; adding or removing an item changes the CPU record and
therefore the image version. The stream advance due is the exception:
it is `bits` bit 4 of version 3. An image without a due advance has
the bit 0 and reads the same under a `bits` mask without it (0o157),
and a reader with that mask rejects an image whose bit 4 is set (W1)
rather than drop the advance.

| Item | Encoding | Source |
|---|---|---|
| `unpc` | 14 bits | Engine 3.2 |
| `inhibit` | `bits` bit 0 | Engine 3.2; `cadr.dl` `sequencing` `lookahead` |
| OA register | u64, bits 25-0 the low half and bits 47-26 the high half, ORed into the next word that executes and cleared as that word takes it, before it executes | Engine 3.2, 3.6; `cadr.dl` `sequencing` `oa_modification` (provisional; default usim's: an inhibited step leaves OA pending) |
| A read's word due in MD | `md_due`, the number of step starts until the word replaces MD: 0 (none), 1 or 2; `md_word`, the word | Engine 3.4; `cadr.dl` `memory_interface` `cycle_timing`, `refused_cycle` (provisional; default usim's: delivery at the start of the second step after the one that started the read, 0 for a refused read) |
| A stream advance due in the next step | `bits` bit 4 | Engine 3.5; machine contract 10.2; `cadr.dl` `instruction_stream` `advance_timing` (the schematics' timing) |
| A control-store write due in the next step | `bits` bit 5; `cs_address` (14 bits); `cs_word` (48 bits) | Engine 3.2, 3.6; `cadr.dl` `transfer_types` (usim's timing) |
| A PROM-disable change due after the next step's fetch | `bits` bit 6. The mode register field holds the register as last written or as reset cleared it, so its bit 5 is the value the change brings, and the next step's fetch uses the opposite value, the one before the write or the reset | Engine 3.6, 3.7; `cadr.dl` `reset_and_boot` `prom_exit` (provisional; default usim's) |

**A read's word, step by step.** A read started in step s leaves
`md_due` 2 and the word in `md_word`. Step s + 1 starts by lowering
`md_due` to 1. Step s + 2 starts by putting `md_word` in MD and clearing
both fields. An inhibited step counts like any other, since the delivery
comes before the inhibit test (engine 3.2). An image taken after step s
therefore holds `md_due` 2, and one taken after step s + 1 holds 1.

**PROM-disable.** A step's fetch uses the opposite of the mode
register's bit 5 while bit 6 is set, and bit 5 itself otherwise. A
mode-register write that changes bit 5 makes the change due at the end
of its step by setting bit 6. The end of the next step completes the
change and clears bit 6, unless that step's own write makes a new
change due (engine 3.2). Reset, which only the boot signal performs, clears the mode register
between two steps, and its clearing of bit 5 is a change like a
write's: it leaves bit 6 holding the value the next step's fetch would
have used, so that fetch is unchanged and every later one uses the PROM
(engine 3.7; machine contract 11.3; provisional, H9b). The value the next fetch uses is therefore
always derived from bit 6 and the mode register, and every combination
of the two is valid.

OA needs no flag saying whether it waits for a step that is not
inhibited: an inhibited step leaves OA and the next step that executes
takes it (engine 3.2), so a nonzero OA is a pending one.

An absent item's fields are zero: with `md_due` 0, `md_word` is 0; with
bit 5 clear, `cs_address` and `cs_word` are 0. Each state therefore has one encoding, so an image read and
written again is byte-identical and a comparison is bit for bit (rule
C2).

The marks of the previous step's PDL-buffer, SPC and map writes that
the H18 count reads are not in the group: they belong to T0's
measurement structure (engine 6.1), which is not machine state
(section 6).

### 1.4 Counts

| Count | Width | Meaning |
|---|---|---|
| `steps` | u64 | Steps executed since power-on, inhibited ones included; no step reads it (engine 6.1) |
| `icount` | u64 | Macroinstruction boundaries since power-on, the time base (engine 9) |
| `vtime` | u64 | Virtual time in microseconds (engine 9.1, 9.2) |
| `next_tick` | u64 | Virtual time of the next 60 Hz tick, a multiple of 16,667 |
| `timer_due` | u64 | Virtual time the interval timer fires, 0 when not armed |
| `events_delivered` | u64 | Inputs delivered into the run's record: every logged key, mouse event and packet a boundary delivered or skipped, and every packet an attached Chaosnet peer delivered ([`chaosnet-peer.md`](chaosnet-peer.md) 3.1) |

`events_delivered` is the length of the run's record so far, so a run
and the replay of its record end with the same count. The log's
position is not in the image: the machine keeps it beside the image
state, power-on sets it to 0 and `lm_load_state` sets it to
`events_delivered`. That is the right position exactly when the log
holds every input the saving run delivered: the saving run's record, or
the log it replayed when it had no peer attached. A checkpoint from a
run with the peer therefore resumes from its record, with a fresh peer
and no log, or with a fresh peer and a continuation script whose
position starts at 0 (`chaosnet-peer.md` 3.1, 3.8).

In a deterministic run from power-on, `vtime` at a boundary, before the
boundary's work, is the clock reads so far plus `icount` - 1, or the
clock reads alone while `icount` is 0: a boundary adds the microsecond
of the macroinstruction before it, and the first boundary has none
(engine 9.1).

`next_tick` starts at 16,667 with `vtime` at 0. A tick sets it to
(`vtime` div 16,667 + 1) x 16,667, the next multiple above `vtime`,
whatever number of periods `vtime` has passed. What the periods passed
count depends on the mode: deterministic time counts the 60-cycle
counter once for each, modulo 65,536, and raises one TV interrupt, as
the reference does (engine 9.1); interactive time counts one tick, so a
slow host's late tick is one tick and not a burst (engine 9.2). `vtime`
only grows, so `next_tick` is never more than 16,667 above it. Inside a
macroinstruction `vtime` advances at each clock read while the tick
waits for the next boundary (engine 9.1), and an interactive host
advances `vtime` with its own clock (engine 9.2), so `next_tick` may lie
at or below `vtime` in an image. The same holds for `timer_due`. Rule
C3 checks what holds after every step. No reader rule relates `vtime`
to `icount`: an interactive host's clock (engine 9.2) and an image
loaded with other history give any pair.

Every count, and DISK's write generation, is below 2^63 (rule C4). At
one step per nanosecond that is about 290 years of running, and the bound
keeps every sum the engine forms from a count, such as `vtime` + 16,667,
free of wrap-around.

### 1.5 Devices

Every device register of engine 8.2, and the TV memory, is in the device
record, DEVS (section 3.8), in the blocks the device contract gives
(device contract 2; `devices.dl` `devs`): the bus interface's
interrupt and error status, the disk controller, and the IOB, TV and
Chaosnet blocks that follow them. The Unibus map is not modelled: every
access to its registers (766140-766176) or its window stops
`UNIMPLEMENTED` (device contract 1), so the record holds none of it.
The device record always holds a value for every register (engine 8.2).
The disk's written blocks are in DISK (section 3.7).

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
with no padding and every section header is 8-byte aligned. A reader
rejects a length that is not (rule F8).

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
| `DEVS` | Device record (3.8) | The record's length, a multiple of 8 |
| `END\0` | Digest (3.9) | 32 |

A complete image holds all eleven. A partial image (CPU flags bit 0) may
omit IMEM, DMEM or both, and then holds ten or nine (engine 6.2, 7.4).
No other section may be omitted, and no other tag exists in version 3.

**The maximum image.** An image of a machine with F configured frames
and a disk of B blocks records at most F frames and B blocks, so it is
at most

    S(F, B) = 154,528 + 1,032 (F + B) + d

bytes, where d is the device record's length: 154,528 is the
header, eleven section headers and the fixed payloads with empty PMEM
and DISK record lists. The absolute maximum is S(15,360, 421,000) =
450,478,048 + d, with 421,000 `LM_DISK_MAX_BLOCKS`, the largest disk a
label describes (`include/lm/disk_layout.h`). Rule F2 bounds the header's
file size by the smaller of a limit the host passes and S(F, B) for
the loading machine (section 5); the Ruby validator, which has no
machine, uses the absolute maximum. A host bounds the file by the same
value before it reads it into memory (section 5, `lm_state_facts`).

## 3. Sections

**The layout file.** Every fixed layout of sections 2 and 3 is also held,
machine-readable, in `profiles/100/strata/state-image.dl`: the file header,
the section header, IDNT and its partition, the CPU record, the fixed
parts of PMEM and DISK, the frame and block record headers, and
the element of each array section. For each field it gives the offset,
the width in bytes and one kind:

* `value`, with the mask of the bits the field may hold: rule W1
  rejects any other bit;
* `reserved`: rule R1 rejects any nonzero byte;
* `checked`, with the rule that bounds the field (a count, a number, a
  name, a version);
* `any`: every value is valid (a digest, a word).

The device record's layout is `devices.dl` `devs` and each device's
`devs_fields` (device contract 2): u32 fields only, each with its mask
and rule, so every byte of the record is a block header or a field by
construction. The C reader and writer, the Ruby validator and the W1,
R1 and V samples all take their field tables from the two files, generated by S2.3a's generator; no reader restates a layout by
hand. The generator fails the build when a byte of a layout belongs to
no field or to two, so a field cannot be left out of a rule, and a byte
cannot escape both a rule and the check that it is zero. It also fails
when the file and this document's layout tables (sections 2 and 3)
disagree on the offsets and widths: each table row's first cell is an
offset, and its field cell starts with the field's type (`u8`, `u16`,
`u32`, `u64`, `n x u16` or `n x u32`) or its byte count, which gives
the width; every row must match a field of the file and every field a
row.

### 3.1 IDNT

256 bytes.

| Offset | Field |
|---|---|
| 0 | Profile name, 16 bytes, NUL-padded: `100` |
| 16 | u32 bytes per disk block, 1,024 |
| 20 | u32 disk blocks, 1 to 421,000 |
| 24 | u64 reserved, 0 |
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

Nothing in the core reads the partition fields after rule I4 has
checked them: they tell a person or a tool which band and microload the
image was taken from (`lm state` prints them), and nothing uses them as
a size or an index. A length of 0 is accepted; its digest is the
SHA-256 of no bytes. The microcode's version is not in IDNT: it is the
A-memory word `A-VERSION`, in AMEM.

A host that serves the base with its persistent overlay applied (the
browser, design.md 10.2) cannot hash the base from what it serves: it
declares the base image's SHA-256, taken before the overlay was applied
(`lm_state_identify_declared`), and the partitions' digests are then of
their blocks as served, which differ from the base's only where the guest
wrote them.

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

| Offset | Field | Bits it may hold, or the rule that checks it |
|---|---|---|
| 0 | u64 `steps` | below 2^63 (C4) |
| 8 | u64 `icount` | below 2^63 (C4) |
| 16 | u64 `vtime` | below 2^63 (C4) |
| 24 | u64 `next_tick` | rule C3 |
| 32 | u64 `timer_due` | below 2^63 (C4) |
| 40 | u64 `events_delivered` | below 2^63 (C4) |
| 48 | u64 OA register | 47-0 |
| 56 | u64 `cs_word` | 47-0 |
| 64 | u32 flags: bit 0 partial image | bit 0 |
| 68 | u32 `bits`: 0 `inhibit`, 1 need-fetch, 2 halt, 3 page-fault flag, 4 stream advance due, 5 control-store write due, 6 PROM-disable change due | 6-0 |
| 72 | u32 Q | 31-0 |
| 76 | u32 VMA | 31-0 |
| 80 | u32 MD | 31-0 |
| 84 | u32 `md_word` | 31-0 |
| 88 | u32 LC | 25-0 |
| 92 | u32 `intctl` | 29-26 |
| 96 | u16 `upc` | 13-0 |
| 98 | u16 `unpc` | 13-0 |
| 100 | u16 `cs_address` | 13-0 |
| 102 | u16 dispatch constant | 9-0 |
| 104 | u16 PDL pointer | 9-0 |
| 106 | u16 PDL index | 9-0 |
| 108 | u8 SPC pointer | 4-0 |
| 109 | u8 `md_due` | 0 to 2 (rule C1) |
| 110 | u8 mode register | 7-0 |
| 111 | u8 reserved | none |
| 112 | 8 x u16 OPC registers, slot 0 first | 13-0 each |
| 128 | 32 x u32 SPC stack, entry 0 first | 18-0 each |
| 256 | 32 x u32 M-memory, location 0 first | 31-0 each |

In the layout file a field that names a rule is of kind `checked`, the
reserved byte is `reserved`, and every other field is a `value` whose
mask is the bits shown; a `value` field that may hold every bit of its
storage (Q, VMA, MD, `md_word`, the mode register, M-memory) has no W1
sample. The image does not record the time mode it was
taken in: a load accepts either kind in either mode (decision O2).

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
included.

The set of present frames is structural: it is the set of recorded
frame numbers, carried by the records themselves, with no separate field
that could disagree with them. Any set that P4 and P5 allow is valid, so
a reader checks nothing else about which frames a partial image holds.

The configured frame count is part of the machine: the bus access checks
physical addresses against it. A load refuses an image whose count
differs from the count `lm_init` bound (section 5, decision O1).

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
`FAULT` naming it. As with frames, the set of present blocks is the set
of recorded block numbers. A nonzero identifier names the host's
persistent overlay at that write generation; no blocks are recorded, and
a partial image never has one.

The overlay identifier is 16 random bytes the host draws when it creates
an overlay, nonzero. It is opaque: nothing reads meaning into it, and a
host never derives it from a path, a user's name or any other identity,
since an image travels to other hosts.

### 3.8 DEVS

The payload is the device record exactly as device contract section 2
gives it: a u32 record version and a reserved u32, then one block per
device in the order `devices.dl` `devs` lists them, each a 4-byte tag, a u32 byte length
and the device's u32 fields. The device contract defines one record
version at a time, and a reader knows exactly that one. Every field has
a mask and may have a rule (`devs_fields`); the rules include each
buffer's length against its capacity and each index against its
buffer's length (device contract 2.1). A bound that is not a
mask, such as the Chaosnet buffer pointers, is checked, never masked.

Interrupt-status bit 14 is not stored: it is the Xbus line, derived
from the disk controller's command and reset condition and the TV's
mode where it is read (device contract 4), so `BUSI` `interrupt_status`
has mask 137775 in record version 1. An image written by a model that
stored a latch in bit 14 is read under the current rule: one with the
bit set is rejected (V3), and one with it clear is loaded with the line
its devices' fields give, which differs from the latch it was saved
with wherever the latch and the level disagreed (for example TV mode
bits 3 and 4 both set after a mode write, or disk command bit 11 set
while idle). The record version is unchanged because such an image is
still a state the current model can reach; it is not the state the old
model would have continued from.

The record's length is a multiple of 8 (rule F8) by construction: the
version and its reserved word make 8 bytes, and every block is an even
number of u32 (device contract section 2).

### 3.9 END

The SHA-256 of every byte of the image before END's section header.
Nothing follows END's payload.

## 4. Reader rules

A reader takes the whole image in memory and treats every byte as
untrusted. It delivers nothing until every check has passed, so a
rejected image changes nothing. The general rule is that no field is
used as a length, count, offset or index before the rule that bounds it
has passed; every sum and product of fields is computed in 64 bits after
its operands are bounded; and every array index the engine later derives
from loaded state is a bit field as wide as its array (engine 3.1). The
order below follows from it:

1. **Framing**, the F rules: F1's 32-byte minimum, then F2's bound on
   the header's file size, then F1's comparison of that size with the
   supplied size, then F3 to F6 on the header, then F7 to F10 at each
   section header in file order, then F11 and F12 at END.
2. **Digest**, rule D1, before any section is interpreted.
3. **Sections** in file order. Within a section:
   1. the length: L1 for a fixed section, L2 for PMEM, DISK and DEVS,
      which proves the fixed part every later check reads is there;
   2. the fixed part: R1 and W1 on its fields, then the section's
      rules on fixed fields in their table's order (IDNT: I1 to I5;
      CPU: C1 to C4, then M1, which reads flags bit 0 and the set of
      tags the framing pass found; PMEM: P1 to P3; DISK: K1, K2, then C4
      on the write generation, then K5 and K6; DEVS: V1). P3 and
      K2 bound the record count by the payload length, so every record
      lies inside the payload;
   3. the elements or records in file order: in an array section W1 on
      each element, then M2 for IMEM and DMEM; in PMEM, each frame
      record's R1, then P4 to P6; in DISK, each block record's R1, then
      K3 and K4; in DEVS, V2 at each block header, then V3 and V4 on
      the block's fields, and V2 again for any byte after the last block.

The C reader (`lm_load_state`) and the Ruby validator
(`tools/state-image`) apply the same rules and report the rule's
identifier.

**Samples.** Each rule names one or more rejected samples. A sample is
built from one of the valid base images, each change made by the test
harness from the layout file:

* **V**, complete: every section; IDNT for a base disk of 8 all-zero
  blocks, with the band partition `LOD1` at blocks 4-5, the microload
  partition `MCR1` at blocks 6-7, their digests and the base's those of
  that disk, the profile's PROM digest and IMEM's and DMEM's digests
  those of their payloads; flags 0; `vtime` 0, `next_tick` 16,667 and
  the other counts 0; two recorded nonzero frames
  (0 and 1) of a configured 4; two recorded blocks with write generation
  2 and a zero identifier; every pending item absent; the device record
  the device contract (S2.2a, S2.2b) gives for a machine after reset.
* **Vp**, partial: V with flags bit 0, IMEM and DMEM omitted (count 9)
  and frame 1 all zero.
* **Vt**: V with `icount` 7 and `vtime` 6, a `vtime` below `icount`. No
  sample is built from it; both readers accept it.

The C reader's samples run in a core initialised with 4 frames, the
host declaring V's base disk, and the host limit the absolute maximum.

Every sample but those of rules D and F has its END digest recomputed
after the change. A sample also changes any other field its rule does
not cover, so that it violates exactly one rule: for example, a sample
that sets an IMEM bit also updates IDNT's control-store digest. A framing sample
may break a second F rule, such as `length-past-end`, which also breaks
F11; it is reported under the first rule in the order above. Both
readers accept V, Vp and Vt; a sample passes only when a reader rejects it
with the sample's rule.

### 4.1 Framing

| Rule | A reader rejects | Samples |
|---|---|---|
| F1 | A supplied size below 32 bytes, or a header file size that differs from the supplied size | `short-header`: V's first 31 bytes. `size-mismatch`: V with the header's file size plus 8 |
| F2 | A header file size above the bound of section 2: the smaller of the host's limit and S(F, B) for the loading machine in the C reader, the absolute maximum in the Ruby validator. Checked after F1's 32-byte minimum and before its comparison | `size-over-max`: V with the header's file size set to the absolute maximum plus 8 (the file unchanged). `size-over-limit` (C reader): V presented with a host limit 8 below its size |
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

Rules W1 and R1 are one rule each over the layout file (section 3): W1
over every field of kind `value`, R1 over every field of kind
`reserved`. Their samples are generated from the file, one per field,
so a field missing from a reader's table fails its sample.

| Rule | A reader rejects | Samples |
|---|---|---|
| L1 | A fixed section (IDNT, CPU, AMEM, PDLB, MAPS, IMEM, DMEM) whose length is not the table's in section 2 | `length-<tag>`, one per fixed section: V with 8 zero bytes added to its payload and its length and the file size updated |
| L2 | A PMEM shorter than 16 bytes, a DISK shorter than 32 or a DEVS shorter than 8: the fixed part every later check of the section reads | `short-pmem`, `short-disk`, `short-devs`: V with the payload cut to 8, 24 and 4 bytes and the lengths updated |
| R1 | A nonzero byte in a field of kind `reserved` | `reserved-<field>`, one per field: V with the field set to 1 (in the last frame and block record) |
| W1 | A value with a bit set outside its `value` field's mask | `width-<field>`, one per field and per array: V with the lowest bit outside the mask set (bit 7 for `bits`, bit 0 for `intctl`); in an array, in the last element; the IMEM and DMEM samples also update IDNT's digest, and the `cs_address` and `cs_word` samples set `bits` bit 5 |
| I1 | A profile name other than `100` NUL-padded | `profile`: V with name `101` |
| I2 | Bytes per block other than 1,024 | `block-bytes`: V with 512 |
| I3 | Disk blocks 0 or above 421,000 | `disk-blocks-0`, `disk-blocks-over`: V with 0, 421,001 |
| I4 | A partition name that is not 1 to 4 printable ASCII characters NUL-padded, or whose first block plus length exceeds the disk blocks (summed in 64 bits) | `band-name-empty`: the band's name all NUL. `band-name-gap`: name `A\0B\0`. `microload-past-disk`: first block equal to the disk blocks, length 1. `band-wrap`: first block 2^32 - 1, length 2 |
| I5 | A PROM digest that is not the SHA-256 the profile pins (`sources.lock`) | `prom-digest`: V with one bit of the PROM digest flipped |
| C1 | `md_due` above 2 | `md-due-3`: V with `md_due` 3 |
| C2 | An absent pending item with a nonzero field (section 1.3) | `md-word-absent`: `md_word` 1 with `md_due` 0. `cs-address-absent`, `cs-word-absent`: `cs_address` 1, `cs_word` 1 with bit 5 clear |
| C3 | A `next_tick` that is 0, not a multiple of 16,667, or more than 16,667 above `vtime` (compared as `next_tick` - 16,667 > `vtime` after the first two checks, so nothing wraps) | `tick-zero`: 0. `tick-unaligned`: `vtime` 1, `next_tick` 16,668. `tick-ahead`: `vtime` 0, `next_tick` 33,334 |
| C4 | A `steps`, `icount`, `vtime`, `timer_due` or `events_delivered`, or a DISK write generation, at or above 2^63 (section 1.4) | `count-<field>`, one per field: V with the field 2^63 |
| M1 | An omitted IMEM or DMEM with flags bit 0 clear | `omit-imem-complete`, `omit-dmem-complete`: V without the section, count 10 and the file size updated |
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
| V1 | A record version other than the one the device contract defines, or a nonzero reserved word after it | `devs-version`: V with the version plus 1. `devs-reserved`: V with the reserved word 1 |
| V2 | A block missing, extra or out of order; a tag or byte length other than `devs`'s; any byte after the last block | `devs-block-order`: V with the first two blocks exchanged. `devs-block-length`: the first block's byte length plus 4. `devs-trailing`: 8 zero bytes after the last block, the lengths updated |
| V3 | A device field with a bit set outside its mask | `devs-mask-<tag>-<field>`, one per block and field whose mask is narrower than 32 bits: V with the lowest bit outside the mask set. `devs-mask-BUSI-xbus-line`: V with interrupt-status bit 14 set (3.8) |
| V4 | A device field that breaks its `devs_fields` rule, buffer lengths and indexes included | `devs-rule-<tag>-<field>`, one per block and rule: V with the field set as the rule's entry gives |

A reader does not reject a level-2 entry naming a page outside the
configured memory (3.4), or any value of Q, VMA, MD, LC (bit 0 may be
set in halfword mode after a change of byte mode), M-memory, A-memory,
the PDL buffer or physical memory: the machine can hold any of them, and
nothing uses them as a size or an unchecked address.

## 5. Loading and saving

**Before loading.** A host learns what an image needs before it reads
the image whole, with `lm_state_facts(prefix, size, limit)`. It reads
only the prefix the host passes, the first min(file length, 154,416)
bytes, which holds the header and every section up to PMEM's fixed part
in a complete image. It checks the rules whose fields it reads (F1 as a
prefix length other than min(header file size, 154,416), F2 against the
smaller of the limit and the absolute maximum, F3 to F10 for the
sections inside the prefix, L1, L2 for PMEM, R1 and W1 on the fields it
reads, I2, I3, P1 and P2), rejects with the rule's identifier, and
returns the header's file size, the configured frames, the disk blocks,
flags bit 0 and whether IMEM and DMEM are present. It reads IDNT to
DMEM, as present, whole, and PMEM's section header and 16-byte fixed
part, and nothing past them; any of these that does not lie inside the
prefix is F7. The facts are untrusted until `lm_load_state` has checked
the whole image; the host uses them only within the bounds those rules
give: it refuses a configured frame count other than its own (decision
O1) and reads at most the file size, which F2 has bounded.

**Loading.** `lm_load_state(core, image, size, limit, prom, imem, dmem)`
builds a machine from a freshly initialised core and the image, so a
build with a different structure layout reads the same image. The limit
is the host's bound of rule F2. Besides any reader rejection it refuses
the following. Every refusal is checked before anything is written: on
a refusal the core, the overlay's slot table and its buffer are
unchanged.

| Refusal | Samples |
|---|---|
| A PROM image whose size or SHA-256 is not the profile's (the check `lm_power_on` makes). By rule I5 it then also hashes to IDNT's digest | `prom-other`: V loaded with a PROM image one byte changed |
| A partial image with IMEM or DMEM omitted whose contents the caller does not supply, or supplies with a SHA-256 other than IDNT's | `imem-missing`, `dmem-missing`: Vp with no contents. `imem-other`, `dmem-other`: Vp with one word changed |
| A configured frame count other than the one `lm_init` bound (decision O1) | `frames-other`: V (4 frames) loaded into a core initialised with 8 |
| An image for another disk: IDNT's base-image digest or disk blocks differ from those the host declares for the attached base (the host interface, design.md 10.1 and 10.2, says how the host names its base; the core does not hash the disk on load) | `disk-other`: V loaded while the host declares another base-image digest |
| A nonzero overlay identifier other than the attached overlay's, or the same identifier at another write generation | `overlay-generation`: an image with identifier and generation g loaded against that overlay at g + 1 |
| A zero identifier with more recorded blocks than the attached overlay's capacity | `overlay-capacity`: V (2 blocks) loaded against an empty overlay of capacity 1 |
| A zero identifier while the attached overlay holds any block: its blocks would mix with the image's | `overlay-not-empty`: V loaded against an overlay holding one block |

These are load tests of the C core only; the Ruby validator has no PROM,
disk, overlay or configuration to compare.

A load increments the fetch source's generation (engine 3.6). The image
is the machine as of its last completed step: the next `lm_run` executes
the step `upc` and the pending group describe. A load accepts an image
in either time mode, and the machine continues from the image's `vtime`
(engine 9.2, decision O2).

**Saving.** `lm_save_state` refuses a machine stopped `FAULT` or
`UNIMPLEMENTED` (decision O4). A machine stopped `FAULT` is not known
to be whole, and one stopped `UNIMPLEMENTED` has reached hardware the
engine does not model, possibly with an access dropped (machine
contract 8.12). The image does not hold the stop, so a saved image
would bring either back as runnable. A
diagnostic dump is a separate tool.

The fork's export (engine 7.5) writes the same sections from the
reference's own structures. It does not flush the PDL buffer into
memory, and it never writes a partial image; a builder restricts an
export to a fixture (engine 7.4) by setting flags bit 0, dropping
unrecorded frames and blocks, and dropping IMEM or DMEM only when
IDNT's digest for it is that of the committed `MCR1` contents. A fixture
builder that needs a run reproducible from its inputs takes its export
from a deterministic run itself; the image does not say.

## 6. What the image does not hold

None of the following is machine state, and none is in an image:

* the fetch source's generation and its current control-store digest
  (engine 3.6); a load increments the one and recomputes the other on
  demand;
* any installed compiled module;
* the slice budget and the stop record; whether the machine halted is
  state (`bits` bit 2), the report of the stop that ended a slice is
  not;
* input the host has queued and no device has taken; the host keeps its
  queue across a checkpoint and loses it with the session (engine 8.2);
* the host's monotonic time origin in interactive mode, and the time
  mode itself: a loaded machine's `vtime` continues from the image's
  value (engine 9.2);
* the PROM image, the base disk and, with a nonzero identifier, the
  overlay's blocks, which the load is given and IDNT and DISK identify;
* T0's measurement structure: the H12, H14 and H18 counters and the H18
  write marks (engine 6.1). No step's result depends on it, and a load
  clears it (decision O3).

## 7. Tests

Each passing case is paired with a seeded failure that proves the code
under test ran.

| Test | Passes when | Seeded failure it must catch |
|---|---|---|
| Base images | Both readers accept V, Vp and Vt | A reader that rejects a partial image's all-zero frame (P6 applied to Vp); a reader that rejects a `vtime` below `icount` |
| Reader rules | Every sample of section 4 is rejected by both readers with its rule (`make check-seeded`) | Each rule's check removed in turn from either reader: that rule's sample is accepted or reported under another rule |
| Layout coverage | The generator accepts the layout file, and its tables equal this document's | A layout file with one CPU byte in no field, and one with two fields overlapping: the generator fails |
| Facts | `lm_state_facts` on V's and Vp's prefixes returns their configured frames, disk blocks, flags and present sections, and rejects `size-over-max`, `size-over-limit`, `frames-0` and `disk-blocks-0` with their rules | A facts reader that skips P2: `frames-0` is accepted |
| Load refusals | Every sample of section 5 is refused, and the core and overlay are byte-identical before and after | Each refusal removed in turn from `lm_load_state`; and a loader that writes the recorded blocks before checking the overlay's capacity, caught by the before-and-after comparison |
| Save after a terminal stop | `lm_save_state` refuses a machine stopped `FAULT` and one stopped `UNIMPLEMENTED`, and saves one stopped `HALT` | Either refusal removed: the save succeeds |
| Round trip | An image read and written again is byte-identical, for V, Vp and an image taken with every pending item present | A writer that writes `md_word` as 0 |
| Resume after any step | Run T0 n steps, save, load into a fresh core, run m more: the image equals the one from n + m steps without the load, for n at each pending item's step in the H17 and H18 microprograms, the PROM's exit included | A loader that drops the pending control-store write; a loader that drops the pending PROM-disable change |
| Boot signal across a PROM-disable change | A boot signal raised between a write that disables the PROM and the next step, and one raised while the PROM is disabled: the image saved after the signal holds bit 6 as the value the next fetch would have used (0, then 1), the next step is inhibited, and the step after it executes PROM location 0 | A reset that leaves the mode register's bit 5 set, so location 0 comes from the control store; a reset that clears bit 6, so the inhibited step's fetch changes source |
| Digest encoding | The control-store digest of IMEM equals the digest the fetch source computes for the loaded words | A fetch source that hashes words big-endian |
| Fuzz | The libFuzzer target on the C reader runs under ASan and UBSan, its inputs bounded well below the maximum image; F2 is covered by its samples | Not seeded: a sanitizer report is a failure |

## 8. Decisions

* **O1. Configured memory on load.** A load refuses an image whose
  configured frame count differs from the count `lm_init` bound. The
  host allocates memory from its configuration, and a load that changed
  the count would make that allocation depend on untrusted input. A host
  that wants the image's count reads it first with `lm_state_facts`.
* **O2. Time mode on load.** Both run modes load images taken in either
  mode and continue from the image's `vtime`, so the image records no
  time mode. A fixture builder that needs a deterministic origin
  ensures it itself.
* **O3. The H18 write marks.** They feed only the H18 count, and the
  reference does not hold them. They belong to T0's measurement
  structure with the H12 and H14 counters, outside the machine structure
  and the image (engine 6.1); a load that clears them can miss at most
  one read in the H18 count.
* **O4. Saving after a terminal stop.** `lm_save_state` refuses a
  machine stopped `FAULT` or `UNIMPLEMENTED`, so no image brings it back
  as runnable.
