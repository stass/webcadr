# Device contract: disk, keyboard, clock, display, mouse and Chaosnet

Describes the retired macroinstruction runtime; design.md references are to design.md at 52fa4de.

This contract fixes what the guest sees of the devices of design.md
section 11.3 that a boot to the Listener and a typed session need: the
disk primitive `%DISK-OP` and the transfer it shares with the pager
(plan S3.9), the keyboard as the interrupt microcode buffers it, the
microsecond clock and the 60 Hz tick, the TV framebuffer with its
control register and headless dump (plan S3.12), the beeper, the
mouse registers and the Chaosnet interface (section 13). For each device register it gives the address, what a
read and a write do, their side effects and whether a read is pure in
the sense of `lm_device_reads_t` (`include/lm/mem.h`). It is written for
the implementer of the runtime's device models, who works from it and
the profile tables alone.

Citations name files of the System 100 release by path and line:
`uc-disk` is `sys/ucadr/uc-disk.lisp`, `uc-interrupt`
`sys/ucadr/uc-interrupt.lisp`, `uc-cadr` `sys/ucadr/uc-cadr.lisp`,
`uc-parameters` `sys/ucadr/uc-parameters.lisp`, `uc-array`
`sys/ucadr/uc-array.lisp`, `uc-hacks` `sys/ucadr/uc-hacks.lisp`,
`uc-track-mouse` `sys/ucadr/uc-track-mouse.lisp`, `qcom`
`sys/cold/qcom.lisp`, `disk` `sys/io/disk.lisp`, `cold`
`sys/window/cold.lisp`, `shwarm` `sys/window/shwarm.lisp`, `mouse`
`sys/window/mouse.lisp`, `time` `sys/io1/time.lisp`. Facts about the
reference simulator name the usim fork's file (`docs/reference.md`).
Numbers are octal unless marked decimal; bit positions are decimal, bit 0
the least significant. State fields are those of
`docs/state-contract.md` section 6.1.

What the browser host supplies (design 11.2: the disk's base image and
overlay storage, display posting, input capture) is out of scope beyond
the interfaces of section 9.

## 1. Where devices live

The guest reaches devices through two windows of the 25-bit address
space (`layout.json` `address_windows`, `io.json` `windows`; design
4.3, 4.4), each also reached in its 24-bit form with bit 24 clear:

| Window | 25-bit first | 24-bit first | Words | Slot |
|---|---|---|---|---|
| X-bus I/O | 177000000 | 77000000 | 400000 | `LM_WINDOW_IO_SPACE` |
| Unibus | 177400000 | 77400000 | 400000 | `LM_WINDOW_UNIBUS` |

An X-bus register at X-bus word offset o is the window's first address
plus o. A Unibus register at byte address u (the addresses the sources
and this document write, such as 764120) is the Unibus window's first
address plus u/2 (`io.json` `windows.unibus.byte_address`; cold 585).
The funnel routes either form to the window's handler with the 25-bit
address (`include/lm/mem.h`). `%XBUS-READ`, `%UNIBUS-READ` and their
writes reach the same handlers through the same routing (uc-cadr
122-167); their catalog rows are section 21.4 of the instruction contract.

The runtime installs one handler per window. The X-bus handler's reads
are pure (every X-bus read it serves returns a word and changes
nothing), so it is installed `LM_DEVICE_READS_PURE`; the Unibus
handler's are not (a keyboard data read clears the ready flag, a clock
read advances virtual time), so it is installed
`LM_DEVICE_READS_MAY_ACT` and a typed write through it stops
`LM_MEM_UNSUPPORTED`, which no System 100 path does.

Every address of either window that the tables below do not list stops
the access `LM_MEM_DEVICE_ERROR`, the report naming the window, the
25-bit address and whether it was a read or a write. Nothing in the
observed boot and session touches such an address (E12); the reference
answers some of them with a warning and zero, which is not a contract.

### 1.1 X-bus register map

| X-bus offset | 25-bit address | Register | Read | Write | Pure read |
|---|---|---|---|---|---|
| 0-55107 | 177000000-177055107 | TV framebuffer, 963 lines of 24 words (section 6) | the stored word | stores the exact word | yes |
| 55110-77777 | 177055110-177077777 | TV memory past the displayed lines | the stored word | stores the exact word | yes |
| 377760 | 177377760 | TV control register (section 6.2) | the register | stores bits 0-3, see 6.2 | yes |
| 377761-377763 | 177377761-177377763 | TV sync RAM data, pointer, vertical spacing | stop | stop | - |
| 377770-377773 | 177377770-177377773 | second disk controller, units 10-17 | stop | stop | - |
| 377774-377777 | 177377774-177377777 | disk controller (section 2.6) | stop | stop | - |

The TV memory is 100000 words (Xbus physical 17000000-17077777 in the
reference, E12), all zero at power-on; the framebuffer is its first
55110 words. The register addresses are `io.json` `devices`
`TV-REGS-ADDRESS-BASE` (offset 377760, uc-cadr 27) and
`DISK-REGS-ADDRESS-BASE` (offset 377774, uc-cadr 20); the second
controller is at the first's address less 4 (disk 479-492, E5).

### 1.2 Unibus register map

| Unibus | 25-bit address | Register | Read | Write | Pure read |
|---|---|---|---|---|---|
| 764100 | 177772040 | keyboard data, low 16 bits | stop | stop | no |
| 764102 | 177772041 | keyboard data, high 16 bits | stop | stop | no |
| 764104 | 177772042 | mouse register 1: Y and buttons (section 7) | the register | stop | no |
| 764106 | 177772043 | mouse register 2: X | the register | stop | no |
| 764110 | 177772044 | beeper (section 5.3) | stop | a click, no guest-visible effect | - |
| 764112 | 177772045 | IOB control and status (section 3.1) | stop | 4 or 5 stored, else stop | - |
| 764120 | 177772050 | microsecond clock, low 16 bits, latches all 32 (section 5.1) | bits 0-15 of `vtime`, which it latches | stop | no |
| 764122 | 177772051 | microsecond clock, high 16 bits | bits 16-31 of the latch; stop while the latch is unknown (section 8) | stop | no |
| 764124 | 177772052 | 60-cycle counter (read), interval timer (write) | stop | stop | - |
| 764140-764156 | 177772060-177772067 | Chaosnet interface (section 13.3) | per register | per register | per register |
| 766040, 766042 | 177773020, 177773021 | bus interface interrupt status and clear | stop | stop | - |

The addresses are `io.json` `devices` (uc-cadr 19-43) and
`keyboard_channel` (cold 557, 561). A Unibus register holds 16 bits:
a read returns them in bits 0-15 of the word with bits 16-31 zero, and
a write takes bits 0-15 (the bus is 16 bits wide; the reference's IOB
returns a 16-bit value). "Stop" in a read or write column means
`LM_MEM_DEVICE_ERROR` as above: the keyboard data registers and the bus
interface registers are read only by the interrupt microcode, which the
runtime performs itself (section 3), and Lisp never touches them (E12).

## 2. The disk

### 2.1 How the guest reaches the disk

System 100 reaches the disk through one primitive and one microcode
path, never through the first controller's registers (E5):

* `%DISK-OP` (misc 666, decimal 438; defmic 322; `XDSKOP`, uc-disk
  355-401), which `DISK-RUN-1` executes for units 0-7 (disk 475-478)
  with a request block (RQB) the Lisp code builds and wires;
* the page swap (`DISK-SWAP-HANDLER`, uc-disk 8-29), which the pager
  runs; its contract is the pager contract (plan S3.2), and it uses
  the transfer of section 2.4.

Lisp drives the second controller (units 10-17) through `%XBUS-READ`
and `%BLT` to its registers (disk 479-492). It is not modelled: those
accesses stop (section 1.1), as the reference cannot answer them.

### 2.2 The request block

The RQB is an `ART-16B` array with a leader (`GET-DISK-RQB`,
`MAKE-DISK-RQB`, disk 175-240). `%DISK-OP` finds its data origin as
`GAHDR` does (uc-array 790-821): the argument must have data type
`DTP-ARRAY-POINTER` or `DTP-STACK-GROUP`; the header word at its
address is read by `LM_KIND_TRANSPORT_HEADER` and must be
`DTP-ARRAY-HEADER`; the origin is the header's address (after any
forward) plus the header's number of dimensions, plus 1 more for rank
0, plus 1 more when the long-length flag is set. A displaced RQB is not
special-cased: the words at that origin are taken as the request. The
request is the first 8 words at the origin, each holding two halfwords
(element 2k in bits 0-15, 2k+1 in bits 16-31), named by `DISK-RQ-HWDS`
(qcom 1134-1151):

| Word | Halfwords | Content | Written by |
|---|---|---|---|
| 0 | `%DISK-RQ-DONE-FLAG`, `-HIGH` | 0 when entered; completion word (2.5) | Lisp; `%DISK-OP` |
| 1 | `%DISK-RQ-COMMAND`, `-HIGH` | command word (2.3) | Lisp |
| 2 | `%DISK-RQ-CCW-LIST-POINTER-LOW`, `-HIGH` | CLP: physical word address of the CCW list | Lisp (`WIRE-DISK-RQB`, disk 280-312) |
| 3 | `%DISK-RQ-SURFACE-SECTOR`, `%DISK-RQ-UNIT-CYLINDER` | disk address (2.3) | Lisp (`DISK-RUN`, disk 369-412) |
| 4 | `%DISK-RQ-STATUS-LOW`, `-HIGH` | status | `%DISK-OP` |
| 5 | `%DISK-RQ-MEM-ADDRESS-LOW`, `-HIGH` | last physical memory address referenced | `%DISK-OP` |
| 6 | `%DISK-RQ-FINAL-SURFACE-SECTOR`, `-UNIT-CYLINDER` | final disk address | `%DISK-OP` |
| 7 | `%DISK-RQ-ECC-POSITION`, `-PATTERN` | ECC | `%DISK-OP` |
| 8 on | `%DISK-RQ-CCW-LIST` | the CCW list Lisp builds, customarily | Lisp |

