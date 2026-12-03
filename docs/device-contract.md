# Device contract: disk, keyboard, clock, display and mouse

This contract fixes what the guest sees of the devices of design.md
section 11.3 that a boot to the Listener and a typed session need: the
disk primitive `%DISK-OP` and the transfer it shares with the pager
(plan S3.9), the keyboard as the interrupt microcode buffers it, the
microsecond clock and the 60 Hz tick, the TV framebuffer with its
control register and headless dump (plan S3.12), the beeper and the
mouse registers. For each device register it gives the address, what a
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

What the browser host supplies (design 11.2: the block store
behind `disk_read` and `disk_write`, display posting, input capture) is
out of scope beyond the interfaces of section 9.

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
122-167); their catalog rows belong to the misc-primitive contract.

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
| 764120 | 177772050 | microsecond clock, low 16 bits, latches the high (section 5.1) | the latched low half | stop | no |
| 764122 | 177772051 | microsecond clock, high 16 bits | the latched high half | stop | no |
| 764124 | 177772052 | 60-cycle counter (read), interval timer (write) | stop | stop | - |
| 764140-764156 | 177772060-177772067 | Chaosnet interface | Chaosnet contract (section 10) | Chaosnet contract | - |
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
guest state shows.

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
may not swap (uc-interrupt 43-46).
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
tick, if due; then keyboard events that are due and deliverable, one
per boundary. Provisional: one per boundary and the order tick before
key are the runtime's; the reference delivers one input per dispatch
and the lockstep over a typed session with a tick between keys closes
both.

**The tick** is due when `vtime` reaches `next_tick` (state contract
6.1). Several due at one boundary count as one tick (the reference's
adapter signals the TV once, `docs/reference.md`), and `next_tick`
becomes the next multiple of 16667 (decimal) above `vtime`. The tick
raises the frame interrupt only when bit 3 (interrupt enable) of the
stored TV control register is set, as the reference does (usim `tv.c`
`tv_assert_interrupt`; E12). No System 100 code sets bit 3 (shwarm
51-77 changes bit 2 only), so in a System 100 boot and session the
tick only advances `next_tick`, and the 60-cycle handler never runs.
When bit 3 is set, the tick runs the handler (uc-interrupt 307-327) as
follows; its request bit, which the handler clears, is never seen set
by the guest:

1. If `A-CHAOS-TRANSMIT-ABORTED`, as a signed 32-bit word, is negative,
   the handler calls `CHAOS-WAKEUP` and sets it to 1 (uc-interrupt
   314-317). The word is hidden Chaosnet device state (state
   contract 1.2), which the runtime holds as 0, so this step does
   nothing; the Chaosnet contract (section 10) owns it.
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
nothing; before any latch it returns 0. Lisp reads low then high
(`MICROSECOND-TIME`, `FIXNUM-MICROSECOND-TIME`, time 25-45); so does
the microcode (`READ-MICROSECOND-CLOCK`, uc-cadr 215-224;
`READ-USEC-TIME`, 241-251). The latch is device state that lives only
inside one operation in every System 100 reader, so it is not part of
the state image. Without deterministic time the read returns the
host's monotonic microseconds and does not advance anything.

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
by looping, and charges the slice budget one unit per 2000 (decimal)
microseconds. Between reads the microcode writes the beeper register
whenever the read value has passed the next click time (t0 + w, then
advanced by w per click, uc-hacks 17-28): those writes are clicks with
no guest-visible effect; a headless run ignores them, and a host that
sounds them receives one request per `%BEEP` carrying d and w, never
one per click. Without deterministic time the same closed form
applies to the host clock: the operation ends after d microseconds of
host time, which a host may shorten but the guest cannot tell apart.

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
reference. Provisional: bits 5-7, which the reference computes from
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
(section 8), initially 0: a run with no mouse events reads no buttons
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
origin, and the two mouse registers. The disk has none beyond the
block store and its write generation; the keyboard none (an event
waits in the log until delivered); the clock none at a boundary
(`vtime` is machine state). They belong in the state image's device
record (state contract 6.2, `bus_status` and the device-state record
it names). A run that boots the band (`lm_boot`) starts them at zero
with the CSR marked unwritten, and a key event waits while the CSR is
unwritten. A run from a loaded image whose device record is absent
has the CSR marked unknown: a keyboard event that falls due then stops
`UNIMPLEMENTED` naming the missing device record, rather than waiting
for ever, and an access to TV memory stops the same way.

## 9. Interfaces

The runtime exposes, with the `lm_` prefix:

| Function | Contract |
|---|---|
| `lm_devices_attach(lm_t *vm)` | installs the X-bus handler (reads pure) and the Unibus handler (reads may act) in their window slots for vm |
| `lm_disk_transfer(lm_t *vm, uint32_t command, uint32_t clp, uint32_t da, lm_disk_result_t *out)` | section 2.4: checks, moves the pages, records writes, fills status, memory address, final address and ECC; on a stop changes what 2.4 says and returns the stop |
| `lm_t0_op_disk_op` | the `%DISK-OP` handler, section 2.5 |
| `lm_t0_op_beep` | the `%BEEP` handler, section 5.3 |
| `lm_devices_tick(lm_t *vm)` | section 4: the 60 Hz handler at a boundary where the tick is due |
| `lm_kbd_deliver(lm_t *vm, uint32_t code)` | section 3.2: delivers one code; returns whether it was deliverable, changing nothing when it was not |
| `lm_tv_dump(lm_t *vm, FILE *out)` | section 6.3; native tool side only (`src/host/` or `tools/lm/`) |

The host block store of design 11.2 (`disk_read`, `disk_write` of
`struct lm_host`) is what `lm_disk_transfer` calls for a block; the
browser host supplies its own block store, display posting and input
capture behind the same interfaces, and none of them carries Lisp
semantics.

## 10. Dependencies

* Pager contract (plan S3.2): a call that says, before acting,
  whether resolving a fault on a virtual address needs any disk
  transfer (`lm_pager_fault_needs_disk(vm, va)` or the pager's
  equivalent), so `%DISK-OP` and keyboard delivery stop where the
  microcode would halt or may not swap; and the swap path calls
  `lm_disk_transfer` for its transfer. The swap's own run-light writes
  and clock reads are the pager's, not `lm_disk_transfer`'s.
* Misc-primitive contract (plan S3.10, the misc primitives of the
  instruction contract):
  the `ARGTYP` trap continuation restarting at `GAHDR`
  (`lm_trap_argtyp` or its equivalent), and the `%UNIBUS-READ`,
  `%UNIBUS-WRITE`, `%XBUS-READ`, `%XBUS-WRITE` rows that reach the
  handlers of section 1.
* Chaosnet contract (design 11.4): the Unibus registers
  764140-764156, `%CHAOS-WAKEUP` and the tick's transmit-abort wake-up.
  The boot writes the Chaosnet CSR three times before instruction
  35,951 (decimal, E12), so a boot past that point needs at least the
  CSR write. Without that contract those accesses stop
  `LM_MEM_DEVICE_ERROR` naming the Chaosnet register (`TODO.md`).
* State contract: a MACH device record for section 8's words.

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
`specified`.