`%DISK-OP` reads words 1-3 and writes words 4-7 and 0 with raw reads and
writes (uc-disk 361-398); the CCW list is read by physical address, not
through the RQB (section 2.4).

### 2.3 Command, disk address and CCW words

**Command word** (`DISK-HARDWARE-VALUES`, qcom 1153-1200; uc-cadr
22-25). Bits 0-3 select the operation; bit 11 is the done-interrupt
enable, which in `%DISK-OP` also selects the microcode's error recovery
(uc-disk 351-353, 378-381); bits 4-7 select recovery features and bit
10 the attention interrupt, neither of which changes an error-free
transfer.

| Bits 0-3 | Operation | Runtime |
|---|---|---|
| 0 | read | transfer, block store to memory |
| 10 | read-compare | transfer, compare block store with memory |
| 11 | write | transfer, memory to block store |
| any other (read-all 2, seek 4, at-ease or recalibrate 5, offset clear 6, write-all 13, reset 16, ...) | | stop `UNIMPLEMENTED` naming the command |

**Disk address** (uc-parameters 987-991, `DA-*`): bits 0-7 sector
(block within the track), 8-15 head, 16-27 cylinder, 28-30 unit. With
the drive's geometry from the disk label (words 2-4: cylinders, heads,
blocks per track; `disk.json` `geometry` and label fields), the block
number is (cylinder x heads + head) x blocks per track + sector. The
release disk is a Trident T-300: 815 cylinders, 19 heads, 17 blocks
per track, 263245 blocks of 1024 bytes (decimal; `lm label`).

**CCW** (`WIRE-DISK-RQB`, disk 299-311; `START-DISK-N-PAGES`, uc-disk
89-100): one 32-bit word per page. Bits 8-23 are the physical page
frame (the physical word address of the page is the word AND
77777400); bit 0 set means another CCW follows at the next physical
word; the other bits are ignored. A page is 400 words, one block.

### 2.4 The transfer

`lm_disk_transfer` (section 9) performs one controller command started
with command c, CLP p and disk address a, as the reference completes it
at once (E5; usim `disk-controller.c` `perform_xfer`). Checks come
first, in this order, and each stops the run before any word or block
changes:

0. The geometry is the label's as the disk reader validates it (one of
   the pack types, blocks per cylinder = heads x blocks per track;
   `src/image/disk.c`, `lm_disk_label_t`); block numbers are computed
   in 64-bit arithmetic.
1. Bits 0-3 of c are 0, 10 or 11, else `UNIMPLEMENTED` (above).
2. The unit (bits 28-30 of a) is 0, else `UNIMPLEMENTED` naming it:
   only unit 0 is configured.
3. Cylinder, head and sector are below the label's counts, else
   `UNIMPLEMENTED` naming the address: the reference reports a seek
   error, and the microcode's retry and recalibrate path for it is not
   specified here.

Then, for i = 0, 1, ...: the CCW is the physical word p + i; its page
is moved between memory and block b (the block of a, plus i, advancing
sector, then head, then cylinder as the reference's
`disk_unit_seek_next_lba` does); the transfer ends after the first CCW
whose bit 0 is clear. A list of more than 177777 CCWs (65535
decimal) stops `UNIMPLEMENTED` before CCW 200000: the reference's CCW
offset is 16 bits wide and wraps. Before each CCW the runtime checks,
and stops without moving that page:

* p + i inside the configured store, and the CCW's page inside it,
  else `FAULT` naming the physical address (the reference sets the
  nonexistent-memory status bit, which the microcode treats as fatal,
  uc-disk 198-205);
* b below the disk's block count, else `UNIMPLEMENTED` as check 3;
* for a partial image, b present, else `FAULT` naming the block
  (state contract 6.2), for reads and writes alike;
* a host block-store failure stops `FAULT` naming the block. The
  runtime never fabricates an error status.

A stop in the middle leaves the pages and blocks moved before it moved:
the machine is stopped and is not compared further.

The moves are physical: they go through `lm_mem_read_phys` and
`lm_mem_write_phys`, never through translation, so a transfer reaches
the frames the CCWs name whatever is mapped there. A block's 1024 bytes
are the page's 400 words in order, each word little-endian (the band
format's word order, `docs/band-format.md`). A read writes the 400
words of the page; a read-compare reads them and compares; a write
reads them and writes the block.

**Recording.** Each block a write stores advances the disk's write
generation by one and makes the block one of the blocks the state image
records (design 10.3, DISK section; state contract 6.2). A read takes
the block as last written, or the base image's block when none was.
A read-compare changes nothing. Transfers charge no virtual time
(design 11.2); the slice budget is charged one unit per block, which no
guest state shows. Before each page moves, the transfer of `%DISK-OP`
charges one work unit (instruction contract 3.2, `lm_mem_charge`); a
refusal stops the transfer there, the pages already moved staying
moved, as at any stop of this section.

**Result.** After the last CCW the controller's four read registers
hold, as the reference leaves them:

| Result | Value |
|---|---|
| status | 11: bit 0 (ready) and bit 3 (interrupt request); plus bit 22 (`%%DISK-STATUS-HIGH-READ-COMPARE-DIFFERENCE`) when a read-compare found any word different |
| memory address | the physical address of the last word of the last page moved, (CCW AND 77777400) + 377 |
| final address | the disk address of the last block moved, built from its parts: unit x 2^28 + cylinder x 2^16 + head x 2^8 + sector (decimal powers), so bit 31 and any other bits of a outside the four fields are 0 |
| ECC | 0 |

Provisional: bit 3. The reference's interrupt request is sticky: set
by the completion of any transfer whose command enabled the done
interrupt and cleared only by a controller reset, which System 100
never issues. Every swap enables it (uc-disk 111-112) and so does the
boot's default `%DISK-OP` command (`LET-MICROCODE-HANDLE-DISK-ERRORS`,
disk 61), so after the boot's first transfer the reference reports bit
3 set for every transfer; the runtime reports it set always. The
lockstep over the boot's first `%DISK-OP` closes it; if the reference
shows it clear there, the runtime keeps a sticky flag set by the first
interrupt-enabled transfer. Provisional too: the attention bits 1 and
2 of the status are taken as clear. The reference sets them after a seek or recalibrate, which no
observed boot issues through `%DISK-OP`; the lockstep over the boot's
four `%DISK-OP`s compares the RQB words and closes it. If it shows them
set, the runtime keeps a unit-attention flag set by the commands that
set it in the reference.

### 2.5 `%DISK-OP`

Argument: the RQB, popped. Value: NIL, delivered by the misc
destination (`docs/instruction-contract.md` section 6). Order:

1. Pop the argument; find the origin as in 2.2. An argument of another
   data type traps `ARGTYP ARRAY` with the argument in M-A, restartable
   at `GAHDR` with a replacement (uc-array 790-795; the continuation is
   the misc contract's). A header word that is not `DTP-ARRAY-HEADER`
   halts (uc-array 804, `ILLOP`). A transport stop on the header read
   is the access kind's.
2. Raw-read words 1, 2 and 3 at the origin: command c, CLP p, disk
   address a. A page fault on any of them goes to the pager. If
   resolving it needs any disk transfer (a swap-in, a swap-out to free
   a frame, prepaging), the run stops with a halt report naming
   `XDSKOP` before the pager acts: the microcode halts at the end of
   the operation once any pager transfer ran inside it (uc-disk 399;
   both pager starts clear `A-DISK-RESERVED-FOR-USER`, uc-disk 63,
   101). The reference halts later, after the transfer and the RQB
   writes; both are a halt, and the runtime's is taken first. A fault
   resolved without a disk transfer (a map reload) continues.
3. Run the transfer of 2.4 with c, p, a.
4. Write the run light: a raw write of 0 to the virtual address in
   the pointer field of `A-DISK-RUN-LIGHT` (Lisp-visible `%DISK-RUN-LIGHT`; uc-disk
   126-127, 157-158). The microcode writes all ones there before the
   transfer and 0 after; no boundary sees the ones.
5. Raw-write words 4, 5, 6 and 7 at the origin: status, memory address,
   final address, ECC (uc-disk 383-394).
6. Raw-write word 0: 37777700000, the retry count (0) in bits 0-14
   with bits 15-31 set (uc-disk 396-398). Lisp tests only that the
   word is nonzero (disk 477).
7. Deliver NIL.

Page faults at steps 4, 5 and 6 are handled as at step 2, and so is
the read of a long array's length word in step 1 (uc-array 819-822). A stop in step
2 or 3 leaves the RQB unchanged; a stop in steps 5-6 leaves the words
before it written.

The microcode's other effects are not modelled, as the state contract
classifies them: the `A-DISK-*` transfer words and
`A-DISK-IDLE-TIME` (state contract 1.2, rows 313-354), the read-compare
the microcode issues after a transfer when `%DISK-SWITCHES` asks for
one with bit 11 set (uc-disk 149-155: it re-reads the blocks just
moved and, with a store that cannot err, changes none of the results
above), and the retry and error-log paths, which an error-free store
never enters.

### 2.6 The controller registers

For reference only, since no guest access reaches them (section 1.1):
offset 377774 is the command register (write) and status (read), 377775
the CLP (write) and memory address (read), 377776 the disk address
(write) and final address (read), 377777 start (write) and ECC (read)
(uc-disk 114-128, 164-179; usim `disk_controller_read`, `_write`).
Completion raises the X-bus interrupt with status bit 3 when bit 11 of
the command is set (uc-interrupt 328-331). The runtime performs the
transfer and its completion within the operation that starts it, so it
has no pending disk interrupt and no busy state.

### 2.7 Worked example

Read the first block of `LOD2` (block 91053 decimal, `lm label`) into
physical page frame 247 (physical word 123400) with the RQB's data
origin at virtual 4000000 and its CCW list at physical 2345010:

* geometry 323 blocks per cylinder, 17 per track (decimal): cylinder
  91053 / 323 = 281 (431 octal) rest 290, head 290 / 17 = 17 (21
  octal), sector 1; disk address a = 431 x 200000 + 21 x 400 + 1 =
  106210401.
* RQB word 1 = 4000 (read, bit 11 set), word 2 = 2345010, word 3 =
  106210401; physical word 2345010 = 123400 (frame 247, chain bit
  clear).
* After `%DISK-OP`: physical words 123400-123777 hold the block's 1024
  bytes as 400 little-endian words; word 4 = 11, word 5 = 123777, word
  6 = 106210401, word 7 = 0, word 0 = 37777700000; the write
  generation is unchanged; NIL is delivered.

With command 4011 (write) instead, the block becomes the page's words,
the write generation rises by 1 and the image records block 91053.

## 3. The keyboard

### 3.1 Path

The keyboard is a microcode-buffered device (design 11.3; `io.json`
`e12`, confirmed by E12): the Unibus interrupt microcode reads each key
code from the keyboard registers and stores it in a wired buffer that
Lisp reads; Lisp never reads the keyboard registers. The runtime
performs that microcode's effect at a boundary instead of modelling the
registers.

Lisp sets the path up at boot (`INITIALIZE-WIRED-KBD-BUFFER`, cold
546-569; `io.json` `keyboard_channel`): a channel at virtual 500 whose
words (`UNIBUS-CHANNEL-QS`, qcom 1213-1230; offset k is word 500 + k)
give vector 260, CSR address 764112, CSR bits 40 with
`%%UNIBUS-CSR-TWO-DATA-REGISTERS` and `%%UNIBUS-CSR-SB-ENABLE`, data
address 764100, a buffer from 200 to 400 (exclusive), and in and out
pointers at 200; it stores 500 in `%SYS-COM-UNIBUS-INTERRUPT-LIST` and
writes 4 to the IOB CSR (`SET-MOUSE-MODE`, cold 571-578; observed at
instruction 2,666 decimal, E12).

**IOB CSR writes.** A write of 4 (keyboard interrupt enable, local
mouse) or 5 (mouse via keyboard) stores the value; any other value
stops `UNIMPLEMENTED`. Bit 2 of the stored value enables keyboard
delivery. Reads stop (Lisp never reads it, E12). The stored value is
device state (section 8).

### 3.2 Delivering a key

A keyboard event carries a 32-bit code (`docs/reference.md`, event log
`key`; a log code is 24 bits, so bits 24-31 are 0). An event is
deliverable at a boundary when it is due (its count is at most
`icount`, lockstep.md 4), the stored IOB CSR has bit 2 set, and the
channel list is set up (`%SYS-COM-UNIBUS-INTERRUPT-LIST` nonzero). An
event that is due but not deliverable waits, and later events wait
behind it, as in the reference ("an event waits at or after its count
until its device can take it").

Delivery does what `INTR` does for System 100's keyboard channel
(uc-interrupt 56-189), reading and writing the wired channel and buffer words with raw
virtual accesses of whole words:

1. Find the channel: from the list head, follow `%UNIBUS-CHANNEL-LINK`
   words (pointer field) until a channel whose
   `%UNIBUS-CHANNEL-VECTOR-ADDRESS` equals 260. Reaching a link of 0
   first halts (uc-interrupt 84, `ILLOP`). A walk that visits more
   than 100 channels stops `FAULT` (a bound on untrusted memory;
   System 100 has one channel).
2. Check the channel is the keyboard as System 100 sets it up, else
   stop `UNIMPLEMENTED` naming the word: the pointer field of
   `%UNIBUS-CHANNEL-CSR-ADDRESS` is 77772045 (764112) and of
   `%UNIBUS-CHANNEL-DATA-ADDRESS` 77772040 (764100); the
   `%UNIBUS-CHANNEL-CSR-BITS` word has bit 5 (keyboard ready, 40) set,
   and bits 16 (`%%UNIBUS-CSR-OUTPUT`), 20 (`-SET-BITS-P`) and 21
   (`-CLEAR-BITS-P`) clear. The microcode reads the CSR at the CSR
   address and walks on when (CSR AND CSR-BITS) is 0 (uc-interrupt
   88-99), tests output in the CSR-BITS word (118-119), and tests
   bit 18 (`%%UNIBUS-CSR-TWO-DATA-REGISTERS`) in the data-address word
   (120-121), which 77772040 has set, so it reads the high register at
   the data address plus 1 and the low at the data address. The
   checks stop where another channel layout would take a path this
   section does not specify (clear and set bits, output, one register,
   timestamps, uc-interrupt 101-110, 130-135, 162-176): a policy, since
   the timestamp bit alone is ignored on the two-register path.
3. Let i be the whole `%UNIBUS-CHANNEL-BUFFER-IN-PTR` word.
   Raw-write the code, as the exact 32-bit word, at the address in
   i's pointer field (uc-interrupt 111-137: high register in bits
   16-31, low in 0-15).
4. Let e be the `%UNIBUS-CHANNEL-BUFFER-END` word. i' = i + 1, a
   32-bit sum. If bit
   19 (`%%UNIBUS-CSR-SB-ENABLE`) of e is set and bit 1 (`M-SBS-UNIBUS`)
   of `%SEQUENCE-BREAK-SOURCE-ENABLE` (M 34; uc-parameters 544-552) is
   set, set `sb_request` (uc-interrupt 142-146). Note that the bit is
   tested in the buffer-end word, not in the CSR bits word where
   System 100 sets it (cold 560, 565 comments it out), so a key does
   not request a sequence break in System 100.
5. Let e' be e's pointer field when step 4 found bit 19 of e set
   and `M-SBS-UNIBUS` set, and the whole word e otherwise (the
   microcode masks e only on that path, uc-interrupt 143-145). Unless
   e' is greater than i' (a signed 32-bit comparison), i' = the whole
   `%UNIBUS-CHANNEL-BUFFER-START` word (uc-interrupt 148-152).
6. If i' equals the whole `%UNIBUS-CHANNEL-BUFFER-OUT-PTR` word, the
   buffer is full: the in-pointer is not changed and the code is lost,
   as in the reference (uc-interrupt 153-156). Otherwise raw-write i'
   as the in-pointer word (uc-interrupt 157-160). System 100's channel
   words have zero tag bits (cold 550-567 stores pointer fields into
   zeroed words), so these whole-word operations act on the pointers.
7. Count the event delivered (`events_delivered`).

All reads and writes in 1-6 are raw accesses of the wired channel and
buffer words. A page fault on one of them that the pager resolves
without a disk transfer (a map reload) continues; one that needs a
transfer stops `FAULT` naming the address, as the interrupt microcode
may not swap (uc-interrupt 43-46). Any other funnel status on one of
them, the work budget's `LM_MEM_WORK_LIMIT` and the service limit's
`LM_MEM_SERVICE_LIMIT` of instruction contract 3.2 included, stops the
delivery: `lm_kbd_deliver` returns `LM_DELIVERY_STOPPED` with the
stop reported as an event delivery's (3.2), and the words already
written stay.
The interrupt-status and clear writes the microcode makes
(uc-interrupt 177-183) have no runtime counterpart.

Translating key names and text (`N key NAME`, `N type TEXT`) into codes
is the event source's job, from a project-owned Space Cadet key table;
the device takes codes only. Whether a `type` line counts as one event
or one per key is the event source's rule (lockstep.md 4).

Provisional: that the reference takes the keyboard interrupt before
the first instruction after the boundary at which it delivers the
code, so that the buffer words at that boundary already hold it. usim
delivers inputs "just before a macroinstruction is dispatched"
(`docs/reference.md`) and the interrupt is taken at the dispatch's
first memory cycle; the lockstep over a replayed `type` log compares
the buffer and closes it. If the reference takes it later, the runtime
delivers at the boundary after.

### 3.3 Worked example

Channel at 500, buffer 200-400, in = out = 200, `%SEQUENCE-BREAK-
SOURCE-ENABLE` = 0, IOB CSR 4. Event `1000 key 15`: at the first
boundary with `icount` >= 1000, word 200 becomes 15, the in-pointer
becomes 201, `sb_request` is unchanged, `events_delivered` rises by
1. With in = 377 and out = 200, the code is written at 377; the next
in-pointer wraps to 200, which equals out, so the in-pointer stays 377
and the code is lost.

## 4. Events and the 60 Hz tick

At each boundary, after the instruction is counted and virtual time
advanced (lockstep.md 4), the runtime delivers in this order: the 60 Hz
tick, if due; then events from the log, in log order, while the next
one is due and deliverable, at most one key per boundary (a key or
`chaos` event that cannot be taken, or a second key, stops the delivery, and later events
wait behind it; section 13.6); then the Chaosnet interrupt service, if
its request holds (13.4).
Each of these steps (the tick, each delivery, the service) is a unit
of work of instruction contract 3.2: it starts with
a unit opened, its guest accesses add to its own work count,
and a funnel status inside it, the work and service limits included,
stops it with a report naming the step (tick, event delivery,
Chaosnet service). A stop ends the boundary's work; the steps after it
do not run.
Provisional: one per boundary and the order tick before
key are the runtime's; the reference delivers one input per dispatch
and the lockstep over a typed session with a tick between keys closes
both.

**The tick** is due when `vtime` reaches `next_tick` (state contract
6.1). Several due at one boundary count as one tick (the reference's
adapter signals the TV once, `docs/reference.md`), and `next_tick`
becomes the next multiple of 16667 (decimal) above `vtime`. The tick
raises the frame interrupt only when bit 3 (interrupt enable) of the
stored TV control register is set, as the reference does (usim `tv.c`
`tv_assert_interrupt`; E12); while the register is unknown (section 8)
the tick stops `UNIMPLEMENTED` naming the missing device record. No System 100 code sets bit 3 (shwarm
51-77 changes bit 2 only), so in a System 100 boot and session the
tick only advances `next_tick`, and the 60-cycle handler never runs.
When bit 3 is set, the tick runs the handler (uc-interrupt 307-327) as
follows; its request bit, which the handler clears, is never seen set
by the guest:

1. If `A-CHAOS-TRANSMIT-ABORTED`, as a signed 32-bit word, is negative,
   the handler calls `CHAOS-WAKEUP` and sets it to 1 (uc-interrupt
   314-317). The word is hidden Chaosnet device state (state
   contract 1.2), which is 0 by construction (section 13.2: no
   transmission aborts), so this step does nothing.
2. `A-DISK-IDLE-TIME` counts up: not modelled (state contract 1.2).
3. `TRACK-MOUSE` (uc-interrupt 320; section 7.2).
4. The clock countdown (uc-interrupt 322-327), on full 32-bit words with
   a signed comparison: if `tv_clock_counter` > 0, decrement it;
   otherwise set it to `%TV-CLOCK-RATE` - 1 and, if bit 3
   (`M-SBS-CLOCK`) of `%SEQUENCE-BREAK-SOURCE-ENABLE` is set, set
   `sb_request`.

Provisional: that the CADR, like the reference, raises no frame
interrupt without control bit 3 (E12 open; closed by the CADR TV
schematics or hardware documentation). If it raises it regardless,
the tick runs the handler whatever bit 3 says, `TRACK-MOUSE` (section
7.2) needs its contract, and lockstep with the reference ends at the
first tick.

The interval timer is never written in a boot and session (E12); a
write to 764124 stops `UNIMPLEMENTED` (design 11.1), so `timer_due`
stays 0 and is never due.

## 5. Clock and beeper

### 5.1 The microsecond clock

With deterministic time, a read of 764120 returns `vtime` modulo 2^16
(decimal) in bits 0-15, latches `vtime` modulo 2^32 for 764122, and
then advances `vtime` by one (design 11.1; `docs/reference.md`). A read
of 764122 returns bits 16-31 of the last latched value and changes
nothing; before any latch it returns 0, and while the latch is unknown
(section 8) it stops `UNIMPLEMENTED` naming the missing device record.
Lisp reads low then high
(`MICROSECOND-TIME`, `FIXNUM-MICROSECOND-TIME`, time 25-45); so does
the microcode (`READ-MICROSECOND-CLOCK`, uc-cadr 215-224;
`READ-USEC-TIME`, 241-251). Every read latches, the microcode's
included: the swap's two reads, each read of `%BEEP` (5.3) and
`READ-USEC-TIME` set the latch as a read of 764120 does.

The clock device owns the one clock read, `lm_clock_read_us(vm, &us)`
(section 9), for the machine `lm_devices_attach` bound, and every
reader goes through it: the Unibus handler's read of 764120, `%BEEP`,
and the pager's swap, including the boot's page-ins (pager contract 9
steps 4 and 6). With deterministic time it sets `us` to `vtime` modulo
2^32 as an unsigned 32-bit value, which is what the microcode's
low-then-high pair (`READ-MICROSECOND-CLOCK`) assembles; sets the latch
to that value; then advances `vtime` by one, and returns true. A read
of 764120 returns that value's bits 0-15. A runtime reader that needs
the 32-bit value (the swap, `%BEEP`) uses `us` and makes no read of
764122: the result is the microcode's pair, whose second read changes
nothing, so the pair costs one unit of `vtime`, as a Lisp low-then-high
pair does.

Without deterministic time the value is the host's monotonic
microseconds modulo 2^32, the latch is set to it and nothing advances,
but no interface supplies a host clock (boot contract 2): the call
records a stop `UNIMPLEMENTED` naming the missing host clock, changes
nothing and returns false. The swap must not stop between its reads,
so the pager checks for deterministic time before it acts (pager
contract 19), and `%BEEP` makes its check before popping (5.3).

Lisp's readers are two `%UNIBUS-READ` instructions, so a boundary, or a
swap from a page fault, can fall between the low and the high read;
the swap's reads then move the latch, and the high read returns the
swap's high half, as on the CADR, whose microcode reads the same two
Unibus registers (uc-cadr 215-224). The latch is device state and travels in the device
record (state contract 6.3).

Microcode readers inside an operation advance `vtime` by their reads,
as the runtime's operation for them does (design 11.1): `%BEEP`
(section 5.3) and the swap (two reads per swap, the pager contract's).

### 5.2 The 60-cycle counter

Reads of 764124 stop: no observed run reads it (E12), and its width is
not settled by the sources.

### 5.3 `%BEEP` and the beeper

`%BEEP` (misc 671, decimal 441; uc-hacks 4-28) pops the duration d,
then the half-wavelength w, each as its pointer field (no type check),
and returns NIL (`XFALSE`). With t0 the virtual time at the start, its
reads return t0, t0 + 1, ...; it ends at the read that returns t0 + d
or later (signed 32-bit comparison of the low 32 bits), after d + 1
reads for d >= 1 and 2 for d = 0, so it advances `vtime` by d + 1 (2
for d = 0; design 11.3). The runtime computes that in closed form, not
by looping, with the effect of that many `lm_clock_read_us` calls: the
latch ends at the last read's value, t0 + d (t0 + 1 for d = 0, both
modulo 2^32). The closed form is the clock device's own code (its
handler `lm_t0_op_beep`, section 9, lives with the clock), so the latch
and the clock's advance of `vtime` keep that one owner. It charges the slice budget one unit per 2000 (decimal)
microseconds. Between reads the microcode writes the beeper register
whenever the read value has passed the next click time (t0 + w, then
advanced by w per click, uc-hacks 17-28): those writes are clicks with
no guest-visible effect; a headless run ignores them, and a host that
sounds them receives one request per `%BEEP` carrying d and w, never
one per click. Without deterministic time `%BEEP` stops `UNIMPLEMENTED`
naming the missing host clock before it pops anything (5.1).

## 6. The TV

### 6.1 Framebuffer

The framebuffer is the first 55110 words (23112 decimal) of the X-bus
window: 963 lines of 24 words, 768 one-bit pixels per line
(`MAIN-SCREEN-WIDTH`, `-HEIGHT`, `-LOCATIONS-PER-LINE`, shwarm
1909-1920; E12). Pixel x of line y (from the top-left) is bit x mod 40
of word y x 30 + x / 40 (octal; decimal: bit x mod 32 of word y x 24 +
x / 32): bit 0 is the leftmost pixel of its word. That is the ART-1B
order of the main screen array, `(939 768)` decimal displaced to
177000000 (E12), and the reference's screenshot (`tv.c`
`tv_save_screenshot`). The window system's main screen is the top 939
lines and the who-line the last 24 (decimal); that split is guest
software state. The disk and CPU run lights are framebuffer words the
microcode writes at the addresses `%DISK-RUN-LIGHT` and that plus 2
hold (default 177051763, uc-cadr 29; uc-disk 15-16, 26-27, 126).

Reads and writes are plain word stores: no side effect, pure reads, and
typed accesses behave as on memory. Lisp writes the buffer with array
and BITBLT stores through the funnel.

### 6.2 Control register

At 377760 (`MAIN-SCREEN-CONTROL-ADDRESS`, shwarm 1925): bits 0-1 clock
mode, bit 2 black-on-white (one bits drawn black), bit 3 frame
interrupt enable, bit 4 frame interrupt request; bits 5-7 read the
sync state in the reference. Lisp changes only bit 2 by
read-modify-write (`BLACK-ON-WHITE`, `WHITE-ON-BLACK`,
`COMPLEMENT-BOW-MODE`, shwarm 51-77); nothing writes it in the observed
boot and session (E12). A read returns the stored bits 0-3 with bits
4-31 zero; a write stores bits 0-3 and ignores the rest. That mask is the runtime's policy: the reference stores and
returns the whole written word, and no System 100 code writes or reads
bits above 3 (shwarm 51-77 changes only bit 2). The register
is device state (section 8); its initial value is 0, as in the
reference, and in a machine loaded without a device record it is unknown
until a write stores it: a read before that stops (section 8). Provisional: bits 5-7, which the reference computes from
its sync model, read 0; no System 100 code reads them.

### 6.3 Headless dump

`lm_tv_dump` writes the framebuffer as a binary PBM (P4) file: the
header `P4\n768 963\n` (decimal), then 963 rows of 96 bytes. Byte j of
row y holds pixels 8j to 8j + 7 with pixel 8j in the byte's bit 7
(PBM's order), so for each framebuffer byte the bit order is reversed:
pixel x is PBM bit 1 when framebuffer bit x of the line is 1. The dump
is of the raw bits: a PBM 1 (black) is a framebuffer one bit, which the
guest displays black when control bit 2 is set and white otherwise;
the dump does not apply it. The reference's screenshot is the same
pixels as an ASCII PBM (P1, `tv.c` `tv_save_screenshot`); a comparison
converts it to P4 (or both to bits) first. It reads the X-bus handler's own words, not through the funnel, so it
changes nothing and takes no time. The tool writes the dump at the end
of a run (`lm run --dump FILE`).

Plan S3.12's test: a log types a form and `return`, the run ends
after the Listener has printed, and the rows of the Listener's output
line in the dump equal the same rows of the reference's screenshot
taken after the same log. Only those rows are compared, since the
who-line shows times and run lights.

## 7. The mouse

### 7.1 Registers

Mouse register 1 (764104): bits 0-11 the Y counter, bit 12 the right
(tail) button, 13 middle, 14 left (head); register 2 (764106): bits
0-11 the X counter, bits 12-15 the raw quadrature bits (usim `iob.c`;
uc-track-mouse 149, 165 take buttons from bits 12-14 of register 1).
Lisp reads register 1 for the button bits when its buttons buffer is
empty (`MOUSE-BUTTONS`, mouse 128-137; E12). A read returns the
register and is pure in effect, but the Unibus window is installed
may-act (section 1). Writes stop. The registers are device state
(section 8), initially 0 (unknown in a machine loaded without a device
record, where a read stops: section 8): a run with no mouse events reads no buttons
and no motion, as the reference, which ignores the mouse in
deterministic mode (`docs/reference.md`). The reference's event log
has no mouse event, so nothing changes the registers in a replayed
run; a mouse event, when the event log defines one, sets the counters
and buttons.

### 7.2 Tracking

`TRACK-MOUSE` (uc-track-mouse 137-305), run by the tick's handler
(only with TV control bit 3 set, section 4), returns at once when the pointer field of `A-MOUSE-CURSOR-STATE` (Lisp-visible
`MOUSE-CURSOR-STATE`) is 0. Otherwise it reads both registers, records
button changes with a timestamp in the buttons buffer (a clock read),
scales motion by speed into `MOUSE-X`/`MOUSE-Y` and redraws the cursor
in the framebuffer. That body is not specified here: when the tick
reaches it with the cursor state nonzero the run stops `UNIMPLEMENTED`
naming `TRACK-MOUSE`. The reference never runs it (E12), and no
System 100 session reaches it under section 4.

## 8. Device state

The device state that outlives an operation is: the TV memory (100000
words, zero at power-on), the TV control register's bits 0-3, the IOB
CSR value, whether the IOB CSR has been written since the run's
origin, the two mouse registers and the clock latch (5.1). The disk has
none beyond the block store and its write generation; the keyboard none
(an event waits in the log until delivered); the clock only its latch
(`vtime` is machine state). They travel in the state image's device
record, the DEVS section of state contract 6.3, which gives its layout,
its validation and when the runtime writes it; the microcode's
device-model words in A-memory travel in AMEM (state contract 6.2), and
the bus interface status in MACH. A run that boots the band (`lm_boot`)
starts them at zero with the CSR marked unwritten, and a key event
waits while the CSR is unwritten.

A run from a loaded image whose device record is absent knows none of
them, since a guest write before the export may have set any of them,
and the runtime never substitutes a value for one it does not know.
Each part is unknown until something defines it, and a use of an
unknown part stops `UNIMPLEMENTED` naming the missing device record:

| Part | Its uses that stop while unknown | Defined by |
|---|---|---|
| TV memory | any access through the funnel; `lm_tv_memory` and `lm_tv_dump` answer none | nothing |
| TV control register | a read of 377760; the tick's test of bit 3 (section 4) | a write of 377760, which stores all four bits (6.2) |
| IOB CSR and its written mark | a keyboard event that falls due, rather than waiting for ever | a write of the CSR (3.1) |
| Mouse registers 1 and 2 | a read of 764104 or 764106 | a mouse event, once the event log defines one; nothing else (writes stop, 7.1) |
| Clock latch | a read of 764122 | any clock read, `lm_clock_read_us` (5.1) |

The Chaosnet interface's part of the record, and the same rule for it,
are in section 13.8.

## 9. Interfaces

The device state is module state of `src/dev`: one machine at a time,
the one `lm_devices_attach` bound, so the calls that act on the devices
alone take no machine. The interpreter's calls take the instruction
whose report a stop fills (design 7) and record the stop themselves.
The runtime exposes (`include/lm/devices.h`; the interpreter's in
`src/core/interp_internal.h`):

| Function | Contract |
|---|---|
| `lm_devices_attach(vm)` | installs the X-bus handler (reads pure) and the Unibus handler (reads may act) in their window slots for `vm`, with the state of a loaded machine that has no device record (section 8); returns the funnel's status, nothing installed on a failure |
| `lm_devices_detach()` | removes both handlers, so the windows stop `LM_MEM_NO_DEVICE`, and resets the device state |
| `lm_devices_power_on()` | sets the device state to a booted machine's (section 8), after the attach |
| `lm_devices_refusal()` | the reason for the last refused device access, or none |
| `lm_devices_restore(record)` | installs a state image's device record (state contract 6.3, already validated by the reader) as the device state, every part known, after the attach |
| `lm_devices_save(&record)` | fills a device record from the device state and returns true; returns false, filling nothing, when a part is unknown (section 8, 13.8), so the image is written without DEVS |
| `lm_tv_memory()` | the TV memory, read without the funnel; none when its contents are unknown (section 8) |
| `lm_disk_attach(config)`, `lm_disk_detach()` | the disk of section 2.4: the label's geometry over a read-only base image and a write overlay in caller-owned memory (`lm_disk_config_t`); a block's content is its overlay copy when it has one; attach refuses an inconsistent geometry, one the disk address fields cannot hold, a base larger than the label, or a disk the declared paging partition (pager contract 18, `lm_pager_partition`) does not lie inside (state contract 6.2) |
| `lm_disk_record(block, bytes)`, `lm_disk_write_generation()`, `lm_disk_find_overlay(block)` | a state image's DISK section in and out (state contract): record a block in the overlay without counting a write, the write generation, and a block's overlay copy |
| `lm_disk_transfer(vm, in, command, clp, da, &out)` | section 2.4: checks, moves the pages, records writes, fills status, memory address, final address and ECC in `out`; on a stop changes what 2.4 says, stops the run and returns false |
| `lm_t0_op_disk_op` | the `%DISK-OP` handler, section 2.5 |
| `lm_t0_op_beep` | the `%BEEP` handler, section 5.3 |
| `lm_clock_read_us(vm, &us)` | section 5.1: the one microsecond clock read, for the Unibus handler, `%BEEP` and the pager's swap, on the machine `lm_devices_attach` bound; with deterministic time sets `us` to `vtime` modulo 2^32, sets the clock latch to it, advances `vtime` by one and returns true; without it records a stop naming the missing host clock, changes nothing and returns false |
| `lm_devices_tick(vm, in)` | section 4: the 60 Hz handler at a boundary where the tick is due; false after a stop |
| `lm_kbd_deliver(vm, in, code)` | section 3.2: delivers one code and returns `LM_DELIVERY_DONE`; returns `LM_DELIVERY_WAITS`, changing nothing, when the device cannot take it; `LM_DELIVERY_STOPPED` after a stop. `lm_delivery_t` is shared with the Chaosnet receive (13.9) |
| `lm_devices_charge(vm, n)` | takes up to `n` units from the slice budget for work inside the running instruction (the `%BEEP` wait), leaving the unit the run loop takes when it completes |
| `lm_tv_dump(vm, out)` | section 6.3, reading the machine only (`const`); native tool side (`tools/lm/tv_dump.c`), false on a write error or when the TV memory is unknown (section 8) |

The host supplies the base image and the overlay's memory; it never
runs inside a transfer. The browser host persists the overlay and
supplies display posting and input capture behind the same interfaces,
and none of them carries Lisp semantics.

## 10. Dependencies

* Pager contract (plan S3.2): a call that says, before acting,
  whether resolving a fault on a virtual address needs any disk
  transfer (`lm_pager_fault_needs_disk(vm, va, &needs)`, a pager
  operation that returns the funnel's status, the service limit's
  included, which stops the caller as any funnel status does), so
  `%DISK-OP` and keyboard delivery stop where the microcode would halt
  or may not swap; and the swap path runs the
  transfer of 2.4 through `lm_pager_disk_transfer(vm, command, clp,
  da)` (pager contract 19), which returns the funnel's status, as a
  fault has no instruction of its own. The swap's own run-light writes
  and clock reads are made by the pager (its clock reads through
  `lm_clock_read_us`, 5.1), not by the transfer.
* Misc-primitive contract (plan S3.10, the misc primitives of the
  instruction contract):
  the `ARGTYP` trap whose continuation restarts at `GAHDR`
  (`lm_trap(vm, key, continuation)`, the trap package of design 8.3),
  and, in its section 21.4, which owns them, the `%UNIBUS-READ`,
  `%UNIBUS-WRITE`, `%XBUS-READ`, `%XBUS-WRITE` rows that reach the
  handlers of section 1.
* The Chaosnet interface's own dependencies are in section 13.10.
* State contract 6.3: the device record (DEVS) for section 8's state
  and 13.8's.

## 11. Unverified points

| Point | Default | Closed by |
|---|---|---|
| Status bit 3 after a transfer (2.4) | set | lockstep over the boot's first `%DISK-OP`, comparing RQB word 4 |
| Status attention bits after a transfer (2.4) | clear | lockstep over the boot's four `%DISK-OP`s, comparing RQB words 4-7 |
| Keyboard interrupt taken before the next instruction (3.2) | delivered at the boundary | lockstep over a replayed `type` log, comparing the buffer |
| One key per boundary, tick before keys (4) | as stated | lockstep over a session with a tick between keys |
| Frame interrupt without control bit 3 (4) | not raised, as the reference | CADR TV schematics or hardware documentation |
| TV control bits 5-7 (6.2) | read 0 | no System 100 reader; none needed |
| Pixel bit order (6.1) | bit 0 leftmost | PBM dump against the reference's screenshot at one boundary (S4.2) |
| Mouse register layout (7.1) | usim's | a mouse event replayed in both engines once the event log has one |

## 12. Catalog rows

`profiles/100/catalog/contracts.json` gives `MISC 438` (`%DISK-OP`,
section 2.5) and `MISC 441` (`%BEEP`, section 5.3) with status
`specified`; section 13.12 gives the Chaosnet row.

## 13. Chaosnet

This section fixes the CADR Chaosnet interface as System 100 drives it:
the Unibus registers 764140-764156, the receive and transmit interrupt
that the runtime services at a boundary in place of the interrupt
microcode, `%CHAOS-WAKEUP`, received packets as events, and the
runtime's network policy. Further citations: `uc-chaos`
`sys/ucadr/uc-chaos.lisp`, `chsncp` `sys/network/chaos/chsncp.lisp`,
`chuse` `sys/network/chaos/chuse.lisp`, `chatst`
`sys/network/chaos/chatst.lisp` (the interface test program), `proces`
`sys/sys2/proces.lisp`, `chaos.text` `sys/man/chaos.text`, `hosts`
`sys/site/hosts.text`, `site` `sys/site/site.lisp`. Facts about the
reference name the usim fork's `uch11.c`, `iob.c` and
`adapter-events.c`.

### 13.1 Policy: an isolated interface

The runtime models one CADR interface on a cable of its own. No host
network is ever reached (design 11.4: no packet leaves the process; the
host controls capabilities). By default no medium is attached: there
is no other station, a transmitted packet is dropped, and nothing is
received except what the event log delivers (13.6).

A transmission on such a cable completes: transmit-done, no abort.
That is what the hardware does on an idle cable, since Chaosnet has no
hardware acknowledgement and an abort comes from a collision or a busy
receiver (chaos.text 1051-1053); here a busy receiver makes the
answering event wait instead, and it is what the reference shows the guest when nothing
answers (usim `uch11_xmit_pkt` sets transmit-done, and nothing in usim
sets transmit-abort). It is not a loop-back: Lisp delivers packets
addressed to its own host in software, without the hardware (chsncp
1948-1959), and never sets the loop-back bit.

**One input path.** Every word that enters the receive buffer comes
from a `chaos` event that the delivery step takes from the event source
(13.6). A medium, when one is attached (the in-process switch and peer
of design 11.4, plan S4.4a), receives transmitted packets through the
medium interface (13.9) and answers only by queuing `chaos` events; it
never writes the interface and never calls into the machine. A replay
attaches no medium: the log's recorded answers are its inputs, and a
live peer would answer twice (the reference likewise polls no backend
in replay, `adapter-events.c`). A record run therefore captures every input
and a replay reproduces it: the medium's only sanctioned output is the
event queue it is handed (13.9).

**The interface's address** is a boot parameter: a 16-bit value, not
0 (`lm_boot` refuses another), default 3050 (MIT-LISPM-1, subnet 6 host 50; hosts line 3), the
reference's machine (`docs/reference.md`, Configuration). Lisp names
itself from it (`SETUP-MY-ADDRESS`, chsncp 748-779; the banner's
"MIT-LISPM-1"); an address without a host-table entry gives an unnamed
host. The state image records it (13.8); a loaded image keeps its own.

### 13.2 Interface state

The interface holds:

| Field | Values | Meaning |
|---|---|---|
| `enables` | bits 4 and 5 | CSR bit 4 receive interrupt enable, bit 5 transmit interrupt enable (qcom 1269-1271) |
| `rx_len`, `rx_words` | 0-255 (decimal) words of 16 bits | the received packet; 0 when the buffer is empty |
| `rx_next` | 0 to `rx_len` | the next word a read-buffer read returns |
| `tx_len`, `tx_words` | 0-253 (decimal) words of 16 bits | words written for the next transmission |
| `address` | 1-177777 | 13.1 |

Three facts are derived from them and held nowhere else:

* receive-done (CSR bit 15) is `rx_len` > 0;
* transmit-done (CSR bit 7) is `tx_len` = 0: a transmission completes
  at the start-transmit read, so the transmitter is idle whenever no
  words wait;
* the interrupt request (vector 270, uc-interrupt 70) is
  (receive-done and bit 4) or (transmit-done and bit 5), a level as on
  the CADR and in the reference (`docs/reference.md`, Chaosnet
  interrupt).

The other CSR bits read 0 always: bit 0 (named
`%%CHAOS-CSR-TIMER-INTERRUPT-ENABLE` in qcom 1265 but "XMT BUSY" in
chatst 47; the transmitter is never busy here, so either reading gives
0), 1 (loop-back), 2 (receive-all), 3 (receiver clear, a strobe),
6 (transmit abort: nothing collides), 8 (transmitter clear, a strobe),
9-12 (lost count: an event waits while a packet is in the buffer, so
none is lost), 13 (reset, a strobe) and 14 (CRC error: an in-process
medium has no CRC). At `lm_boot` the fields other than `address` are 0
and the buffers empty, so the CSR reads 200.

The microcode's transmit words in A-memory are hidden state of the
interface (state contract 1.2, 6.2; carried in AMEM, not in the device
record): `A-CHAOS-TRANSMIT-RETRY-COUNT` (A 257) is 3 from the
start of a transmission to its completion and 0 otherwise;
`A-CHAOS-TRANSMIT-ABORTED` (A 260) is 0. Since no transmission aborts,
no path makes the abort word nonzero or the retry count 1 or 2, and
the Lisp-visible meter `A-COUNT-CHAOS-TRANSMIT-ABORTS`
(`%COUNT-CHAOS-TRANSMIT-ABORTS`, A 164) never changes. The microcode's
abort handling (the retry and delay of uc-chaos 127-136, the transmit
disable during an abort delay at 97-98, and the 60-cycle handler's
wake-up at uc-interrupt 314-317, section 4 step 1) is therefore never
reached, and the runtime does not implement it: a loaded image whose
A 260 is not 0 or whose A 257 is not 0 or 3 is refused (13.8).

### 13.3 Registers

The interface occupies Unibus 764140-764156 (`CHAOS-CSR-ADDRESS`
77772060, uc-cadr 19; offsets `%CHAOS-MY-NUMBER-OFFSET` 1 through
`%CHAOS-START-TRANSMIT-OFFSET` 5, qcom 1281-1285, added as word offsets
to the microcode's 24-bit address and as byte offsets times 2 to
Lisp's, chsncp 714-720). Each register holds 16 bits as in section 1.2.

| Unibus | 25-bit address | Register | Read | Write | Pure read |
|---|---|---|---|---|---|
| 764140 | 177772060 | control and status (CSR) | 13.2's bits | below | yes |
| 764142 | 177772061 | my address (read), write buffer (write) | `address` | append to the transmit buffer | yes |
| 764144 | 177772062 | read buffer | the next received word | stop | no |
| 764146 | 177772063 | bit count | 16 `rx_len` - 1 when receive-done, else 7777 | stop | yes |
| 764150 | 177772064 | none | stop | stop | - |
| 764152 | 177772065 | start transmit | `address`; transmits | stop | no |
| 764154, 764156 | 177772066, 177772067 | none | stop | stop | - |

"Stop" is `LM_MEM_DEVICE_ERROR` naming the register (section 1). An
access below that stops `UNIMPLEMENTED` changes nothing first.

**CSR write** of v (bits 0-15 of the written word), in order:

1. If any of bits 0, 1, 2 and 8 of v is set, stop `UNIMPLEMENTED`
   naming the register and v. System 100 writes 20000 and 60
   (`INTERFACE-RESET`, `INTERFACE-RESET-AND-ENABLE`, chsncp 1836-1851),
   and the microcode writes back what it read with bit 3 or bits 4-5
   changed (uc-chaos 73-75, 106-110), where these bits read 0. The
   interface test program sets loop-back and receive-all
   (`CHATST-PREP`, chatst 168-171); it is not supported.
2. `enables` := bits 4-5 of v.
3. If bit 13 (reset) is set: `rx_len` := `rx_next` := 0 and
   `tx_len` := 0.
4. If bit 3 (receiver clear) is set: `rx_len` := `rx_next` := 0.
5. Bits 6, 7, 9-12, 14 and 15 are status and are ignored: the
   microcode writes back the value it read.

The request is re-derived after the write and taken at the next
boundary (13.4). The reference differs in two ways no System 100 path
observes. usim treats a written bit 7 like bit 8, emptying its transmit
buffer and clearing abort; at every such write the buffer is already
empty and abort clear. And usim reads transmit-done as 0 until the
first CSR write, where here it is derived and reads 1; nothing reads
the CSR before the boot's first reset (the boot's Lisp code does not
read it, and the microcode reads it only in the interrupt and in
`%CHAOS-WAKEUP`, which System 100 first executes after the reset). A third
difference: usim marks its receive buffer empty only when the last
word is read, so after a reset or receiver clear that discards an
unread packet it takes no further packet, where here the next `chaos`
event is deliverable; no System 100 path discards an unread packet.

**Write-buffer write** (764142): if `tx_len` is 253, stop
`UNIMPLEMENTED`; otherwise append bits 0-15. 253 leaves room for the
source and check words the hardware appends, within the 255 words a
receiver's 12-bit bit count describes (13.6); provisional (13.11).

**Read-buffer read** (764144): if `rx_next` < `rx_len`, return word
`rx_next` and advance it; otherwise stop `UNIMPLEMENTED`. The microcode
reads exactly `rx_len` words (13.4); usim returns 0 past the end and
clears receive-done; the CADR's behaviour is not documented in the
sources.

**Bit-count read** (764146): 16 `rx_len` - 1 when receive-done (chatst
194, which expects 16 (data words + 3) - 1; uc-chaos 25-27). With the
buffer empty, 7777, as usim returns; provisional (13.11). Lisp reads
it only in the debugging function `CHAOS:STATUS` (chsncp 2085).

**Start-transmit read** (764152): if `tx_len` is 0, stop
`UNIMPLEMENTED` (the microcode always writes at least one word first).
Otherwise hand the medium, if one is attached, `tx_words` followed by
one source word, `address`; the last word the guest wrote is the
hardware destination (chsncp 1939-1940). Then `tx_len` := 0, so
transmit-done is set. The read returns `address`, as usim does
(`iob.c`); the microcode and chatst discard it (uc-chaos 177, chatst
63-64); provisional (13.11). No check word is handed over: a check
belongs to a cable, and a medium that delivers the packet to another
machine adds the trailer that machine's receive buffer holds (13.6).

### 13.4 The interrupt service

At a boundary, after the deliveries of section 4 and a due `chaos`
event (13.6), when the request holds, the runtime performs once what
`CHAOS-INTR` does (uc-chaos 6-188), reached from `INTR` through vector
270 (uc-interrupt 70). It acts on the interface's state directly where
the microcode reads and writes the registers, and its guest memory
accesses are raw virtual accesses of whole words, as for the keyboard
(section 3.2): a fault the pager resolves without a disk transfer
continues, one that needs a transfer stops `FAULT` naming the address
(`lm_pager_fault_needs_disk`, pager contract 18; a status it returns
stops the service as any funnel status does), and an address the
funnel routes to a device window stops `FAULT`, so the service never
re-enters a device. The interrupt-status writes that end the
microcode's interrupt (uc-interrupt 177-183) have no counterpart.

Notation. The list heads are words 420, 421 and 422: the free,
transmit and receive lists, `%SYS-COM-CHAOS-FREE-LIST` (20) to
`-RECEIVE-LIST` (22) of the system communication area at 400
(`layout.json`; qcom 183-186). "Word a" is the word at virtual address
a. `tp(w)` is the typed pointer of w (bits 0-29, instruction contract
1); `NIL` is `A-V-NIL`. A buffer is an
`ART-16B` array of 256 elements with five leader words
(`CREATE-CHAOSNET-BUFFERS`, chsncp 2196-2215), named by a typed pointer
b to its header; addresses b + k and b - k mean the pointer field of b
plus or minus k, modulo 2^25 (decimal exponent). Leader word i is at
b - 2 - i (0 word count, 1 thread,
2 CSR-1, 3 CSR-2, 4 bit count; qcom 1288-1299, `io.json`
`chaos_buffer_leader`), and halfword j of the data is bits 0-15 of word
b + 1 + j/2 (integer division) for even j and bits 16-31 for odd j.
`fix(x)` is x in the pointer field with tag `DTP-FIX` (5, bits 25-29)
and zero elsewhere, so `fix(x)` = 1200000000 + x.

`get(L)` (uc-chaos 192-201): h := `tp(word L)`; if h is `NIL`, the
result is `NIL`; otherwise write `tp(word h - 3)` at L and the result
is h. `put(L, b)` (205-213): write `tp(word L)` at b - 3, then write b
at L.

**Receive** (uc-chaos 6-80). Let c1 be the CSR. If receive-done is
clear, go to transmit. Otherwise:

1. b := `get(420)`. If b is `NIL`, go to transmit: the packet waits
   in the interface, and the exit leaves receive interrupts disabled
   while the free list is empty.
2. Write `fix(c1)` at b - 4 (CSR-1).
3. Let B be the bit count (16 `rx_len` - 1). Write `fix(B + 1)` at
   b - 6 (bit count) and `fix(n)` at b - 2 (word count), where n
   is bits 4-11 of B + 1, which is `rx_len` (1-255).
4. For k = 1, 2, ... while words remain: read a word from the read
   buffer as the low half; if another remains, read it as the high
   half; write low + high times 2^16 (decimal exponent) at b + k, the
   high half 0 after an odd last word (uc-chaos 35-65). The service
   reads n words and writes ceiling(n/2) data words.
5. Let c2 be the CSR. Write `fix(c2)` at b - 5 (CSR-2), then write the
   CSR with c2 + 10, which empties the receive buffer (step 4 of the
   CSR write).
6. `put(422, b)`.
7. If bit 2 (`M-SBS-CHAOS`) of `%SEQUENCE-BREAK-SOURCE-ENABLE` (M 34;
   uc-parameters 550) is set, set `sb_request` (uc-chaos 79-80).
   System 100 enables only the clock source (`SB-ON :CLOCK`, proces
   1115), so a packet requests no sequence break.
8. Go to the exit.

**Transmit** (`CHAOS-XMT-INTR`, uc-chaos 117-188). If transmit-done is
clear, go to the exit. Otherwise:

0. If A 257 is not 0, the transmission it counts has completed (A 260
   is 0 and transmit-abort reads 0, so uc-chaos 127 and 129 fall
   through to `CHAOS-XMT-DONE`): h := `get(421)`; if h is not `NIL`,
   `put(420, h)`; A 257 := 0.
1. A 260 := 0 (it is already 0). h := `tp(word 421)`, leaving it on the list. If h is
   `NIL`, go to the exit.
2. Let n be the pointer field of the word at h - 2 (the word count).
   If n > 253, stop `UNIMPLEMENTED` naming h and n (the transmit
   buffer's bound, 13.3). A 257 := 3 (the microcode sets it before
   reading n, uc-chaos 147-153; the order is unobservable, since the
   stop ends the run).
3. Write halfwords 0 to m - 1 of the buffer to the write buffer, in
   order, where m is n for n >= 1 and 2 for n = 0 (the loop tests for
   its end only after a first pair, uc-chaos 154-175).
4. Read start transmit (uc-chaos 177).

The packet stays at the head of the transmit list until the service
after its completion. Lisp pushes new packets onto the head with
`%STORE-CONDITIONAL` (chsncp 2007-2020), so a packet queued between a
start and its completion is the one that completion moves to the free
list unsent, and the earlier packet is sent again. That is System 100's
behaviour; the runtime reproduces it by following the lists and has no
rule of its own for it.

**Exit** (`CHAOS-INTR-EXIT`, uc-chaos 88-112). e := 20 if
`tp(word 420)` is not `NIL`, else 0; add 40 if A 260 >= 0 (a signed
32-bit comparison; always true here) and `tp(word 421)` is not `NIL`.
Write the CSR with its read value whose bits 4-5 are replaced by e,
which sets `enables` to e and changes nothing else.

A stop inside the service (the bound above, a `FAULT` on a list or
buffer word, or the work or service limit of instruction contract
3.2, the service being a unit of its own, section 4) leaves the steps already taken in place, the state as
instruction contract 3.2 gives it. One service per boundary is the runtime's
choice: the reference
re-presents the request after each interrupt ends and may take the
next before the following boundary (provisional, 13.11).

### 13.5 `%CHAOS-WAKEUP`

`%CHAOS-WAKEUP` (misc 560, decimal 368; defmic 251; uc-chaos 83, the
entry `CHAOS-WAKEUP` at the exit's first instruction) takes no
argument, performs the exit of 13.4, and delivers `NIL` (it ends at
`XFALSE`, uc-chaos 112). Lisp executes it after queuing a packet and
after returning a buffer to the free list (chsncp 898, 2020), so that
the enables follow the lists. Its reads of words 420 and 421 are the
raw reads of an ordinary operation, whose faults the pager resolves
(pager contract 3). A request it raises is serviced at the next
boundary. While the interface state is unknown (13.8: an image loaded
without the device record, before a reset write) it stops
`UNIMPLEMENTED` naming the missing record.

### 13.6 Received packets: the `chaos` event

A received packet enters as the event `chaos`, whose payload is the
receive buffer's 16-bit words: the packet as the sender wrote it,
then the hardware trailer of destination, source and check word
(chatst 196-215; chsncp 678-679, where the hardware destination is the
third word from the end). This is the reference's `N chaos W...` line
(`docs/reference.md`, event log). The format is provisional: the event
package (plan S3.4) fixes it against a recorded log, as it does for
keys (lockstep.md 4, 9).

The event is deliverable when it is due and the receive buffer is
empty (`rx_len` = 0), as in the reference ("when the device can take
them", `adapter-events.c`); otherwise it waits, and later events wait
behind it: the log is consumed in order (section 4). Delivery copies the words into `rx_words`, sets `rx_len` to
their number and `rx_next` to 0, and counts the event delivered
(`events_delivered`). A `chaos` line of fewer than 1 or more than 255
words, or with a word above 177777, refuses the log when it is read
(lockstep.md 9): the microcode's word count is bits 4-11 of the bit
count plus 1 (uc-chaos 27), which describes 1-255 words only.
`lm_chaos_receive` itself stops `UNIMPLEMENTED` on a count outside
1-255 and never truncates.

The interface does not filter on destination: a medium delivers what
the interface would have accepted, and Lisp discards a packet whose
hardware destination is neither 0 nor its address (chsncp 1917-1919).
A packet delivered while bit 4 of `enables` is clear waits in the
buffer and raises the request when receive interrupts are enabled; a
reset discards it. The check word is not checked (CRC errors are CSR
bits, which read 0); the reference's local backend writes 0 there.

### 13.7 What the boot and the Listener do

The boot initializes the network software once per boot
(`INITIALIZE-NCP-SYSTEM`, a system initialization, chsncp 800-807,
2308-2310) and then asks the network for the time (`HOST-TIME`, chuse
919-950, through `*NETWORK-TIME-FUNCTION*` in `INITIALIZE-TIMEBASE`,
time 226-231; the site's time server is OZ, site 89, address 3060,
hosts line 4). E12 observed three CSR writes between instructions
20,462 and 35,951 (decimal), values 20000 and 60, and ten
`%CHAOS-WAKEUP`s between 97,499 and 4,522,632 (decimal); S0.11 counts
ten `%CHAOS-WAKEUP`s in the boot and none in the Listener session
(`catalog.json` counts). The order of the writes and the address read
below are derived from the source.

**Example 1: reset and enable.** From `lm_boot` (CSR 200):

| Step | Access | Effect | CSR after |
|---|---|---|---|
| `RESET` calls `DISABLE`, which calls `INTERFACE-RESET` (chsncp 2111-2119, 2105-2109, 1846-1851) | write 764140 20000 | reset: buffers empty, `enables` 0 | 200 |
| `CREATE-CHAOSNET-BUFFERS 40.` (chsncp 2159) | guest memory | 40 (decimal) buffers on word 420; 421 and 422 `NIL` | 200 |
| `SETUP-MY-ADDRESS` (chsncp 804, 751) | read 764142 | returns 3050 | 200 |
| `ENABLE` calls `INTERFACE-RESET-AND-ENABLE` (chsncp 2095-2098, 1836-1842) | write 764140 20000, then 60 | reset; `enables` 60 | 260 |

Transmit-done and bit 5 now raise the request. At the next boundary
the service finds receive-done clear, A 257 = 0 and the transmit list
`NIL`, and exits with e = 20: it writes 220, and the request drops.

**Example 2: the time request.** `HOST-TIME` opens a connection to
3060 for contact name `TIME` (chuse 929), which queues an RFC: the
NCP pushes buffer h on word 421 and executes `%CHAOS-WAKEUP` (chsncp
2007-2020), whose exit writes 260 (E12 observed this value from the
first wake-up, at 97,499). The packet is 8 header words, 2 data words
("TIME") and the hardware destination 3060 (chsncp 1939-1940), so the
word at h - 2 is `fix(13)` (11 decimal halfwords): 400 (opcode RFC),
4 (bytes), 3060, 0, 3050, 2207, two packet-number words, 44524,
42515, 3060. (The source index 2207 is the one the answer below
carries; the packet-number words are the NCP's and not shown.)

* Next boundary: receive-done clear and A 257 = 0, so start h: A 257
  := 3; eleven write-buffer writes (halfwords 0-10: words h + 1 to
  h + 5 whole, the low half of h + 6); the start-transmit read hands
  the medium those eleven words and 3050, or drops them; the exit
  writes 260, since h is still on the transmit list.
* Next boundary: A 257 = 3, so the transmission has completed: h moves
  from word 421 to the head of word 420 and A 257 := 0; the transmit
  list is `NIL`; the exit writes 220.

With no medium, nothing answers: the NCP retransmits the RFC (each a
wake-up, a start and a completion as above) until `HOST-TIME` gives up
after its timeout (chuse 931-932: 300 sixtieths of a second for the
last host), and the boot asks `Please type the date and time:` (time
239), as in the S0.11 and E14 runs, which replay no answer.

**Example 3: an answer.** A record run of the usim fork's local
backend with `start_time = 1986-12-02 17:00:00` logged, at instruction
98,304 (decimal):

```
98304 chaos 2400 4 3050 2207 3060 0 0 0 111020 121575 3050 3060 0
```

an ANS (opcode 5) of 4 bytes whose data 111020, 121575 is the time,
low half first (2742915600 decimal seconds since 1900, the configured
start), then destination 3050, source 3060 and check word 0. Delivered
with buffer b at the head of the free list and `enables` 20, `rx_len`
is 15 (13 decimal) and the CSR reads 100220; the request holds, and the
service at that boundary writes, in order: 1200100220 (`fix(100220)`)
at b - 4; 1200000320 at b - 6 (the bit count reads 317) and 1200000015
at b - 2; words b + 1 to b + 6 with (low, high) halves (2400, 4),
(3050, 2207), (3060, 0), (0, 0), (111020, 121575), (3050, 3060), and
b + 7 with low half 0 and high half 0; 1200100220 at b - 5; the CSR
write 100230, which empties the buffer; b at the head of word 422;
and the exit's CSR write of 220 (260 with a packet queued).

The Listener session of S0.11 does not touch the interface: no
`%CHAOS-WAKEUP` and no register access after the boot. A session that
uses the network (a file server, plan S4.4a) does so through the same
paths.

### 13.8 What the state image records

The device record (section 8; state contract 6.3) holds, for the
interface: `address`; `enables`; `rx_len`, `rx_next` and the
`rx_len` words; `tx_len` and its words. At a boundary System 100
leaves `tx_len` 0, since a service writes and starts a packet within
itself; it is recorded so that the record states the interface whole.
A 257, A 260 and A 164 travel in AMEM (state contract 6.2). An image
is refused when `address` is 0 or above 177777, `enables` other than
0, 20, 40 or 60, `rx_len` above 255 (decimal),
`rx_next` above `rx_len`, `tx_len` above 253 (decimal), A 260 not 0, or A 257
neither 0 nor 3. Whether a medium is attached, and the event-log
position (`events_delivered`), are not interface state.

An image loaded without the device record has no known interface
state until a CSR write with bit 13 (reset) set: that write makes every
field known (13.3 step 3 empties both buffers; `enables` comes from the
written value) and `address` comes from the run's configuration, as
for `lm_boot`. Until then a Chaosnet register access other than such a
write, `%CHAOS-WAKEUP` and a due `chaos` event stop `UNIMPLEMENTED`
naming the missing device record, and the request is taken as not
holding. An export without the record therefore stops at its first
Chaosnet access unless that access is a reset write, and in any case
at its first tick or TV access (section 8), until the oracle export
writes the record (state contract 6.3).

### 13.9 Interfaces

The runtime exposes, with the `lm_` prefix:

| Function or type | Contract |
|---|---|
| `lm_chaos_medium_t` | `{ void *ctx; void (*transmit)(void *ctx, const uint16_t *words, size_t n, lm_event_queue_t *answers); }`: receives each transmitted packet (13.3), n 2-254, `words` valid only during the call; it may only append `chaos` events to `answers` and calls no `lm_` function on the machine |
| `lm_chaos_attach_medium(vm, m)` | attaches m, or detaches with null; none is attached by default (13.1); refused while the run replays a log, whose recorded answers are the inputs |
| `lm_chaos_set_address(address)` | the boot parameter of 13.1: refuses 0 and values above 177777; 3050 after `lm_devices_attach` |
| `lm_chaos_request(vm)` | whether the interrupt request holds (13.2) |
| `lm_chaos_a_memory_valid(a_memory)` | whether a loaded A-memory's hidden Chaosnet words hold values the runtime implements (13.2, 13.8): A 260 is 0 and A 257 is 0 or 3; the load refuses an image otherwise |
| `lm_chaos_service(vm, in)` | 13.4, at a boundary where the request holds; false after a stop |
| `lm_chaos_receive(vm, in, words, n)` | 13.6: delivers one `chaos` event and returns `LM_DELIVERY_DONE`; returns `LM_DELIVERY_WAITS`, changing nothing, when it is not deliverable; on n outside 1-255 stops `UNIMPLEMENTED` and returns `LM_DELIVERY_STOPPED` (`lm_delivery_t`, section 9) |
| `lm_t0_op_chaos_wakeup` | the `%CHAOS-WAKEUP` handler, 13.5 |

`lm_chaos_service` and `lm_chaos_receive` are the interpreter's (as the
keyboard's delivery is, section 3.2): `in` names the boundary their stop
reports. The registers are served by the Unibus handler that
`lm_devices_attach` installs (section 9); the address comes from the
boot's configuration (`lm_chaos_set_address`, for `lm_boot`).

### 13.10 Dependencies

* State contract: the interface fields of 13.8 in the MACH device
  record, and the refusal of A 257 and A 260 values at load.
* Event package (plan S3.4): the `chaos` event's parse and its word
  bounds (1-255 words of at most 177777, refused at parse, 13.6),
  `events_delivered` counting it, and `lm_event_queue_t`, the queue a
  medium appends answers to.
* Plan S4.4a, the in-process peer: an `lm_chaos_medium_t` that answers
  by queuing `chaos` events with the trailer of 13.6, and the rule for
  the count at which an answer falls due.
* Instruction contract section 21.4: the `%UNIBUS-READ` and
  `%UNIBUS-WRITE` rows that reach 13.3's registers (section 10).

### 13.11 Unverified points

| Point | Default | Closed by |
|---|---|---|
| One service per boundary, after the tick, key and `chaos` deliveries (13.4) | as stated | lockstep over a record run's boot from its first `%CHAOS-WAKEUP` (97,499 decimal) to the answer's service, comparing words 420-422 and the buffers' leaders at each boundary |
| A delivered packet is serviced at the boundary it is delivered at (13.4) | yes | the same lockstep, at the `chaos` event's count |
| Bit count with the buffer empty (13.3) | 7777 | CADR Chaosnet interface documentation; no System 100 path reads it then |
| Value of the start-transmit read (13.3) | `address` | the same documentation; the microcode discards it |
| Transmit buffer bound (13.3) | 253 words | the same documentation; a System 100 packet is at most 253 words with its destination (8 header words, 488 data bytes, chsncp 81, 1939) |
| CSR bit 0: timer interrupt enable (qcom) or transmitter busy (chatst) (13.2) | reads 0, a write of 1 stops | the same documentation; System 100 never sets it |
| Transmit-done at once (13.2) | set at the start-transmit read, as usim | not a lockstep question: the CADR takes cable time, but no System 100 path waits on the bit outside the interrupt |

### 13.12 Catalog row

`profiles/100/catalog/contracts.json` gives `MISC 368`
(`%CHAOS-WAKEUP`, 13.5) with status `specified`.
