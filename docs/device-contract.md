# Device contract

This contract gives the guest-visible behaviour of the devices the
microinstruction emulator models (`docs/microcode-engine.md` section 8):
for each register, what a read returns, what a write does, its power-on
and bus-reset values, the interrupts it raises and the fields it
contributes to the state image's device record (DEVS). It is the prose
over `profiles/100/strata/devices.dl`, which holds every fact with its
citations, its status and, for a disputed fact, its default and the
basis of that default (`microcode-engine.md` 4.2). It is written for the
implementer of the device models, who works from it and the profile
tables alone.

Numbers are octal unless marked decimal; bit positions are decimal, bit 0
the least significant. Xbus addresses are physical word addresses;
Unibus addresses are Unibus byte addresses. A name in parentheses, such
as (`transfer_nxm`), is the `devices.dl` entry that holds the fact.

Where the documents and the reference simulator disagree, the model does
what usim does, and the entry records the documents' version as its
discrepancy and the experiment that settles it (section 11). The
exceptions are stops where usim's behaviour would give the guest a host
capability or hide a host failure, each naming its safety reason, and
deviations, departures from usim that the reference fork is to adopt,
where the entry gives usim's behaviour as its discrepancy and a
`TODO.md` item names the entry for the fork change.

## 1. Where devices live

The processor reaches devices through the bus access
(`microcode-engine.md` 8.1). Xbus I/O is 17000000-17377777, where each
word is a 32-bit register; the Unibus is 17400000-17777777, where word n
is Unibus byte address 2n and a register holds 16 bits, read into bits
15-0 with bits 31-16 zero and written from bits 15-0.

| Device | Bus | Addresses | Section |
|---|---|---|---|
| Disk controller | Xbus | 17377774-17377777 | 6 |
| TV memory and control | Xbus | 17000000-17077777, 17377760-17377767 | 8 |
| IOB: keyboard, mouse, beeper, clock | Unibus | 764000-764176 | 7 |
| Chaosnet interface | Unibus | 764140-764156 | 9 |
| Bus interface | Unibus | 766040-766136 | 3 |
| Unibus map registers | Unibus | 766140-766176 | 3 |

The addresses agree with the io table's (`strata/io.dl`) placement of the microcode's and
Lisp's device addresses and lie inside `cadr.dl`'s address ranges; the
profile test `tests/tools/test_profile_devices.rb` checks both. An
address no device claims answers as usim's bus does (`cadr.dl`
`bus_access`): an Xbus I/O read gives 0, a write is dropped and the bus
interface's Xbus NXM bit is set; an unclaimed Unibus address does the
same with Unibus NXM. The second disk controller's addresses
(17377770-17377773), which Lisp's units 10-17 path uses, are such
addresses. An address of a device usim models and the engine does not
(the tape controller, the debugger link, the Unibus map) stops
`UNIMPLEMENTED` naming it. The diagnostic interface (766000-766036) is
`cadr.dl`'s `spy_registers`: a write of the mode register, a read of
either flag register and a write of 1 to clock control act as usim's,
and every other access stops (`microcode-engine.md` 3.3).

**Stops.** Every stop of this contract is decided from the address, the
direction and, for the disk controller's START, the command register,
before the access changes anything: the device record is as it was
before the access, and no error bit or interrupt is raised. The machine
contract (8.12) gives what the step then does and the one form of the
report: the step's address and word, the physical address, the
direction, and the detail this contract names, if any.

## 2. The device record

The DEVS section of the state image (`microcode-engine.md` 6.2) holds
every device register, in one versioned record (`devices.dl` `devs`).
Its payload is little-endian:

* a u32 record version, 1, and a reserved u32, 0;
* one block per device, in the order `devs.blocks` lists them: a 4-byte
  ASCII tag, a u32 byte length, then the device's fields in the order of
  its `devs_fields`. A field is one u32, or a run of u32 where the field
  gives a count. The byte length is 4 times the number of u32.

Every block is an even number of u32, its tag and length words included;
a device whose fields would leave it odd ends with a reserved field
(`pad`, mask 0). With the version and its reserved word, the payload is
therefore a whole number of 8-byte units, as every state-image section
must be, whatever fields a device adds. The profile test checks the
parity of every block.

A reader rejects a version other than 1; a nonzero reserved word or
reserved field; a block missing, extra or out of order; a tag or byte
length other than the table's; a field with a bit set outside its mask;
a field that breaks its rule, including an index above its buffer
(section 2.1); and any byte after the last block. Each field's mask and
rule are in its `devs_fields` entry; the masks and cross-field rules
refuse every state the model cannot reach, so a record read and written
again stays byte-identical.

| Block | Device | Fields (u32 each) |
|---|---|---|
| `BUSI` | bus interface | `interrupt_status` (mask 137775), `error_status` (mask 11) |
| `DSKC` | disk controller | `command`, `clp`, `disk_address` (32 bits; 0 in the reset condition), `flags` (mask 277), `memory_address` (32 bits), `pad` |
| `IOBD` | I/O board | `csr` (mask 77), `keyboard_word` (24 bits), `mouse_y` (mask 77777), `mouse_x` (mask 7777), `microsecond_latch` (32 bits), `line_clock` (16 bits) |
| `TVDS` | TV | `mode` (32 bits), `sync_pointer` (mask 7777), `vertical_spacing` (32 bits), `sync_ram` (10000 x mask 377), `memory` (100000 x 32 bits), `pad` |
| `CHAO` | Chaosnet interface | `csr` (mask 113767), `host_address` (16 bits), `receive_size`, `receive_pointer` (mask 17777 each), `transmit_pointer` (mask 7777), `flags` (mask 1), `receive_buffer`, `transmit_buffer` (10000 x 16 bits each) |

The disk controller's `flags` are: bit 0 reset condition, 1 interrupt
request, 2 read-compare difference, 3 CCW cycle, 4 nonexistent memory,
5-7 unit 0's seek error, fault and attention. CCW cycle implies
nonexistent memory; the reset condition implies bits 1-4 clear. Bit 6
is never set (no unit is read-only and host storage failures stop the
run), and error-status bit 5 never (every Unibus-map access stops).

What the record does not hold is derived. Interrupt-status bit 1 always
reads 1, and bit 14 is the Xbus line, derived from the disk's stored
command and the TV's mode (section 4). The disk's interrupt enables are
bits 11 and 10 of the stored command. The controller is never active
between steps, so its not-active bit reads 1 outside the reset
condition, in which the whole status word reads 0 (6.4). Units 1-7 never
change. Unit 0's head position is not observable apart from the
disk-address register, which a transfer sets. The interrupt-control
register, the mode register and the interval timer's due time
(`timer_due`) are processor state (the CPU section), not device state.
The Chaosnet bit count derives from `receive_size` (section 9.2).

### 2.1 Buffer indices

Three devices index a buffer with a value the guest controls. Each index
field names its buffer and bound (`bounds`), and the reader checks it
before any use; the device models index only below the bound, so a
record that passes cannot make a model reach outside its buffer.

| Index | Buffer (u32 count) | Bound | Rule |
|---|---|---|---|
| TV `sync_pointer` | `sync_ram` (10000) | 7777 | the mask; every value indexes |
| Chaosnet `receive_size` | `receive_buffer` (10000) | 10000 | at most the buffer |
| Chaosnet `receive_pointer` | `receive_buffer` | 10000 | at most `receive_size` when that is nonzero; equal to it exactly when `receive_empty` is set |
| Chaosnet `transmit_pointer` | `transmit_buffer` (10000) | 7776 | leaves the two words a transmission appends inside the buffer |

The TV `memory` is reached only by its register range, which is exactly
its length. The Chaosnet buffers are 10000 words (4096 decimal), usim's
length; a reader compares, it does not mask.

## 3. The bus interface

The bit layouts are `cadr.dl`'s (`bus_interface_registers`,
`unibus_map`); this section gives the behaviour.

| Address | Register | Read | Write | DEVS |
|---|---|---|---|---|
| 766040 | interrupt status | the stored register, bit 1 set, bit 14 the Xbus line (section 4) | bits 0 and 10-13 (mask 36001) take the written bits | `interrupt_status` |
| 766042 | interrupt clear | 0, sets Unibus NXM | bits 2-9 and 15 (mask 101774) of the interrupt status take the written bits | - |
| 766044 | error status | bits 0 (Xbus NXM), 3 (Unibus NXM); others 0 | clears every bit, data ignored | `error_status` |
| 766046-766076, 766120-766136 | undecoded | 0, sets Unibus NXM | dropped, sets Unibus NXM | - |
| 766100-766116 | debugger link | stop `UNIMPLEMENTED` | stop `UNIMPLEMENTED` | - |
| 766140-766176 | Unibus map | stop `UNIMPLEMENTED` | stop `UNIMPLEMENTED` | - |

After a write of 766040 or 766042, a Unibus device that holds an
interrupt request presents it again (section 4).

Both registers are 0 at power-on (`power_on`). Error bits are set only
by the processor's own bus cycles (`error_sources`): Xbus NXM by an
unclaimed Xbus I/O address, Unibus NXM by an unclaimed or undecoded
Unibus address. A disk transfer that meets nonexistent memory reports it
in the disk status, not here. Unibus map error is never set, since every
Unibus-map access stops.

The debugger link stops because it reaches a second machine through a
host channel, a capability the guest never has (`debugger_link`); the
Unibus map stops because it opens a path from Unibus cycles to any Xbus
word (`unibus_map_registers`). A read of 766042 or of an undecoded
address returns 0 where usim returns an uninitialised word, so no host
residue reaches the guest.

## 4. Interrupts

The processor's interrupt request is the OR of interrupt-status bits 14
(Xbus) and 15 (Unibus) (`processor_request`; `cadr.dl`
`interrupt_control`). How the microcode services it is the guest's
business, but the models rely on its protocol: it reads 766040, takes a
Unibus interrupt by its vector when bit 15 is set and otherwise looks at
the TV's flag and then, while a disk command is outstanding, at the
disk's status bit 3; after a Unibus interrupt it writes 0 to 766042 and
6000 to 766040.

**Unibus** (`unibus_acceptance`). A device raises an interrupt with its
vector. With interrupt-status bit 10 set, the bus interface accepts it
at once: bits 9-2 take the vector's bits 9-2 and bit 15 is set,
replacing any vector still pending. With bit 10 clear the interrupt is
not accepted; whether the device keeps it and presents it again at the
next write of 766040 or 766042 is part of the device's contract. Bits 0,
11 and 12-13 have no effect and no device has priority over another. The
vectors are each device's (sections 7 and 9).

**Xbus** (`xbus_line`). Bit 14 is the Xbus interrupt-request line
itself: it is read-only and reads 1 exactly while some Xbus device
requests (`sys/doc/cadr.text` 1483-1484, "the interrupt-request line on
the Xbus"; `sys/cc/ldbg.lisp` 340, "Xbus interrupt (read only)"). The
bus interface stores nothing for it, and neither 766040 (mask 36001) nor
766042 (mask 101774) writes it. The line is the OR of the devices'
requests, each held by its device as a level:

* the disk controller's: command bit 11 (done interrupt enable) set,
  outside the reset condition. The controller is never active between
  steps (section 2), so this is the CADR's level, not-active AND
  command bit 11, which "will keep happening until you clear this
  bit" (`sys/doc/disk.text` 177-180). It begins at a command write
  with bit 11 set and ends at a command write with it clear or at the
  write of 16 (6.4). The microcode writes a command with bit 11 set
  only just before START, with no interrupt check between
  (`sys/ucadr/uc-disk.lisp` 110-125), and writes 0 once an operation
  has completed (156-161), so it sees the request exactly from a
  completion to that write. Status bit 3, the controller's own
  request flag (`flags` bit 1), keeps its own rule (6.7);
* the TV's, mode bit 3 AND mode bit 4: it ends at a mode write that
  clears either bit or a bus reset (which clears bit 4) and starts at a
  tick or a mode write that makes both set (8.2).

The models derive bit 14 where it is read, at a read of 766040 and at
the processor's interrupt check (`processor_request`), from the disk's
stored command and reset condition and the TV's mode; no stored copy
exists.

## 5. Bus reset

Every write of interrupt control with bit 28 set resets the busses
(`trigger`; `cadr.dl` `interrupt_control` `bus_reset`). The PROM does
it before its first Unibus access and the microcode at the start of
each boot. A bus reset does not reach the mode register, main memory or
the processor. Its effect per device:

| Device | Effect |
|---|---|
| Bus interface | error status cleared; interrupt status unchanged, though bit 14 as read loses the TV's part (section 4) (`bus_reset` `bus_interface`) |
| Disk controller | none (`bus_reset` `disk_controller`) |
| I/O board, Chaosnet | none (`bus_reset` `iob`, `chaosnet`) |
| TV | mode bit 4, the vertical flag, cleared (`bus_reset` `tv`) |

## 6. The disk controller

### 6.1 Units

The controller has units 0-7, selected by disk-address bits 30-28
(`units`). Unit 0 is the attached disk and is on-line; units 1-7 are
off-line and never change. Unit 0's geometry (cylinders, heads, blocks
per track) is its drive type's, which the attach takes from the label
(`disk.dl`; the release disk is a T-300: 815 cylinders, 19 heads, 17
blocks per track, decimal) and requires to equal the drive type the
oracle is configured with, since usim takes it from that configuration. The attach refuses an image that does not
hold every block of that geometry, so every block a seek accepts exists.
No unit is read-only.

At power-on the command, CLP and disk address are 0, every flag is
clear, and unit 0 is at block 0 with memory address 0 (`power_on`).

### 6.2 Registers

| Address | Read | Write | DEVS |
|---|---|---|---|
| 17377774 | status (6.3) | command (6.4) | `command`, `flags` |
| 17377775 | memory address: unit 0's last memory reference; 0 for units 1-7 | CLP, all 32 bits | `clp`, `memory_address` |
| 17377776 | disk address as stored | disk address, all 32 bits | `disk_address` |
| 17377777 | ECC: 0 | START (6.5); data ignored | - |

In the reset condition (6.4) every register reads 0, the status word
with its not-active bit included (`reset_condition`): this rule comes
before 6.3. The CLP and the
command cannot be read back. The memory address reads all 32 bits as
the transfer computed them, which leaves bits 23-22 (the controller
type the microcode's recovery path reads) 0, Trident, for every page
below 2^22 (`address_clp`).

### 6.3 Status

The status word (`status_word`):

| Bit | Meaning | Source |
|---|---|---|
| 22 | read-compare difference | `flags` bit 2 |
| 21 | CCW cycle: the nonexistent memory was a CCW fetch | `flags` bit 3 |
| 20 | nonexistent memory | `flags` bit 4 |
| 10 | seek error, selected unit | unit 0's flag; 0 for units 1-7 |
| 9 | not on-line, selected unit | 0 for unit 0; 1 for units 1-7 |
| 6 | fault, selected unit | unit 0's flag; 0 for units 1-7 |
| 3 | interrupt request | `flags` bit 1 |
| 2 | attention, selected unit | unit 0's flag; 0 for units 1-7 |
| 1 | any attention | unit 0's attention |
| 0 | not active | 1 |

In the reset condition the whole word reads 0 instead (6.2). Outside it,
every other bit reads 0: no rotation, seek time, parity, ECC, overrun,
timeout or selection error is modelled, and transfer aborted (bit 13) is
never set.

### 6.4 Command writes and the reset condition

A write of register 0 (`command_write`):

* 0 stores command 0 and leaves the reset condition;
* exactly 16 resets the controller (`reset_condition`): command, CLP and
  disk address become 0, flags 1-4 clear, and the reset condition is
  entered, in which every register reads 0 and every write other than 0
  or 16 to register 0 is dropped, START included. Unit 0's flags and
  memory address are unchanged;
* any other value is dropped in the reset condition; otherwise it
  becomes the command.

Each write therefore sets or ends the disk's Xbus request by the
command bit 11 it leaves (section 4). A command write changes no error
flag and not status bit 3. Of the
command, bits 3-0 (code), 8 (fault clear), 9 (recalibrate), 10
(attention interrupt enable) and 11 (done interrupt enable) have an
effect; 16 with other bits set is an ordinary command whose START stops
(6.5).

### 6.5 START

A START runs the command code (command bits 3-0) on the selected unit
to completion before the write's step ends (`start`, `timing`). Three
tests are made in this order, and the first that holds decides:

1. In the reset condition the START is dropped (6.4).
2. If the selected unit is off-line nothing happens at all, whatever the
   command code: no register, flag or interrupt changes, no completion
   follows and the step does not stop (`start_offline`).
3. Otherwise the unit is unit 0 and the code selects a row of this
   table.

| Code | Command | Effect on unit 0 |
|---|---|---|
| 0, 10, 11 | read, read-compare, write | the transfer of 6.6 |
| 4 | seek | moves to the disk address's position, or, if any of cylinder, head and block lies outside the geometry, sets seek error and does not move; attention is set in both cases |
| 5 | at ease, and with bit 9 recalibrate, and with bit 8 fault clear, in that order | at ease clears attention; recalibrate moves to block 0 and clears fault and seek error and sets attention; fault clear clears fault |
| 6 | offset clear | none |
| any other | | stop `UNIMPLEMENTED`, decided before the START changes anything, with the command word as the report's detail (`unsupported_commands`). usim exits here, and only for an on-line unit, which is why test 2 comes first |

Seek, at ease, recalibrate and fault clear leave the disk-address
register as it was. Unit 0's seek error, fault and attention change only
as this table and 6.6 say: a seek or transfer that succeeds leaves them
as they were, so a seek error stays until a recalibrate. Every command that runs ends with the completion of
6.7.

### 6.6 The transfer

With command code c, CLP p and disk address a (`transfer`):

1. Unit 0 seeks to a's cylinder, head and block. If any lies outside the
   geometry, seek error is set and nothing else changes: no CCW is read
   and the disk address, memory address and flags 2-4 keep their values
   (`transfer_bad_start`). The command completes.
2. Flags 2-4 are cleared.
3. For i = 0, 1, ...: CCW i is the word at p + (i mod 65536), the 16-bit
   offset added to the whole CLP (`transfer_ccw_list`). Bits 23-8 of the
   CCW give the page's address; bit 0 set means another CCW follows.
   Every memory reference, CCW or data, takes its address modulo 2^22
   (decimal) and reaches only physical memory (`transfer_memory_width`);
   the memory-address register reports the unreduced address.
4. The page moves whole: read stores the block into the page, write
   stores the page into the block, read-compare compares them and sets
   read-compare difference if any word differs, without stopping. CCW
   i+1 is read after page i has moved, so a read can replace CCWs later
   in its own list (`transfer_order`). Read and read-compare take the
   block from the store before checking the page; write checks the page
   before storing the block.
5. If the CCW's bit 0 is clear the transfer ends. Otherwise the block
   advances: block, then head, then cylinder, each wrapping to 0 at the
   geometry's count. Advancing past the last cylinder sets seek error
   and ends the transfer before the next CCW is read
   (`transfer_end_of_disk`).

A CCW fetch, or a page, at or above the configured memory sets
nonexistent memory, and for a CCW fetch also CCW cycle, and ends the
transfer without moving that page (`transfer_nxm`). The microcode treats
nonexistent memory as fatal.

When the transfer ends, the disk-address register holds unit 0's
position: unit 0 x 2^28 + cylinder x 2^16 + head x 2^8 + block
(decimal powers), so bit 31 and any other bits of a outside the four
fields are 0. The position is the block of the last CCW the transfer
fetched or tried to fetch, whether or not its page moved: after a
nonexistent-memory end it is the block whose CCW or page failed
(`transfer_nxm`), and after an end past the last cylinder it is the
last block moved, since the failed advance does not move the unit
(`transfer_end_of_disk`). The memory address is the
last word of the last page moved (its address + 377), or the failing CCW
address, or the failing page's first address.

A block is 400 words, 1024 bytes (decimal), each word low-order byte
first (`block_format`), the band format's order.

**Storage** (`storage`). A read takes the block as last written, or the
base image's block when none was. A write stores the block in the write
overlay, advances the disk's write generation and sets the block's
write mark, which the host's write-behind takes between slices
(design.md 10.2; the guest never sees it). A base read that
fails, a full overlay, or a block a partial state image (a fixture that
records only some blocks, `microcode-engine.md` 6.2) does not hold stops
the run `FAULT` naming the block, before that block moves; what moved
before it stays moved. A CCW or page in a frame a partial state image
does not hold stops the run `FAULT` naming the frame
(`state-contract.md` 3.6), at the same point: the report's physical
address and direction are the controller's access to the frame, and its
detail the block about to move. The controller never reports a host failure in
its status.

### 6.7 Completion and interrupts

Every command that runs completes inside its START write
(`done_interrupt`). At completion, if command bit 11 is set, the
controller sets its interrupt request (status bit 3, `flags` bit 1), and
the controller, idle again with bit 11 set, requests on the Xbus
(section 4). Status bit 3 then stays set until a controller reset; the
Xbus request lasts until a command write clears bit 11 or the write of
16. A command write that sets bit 11 while the controller is idle
requests at once, as on the CADR. The controller never raises an
attention interrupt (`attention_interrupt`).

### 6.8 Timing

A command takes no time (`timing`): outside the reset condition the
not-active bit never reads 0, and no seek, rotation or recalibrate
delay exists. Under deterministic time
a command charges no virtual time. The engine needs no continuation
for the disk.

### 6.9 How the PROM and the microcode use it

The PROM waits for not-active, selects unit 0, issues fault clear (405)
and recalibrate (10001005, bit 21 ignored), waits for status bits 4, 5,
6, 8, 9 and 10 to clear, and then reads and writes single blocks with a
one-CCW list at physical 777, failing on any of status bits 4-7, 9-20
and 23 (`promh` 637-731). The microcode writes the command with bit 11
set, then the CLP, the disk address and START, and takes the completion
at interrupt level; it reads all four registers there, retries on seek,
timeout and similar errors with recalibrates, treats selection, fault,
off-line, parity and nonexistent-memory errors as fatal, and finally
writes 0 to the command register (`uc-disk` 106-270). `%DISK-OP` passes
the Lisp command word through unchanged, so any command code can reach
START.

### 6.10 Security

The guest drives every disk transfer, so its bounds are checked, not
assumed:

* every memory reference is checked against the configured memory
  before it is made; one outside is the guest-visible nonexistent-memory
  error, never a host access;
* the disk address is checked against the geometry before the first
  block and at each advance; the attach guarantees the image holds every
  block of the geometry, and the block store checks each block against
  the image again;
* a transfer moves at most one block per CCW and ends at the last block
  of the geometry, so one START moves at most the disk's block count
  (263245 for the release disk, decimal) whatever the CCW list holds;
  the CCW offset wraps at 65536 and cannot index outside the 2^22-word
  space. Since that work happens inside one step, the run loop's budget
  charges each block moved, so one microinstruction cannot buy unbounded
  host work;
* host storage failures stop the run instead of becoming a status.

## 7. The I/O board

### 7.1 Registers

The I/O board (`iob`) answers Unibus 764000-764176 except the Chaosnet
interface's 764140-764156 (section 9).

| Address | Read | Write | DEVS |
|---|---|---|---|
| 764000-764076 | stop `UNIMPLEMENTED` | stop `UNIMPLEMENTED` | - |
| 764100 | `keyboard_word` bits 15-0; clears CSR bit 5 | dropped | `keyboard_word`, `csr` |
| 764102 | `keyboard_word` bits 23-16 in bits 7-0, bits 15-8 zero | dropped | `keyboard_word` |
| 764104 | `mouse_y`: Y counter (11-0), tail, middle, head (12-14); clears CSR bit 4 | dropped | `mouse_y`, `csr` |
| 764106 | `mouse_x`: X counter (11-0); raw encoder bits 15-12 read 0 | dropped | `mouse_x` |
| 764110 | 0; a speaker click | a speaker click, data ignored | - |
| 764112 | CSR bits 5-0; bits 15-6 read 0 | bits 3-0 take the written bits | `csr` |
| 764114-764116 | stop `UNIMPLEMENTED` | stop `UNIMPLEMENTED` | - |
| 764120 | latches the virtual time into `microsecond_latch`, returns its bits 15-0 | dropped | `microsecond_latch` |
| 764122 | `microsecond_latch` bits 31-16 | dropped | `microsecond_latch` |
| 764124 | `line_clock` | arms the interval timer | `line_clock` |
| 764126 | 0 | stop `UNIMPLEMENTED` | - |
| 764130-764136 | stop `UNIMPLEMENTED` | stop `UNIMPLEMENTED` | - |
| 764160-764166 | 0 (the serial interface, not modelled) | dropped | - |
| 764170-764176 | 0 | stop `UNIMPLEMENTED` | - |

No access here sets an error bit (`read_only_writes`). The stops are
where usim ends its process (`errx`), so a guest that reaches one has
already left the reference's behaviour.

The CSR's bits are: 0 remote mouse enable, 1 mouse interrupt enable,
2 keyboard interrupt enable, 3 clock interrupt enable, 4 mouse ready,
5 keyboard ready, 6 clock ready. Only bits 3-0 are written; bit 6 is
never set (`csr`, `interval_timer`).

### 7.2 Keyboard

The keyboard is a 24-bit word (`keyboard_input`). Taking a word w: if w
is a boot word the boot signal is raised first (`microcode-engine.md`
3.7); then `keyboard_word` becomes w, CSR bit 5 sets, and with CSR bit 2
set vector 260 is raised. The host offers its queued words one at a time
and only while CSR bit 5 is clear, between slices under interactive
time. Under deterministic time keyboard words, mouse events (7.3) and
packets are one log, delivered in order: at each boundary the engine
takes events whose count has been reached while the head event's device
can take it, so a word or packet its device cannot take holds back every
later event (`adapter-events.c` 760-762). A word not taken
stays in the host's queue, outside the record. The microcode's handler
reads 764102 and then 764100 (`uc-interrupt` 120-128), which clears
bit 5 and lets the next word in.

The boot words are usim's, 077600046 cold and 077600062 warm
(`boot_word`, `profiles/100/evidence/H20.md`). `lm_boot_signal` takes its
word at once, whatever CSR bit 5 holds, so a hung guest cannot refuse the
host's reset; a host keyboard word equal to either is taken the same way,
when bit 5 is clear. A host keyboard word wider than 24 bits, and a
mouse count outside -2048 to 2047 (decimal, 7.3), are refused at the
host interface. The microcode's own code, from location 10, reads bit 5 and
the low six bits to choose cold or warm.

### 7.3 Mouse

On the CADR the mouse reaches the guest only through the I/O board: a
12-bit X and a 12-bit Y counter that follow the mouse's motion, the
three switches in 764104 bits 12-14 (1 pressed: 12 tail, 13 middle,
14 head), and CSR bit 4, set by any change and cleared by a read of
764104 (`iob` 80-95). The board holds no position; the cursor position
and the button history are the guest's, kept in A memory by the
microcode.

The guest polls the counters. The 60-cycle work of the Xbus interrupt
handler calls `TRACK-MOUSE` (`uc-interrupt` 320), so it runs at an
interrupt entry after a tick, not at every tick (section 8.2;
`profiles/100/evidence/E12.md`). At an idle Listener the only such entry
is the TV's frame interrupt, which needs mode bit 3; System 100 sets it
only in `SI:SETUP-CPT` (called directly, by `TV:SET-TV-SPEED`, or by
`LISP-REINITIALIZE` from the user), never in a boot, so after a boot the
counters are read only at disk completions until the guest runs
`(si:setup-cpt)` (E12, Idle mouse tracking). Unless the cursor is disabled
(`A-MOUSE-CURSOR-STATE` 0, `uc-track-mouse` 137-139) it reads 764104
and then 764106 (140-148). When bits 12-14 differ from its last reading
it sets `A-MOUSE-WAKEUP` and appends the microsecond clock,
`A-MOUSE-X`, `A-MOUSE-Y` and the three bits to the buttons buffer
(149-172). It takes each counter's change since its last reading as a
12-bit difference with bit 11 its sign, -2048 to 2047 (173-182), scales
it by speed-dependent factors Lisp sets (`MOUSE-SPEED-HACK`,
`sys/window/mouse.lisp` 222-236, positive by default) into an internal
position, and moves `A-MOUSE-X` and `A-MOUSE-Y`, the cursor's column and
row, when that position has moved more than one pixel, waking the mouse
process (183-280). A positive change of the X counter moves the cursor
right and of the Y counter down: derived from those lines and the
default factors, and seen in the S4.2 pointer session, where positive
changes of both move the cursor from (0, 0) to (480, 432)
(`profiles/100/evidence/E12.md`, The pointer session). Lisp reads
764104 itself for the switches when the buttons buffer is empty (`TV:MOUSE-BUTTONS`,
`mouse.lisp` 120-135, observed in E12), as a word with a 1 for each
button held down: bit 12 is button 0, `MOUSE-L`, 13 `MOUSE-M` and 14
`MOUSE-R` (`sys/io/rddefs.lisp` 212-214). A press and its release
between two readings are therefore not seen.

The device (`mouse_input`) takes a mouse event: a signed X count dx and
Y count dy, each -2048 to 2047 (decimal), and the switch state b, 0 to
7, bit 0 the tail switch. It adds dx and dy to the counters modulo 4096
(decimal), sets 764104 bits 14-12 to b, sets CSR bit 4 and, with CSR
bit 1 set, raises vector 264. Every event does all of this, one that
changes nothing included: a convention, since the board sets bit 4 only
for a change (`iob` 46-47). A logged event is a change by definition,
so delivery never depends on the counters' state; System 100 does not
read CSR bit 4 for the mouse (`TRACK-MOUSE` reads 764104 whatever it
holds), and usim sets it at every event (`iob.c` 129). The range is what one `TRACK-MOUSE` reading
can carry; events taken between two readings add, and their sum reads
as itself only while it stays in the range, as on the CADR. The runtime
has no remote mouse (CSR bit 0, the mouse through the keyboard, `iob`
37-38): events feed the counters whatever bit 0 holds. The one Lisp
write of 764112 in a boot stores 4, leaving bits 0 and 1 clear
(`profiles/100/evidence/E12.md`), and the release's other writes read
it first and keep the bits they do not set (`sys/io1/serial.lisp` 359);
provisional until a register trace of the CSR writes over a session
shows none sets bit 0. 764106 bits 15-12, the
raw encoder inputs, read 0 (`mouse_x`).

Under interactive time the host offers mouse events between slices
(`lm_cadr_iob_mouse`). As host policy, not device behaviour, the page's
run loop (`web/machine.ts`) offers a change of the switches only once a
chunk that started two 60 Hz frames of guest time (33,334 microseconds)
after the last change the board took has run, so, while `TRACK-MOUSE`
runs at every frame (after `(si:setup-cpt)`, above), a reading falls
between a press and its release even when the browser reports both at
once, as a tap or a short trackpad click does. The events behind a
waiting change wait with it, in order; motion ahead of it is offered at
once, and no event is dropped. Under deterministic time they come only from the
event log, as `mouse` lines, delivered at a boundary in log order with keyboard words and packets
(7.2); the counters take every event, so a mouse event waits only
behind an earlier event its device cannot take. The host interface
refuses mouse input under deterministic time.

The event line (`docs/reference.md`, Deterministic mode) is
`COUNT mouse DX DY B`, separated as the log's other lines: `DX` and `DY`
match `0|-?[1-9][0-9]*`, -2048 to 2047; `B` is one digit 0-7, the switches pressed (1 tail,
`MOUSE-L`; 2 middle; 4 head, `MOUSE-R`). A reader refuses any other
spelling (`+5`, `05`, `-0`, a two-digit `B`) and any value out of range.
The fork writes the line with single spaces. Separators differ between
the readers as for every line: the fork accepts runs of spaces and tabs,
T0 exactly one space; this changes which lines are accepted, never what
an accepted line does.

The reference fork applies a mouse event exactly so, through one entry
(`iob.c` 111-134), and nothing in it writes A memory. Its event log
takes and records the `mouse` line in this form (`adapter-events.c`
40-50, 449-456). Its host backends turn pointer motion and button changes
into events (`mouse.c` 30-52, `sdl3-mouse.c` 19-30, 88-140), which the
SDL3 backend queues for the CPU thread to apply, at a boundary under
deterministic time and from `iob_poll` under live time
(`adapter-events.c` 61-65). That every event sets CSR bit 4, and that the
counters take events whatever CSR bit 0 holds, rest on usim
(`mouse_input`).
No release source found enables vector 264 for the mouse; the serial
interface's channel uses vector 264 (`sys/io1/serial.lisp` 348-358).

Reading the cursor position is an observation the host may make, not
device behaviour. A host that tracks an absolute pointer by closed loop
reads A memory 116 and 117 (`A-MOUSE-X`, `A-MOUSE-Y`, which are Lisp's
`TV:MOUSE-X` and `TV:MOUSE-Y`) at slice ends: fixnums whose 25-bit
pointer field, bit 24 the sign, is the arrow's reference point in pixels
of the mouse sheet, by default the main screen at the frame buffer's top
left, 768 by 939. Lisp, not the microcode, clamps the cursor to [0, 767]
by [0, 938] when its mouse process runs, so the host clamps both its
target and the reading before taking their difference. The gain per
count rises with speed from 1/3 to 8/3 (X) and 0.3 to 2.4 (Y), so the
loop sends at most 3/8 of the error; the external position has one
pixel of hysteresis, so a 1-pixel error counts as converged. A slice can
end inside `TRACK-MOUSE`, so a reading is current only when A memory 552
and 553 (`A-MOUSE-LAST-H1`, `-H2`, raw words `TRACK-MOUSE` stores
unmasked from its bus reads) equal the words a read of 764104 and 764106
would return (bits 31-16 zero), taken without the read's clearing of CSR
bit 4, at two successive slice ends with no event offered between them;
the loop sends its next correction only then, keeps the counts
outstanding per reading within 1024 (beyond about 1536 the position jumps by
2^22), and does not run while A memory
115 (`A-MOUSE-CURSOR-STATE`) is 0. Facts, the experiment and what is
provisional are in `profiles/100/evidence/mouse-position.md`.

The page's loop (`web/pointer.ts`, run by `web/machine.ts` at every
chunk boundary) follows these rules. Per axis it sends 3/8 of the
error, rounded toward zero, at least one count once the error exceeds a
pixel and at most 1024, as one event per current reading, so nothing
is outstanding but that event. Its chunk boundary is the slice end
above. It tells "no event offered between them" from the board's words
themselves: the two boundaries' 764104 and 764106 words must be equal.
After its own correction no reading is current until the next
boundary; a queued event, offered just before a boundary with no guest
run between, either changes a word or leaves both as they were and
carries nothing outstanding.
It drives only after the host pointer
has moved to a new place, so a guest warp stands while the pointer
rests, and a drive ends when both errors are within a pixel, when the
cursor state is 0, or after 12 current readings in a row with no
smaller error than the drive's best (the arrow held short of the
target, as on a smaller mouse sheet). A button change waits until the
drive toward the place queued before it has ended, or until no current
reading has arrived for 100 ms of host time; the drive itself goes on,
and the next current reading resumes it, undoing a warp the guest made
meanwhile. The words `lm_mouse_observe` returns are
the guest's: the loop decodes them with integer operations and clamps
them to the sheet before use.

### 7.4 Clocks, interval timer and beeper

The microsecond clock reads the virtual time (`clock_time`,
`microcode-engine.md` 9): a read of 764120 latches the low 32 bits of `vtime` and,
under deterministic time, then advances `vtime` by one microsecond; 764122
returns the latch's high half and changes nothing.

`line_clock` increments, modulo 65536 (decimal), at each 60 Hz tick
(`line_clock`).

A write of n to 764124 arms the interval timer (`interval_timer`): the
CPU section's `timer_due` becomes the virtual time plus 16 x n, replacing
an armed timer. When the virtual time reaches `timer_due` at a boundary
the timer disarms and raises vector 274, whatever CSR bit 3 holds; CSR
bit 6 never changes.

Every reference to 764110 is a speaker click: the device reports it to
the host's audio service with the virtual time and keeps no state, since
the speaker level is not readable.

### 7.5 Interrupts, power-on and bus reset

The board raises its vectors at the event only and holds no request
(`iob_interrupts`): an interrupt the bus interface does not accept is
lost, setting an enable while its ready bit is set raises nothing, and a
write of 766040 or 766042 presents nothing again. A vector it raises
replaces one pending (section 4), so a keyboard interrupt replaced
before the microcode takes it leaves CSR bit 5 set and stops keyboard
input until the guest reads 764100, as in usim.

At power-on every field is 0 and the timer is disarmed (`power_on`). A
bus reset changes nothing (`bus_reset` `iob`).

## 8. The TV

### 8.1 Registers

| Address | Read | Write | DEVS |
|---|---|---|---|
| 17000000-17077777 | the memory word | stores the word | `memory` |
| 17377760 | `mode`, all 32 bits | `mode` takes all 32 bits | `mode` |
| 17377761 | `sync_ram[sync_pointer]` when `vertical_spacing` bit 7 is set, else 0 | `sync_ram[sync_pointer]` takes bits 7-0 when bit 7 is set, else dropped | `sync_ram` |
| 17377762 | 0, sets Xbus NXM | `sync_pointer` takes bits 11-0 | `sync_pointer` |
| 17377763 | 0, sets Xbus NXM | `vertical_spacing` takes all 32 bits | `vertical_spacing` |
| 17377764-17377767 | 0, sets Xbus NXM | dropped, sets Xbus NXM | - |

The memory is 100000 words (32768 decimal); the microcode's run lights
(17051763) are a word of it. A virtual page whose map entry names
physical page 36000 reaches the memory by `cadr.dl`'s `tv_page_rule`
(physical address 17000000 plus VMA bits 14-0), which the bus access
applies before the device sees the address.

The mode bits are 1-0 clock mode, 2 black on white, 3 interrupt enable,
4 vertical flag. Every bit reads as written (`mode`); the schematic
(`cadrtv/nxbctl` F11) and usim's notes put read-only sync status in
bits 5-7, which usim's code does not model. The
sync RAM and vertical spacing hold what the guest writes and change
nothing on the display. Reads of the write-only registers return 0 where
usim leaves the bus word uninitialised, so no host residue reaches the
guest.

### 8.2 Vertical interrupt

At each 60 Hz tick the TV sets mode bit 4, the vertical flag, whatever
bit 3 holds (`vertical_interrupt`). The TV requests an Xbus interrupt
exactly while mode bits 3 and 4 are both set, as a level:
interrupt-status bit 14 reads 1 while they are (section 4). So a tick
with bit 3 set requests; a mode write that sets bit 3 while bit 4 is
set, or bit 4 while bit 3 is set, requests at once; a mode write that
clears either bit, or a bus reset (which clears bit 4), ends the TV's
request; and no disk command write affects it. This is the CADR's rule:
the sync program sets the flag once per frame, and the request is the
74S08 AND of `MODE INTR ENB` and `VERT FLAG` driven onto `XBUS.INTR L`
(schematic sheets `cadrtv/nxbctl` D10, `cadrtv/nsyreg` C04,
`cadrtv/xbdata` F14; E12, TV frame interrupt: the schematics).

The microcode's Xbus entry (`INTRX0`) is reached for every Xbus
interrupt, the disk controller's included, and, while the PDP-11
arbitrates the Unibus, when no Unibus channel is ready (`uc-interrupt`
68, 289). It finds bit 4, writes the mode back with it clear and runs
its 60-cycle work: Chaosnet retry, disk idle time, mouse tracking and
the sequence-break clock (`uc-interrupt` 307-327). Nothing in a boot
sets bit 3 (E12), so that work runs at the next such entry after a
tick. `SI:SETUP-CPT` sets bits 3 and 2 of the main TV's mode (E12, Idle
mouse tracking), after which the frame interrupt itself enters `INTRX0`.

With bit 3 set, the `INTRX0` that finds bit 4 and writes it clear ends
the TV's request, so after `(si:setup-cpt)` the processor sees an Xbus
request once per frame plus the disk's, as on the CADR. A stored latch
in its place, set at a tick and cleared only by a disk command write,
would re-enter the interrupt handler at every interrupt check between
the two, which at an idle Listener more than doubles the steps per
macroinstruction (E12, The latch after `(si:setup-cpt)`, which gives
the measurement and the regression bound).

### 8.3 Display, power-on and bus reset

The display reads the memory as lines of 768 pixels (decimal), 24 words
each, from word 0; pixel i is bit i mod 32 of word i / 32, bit 0
leftmost (`display`). Mode bit 2, `MODE BOW` (`cadrtv/nxbctl` F12),
selects the polarity: with it clear a 1 bit is white and a 0 bit black,
with it set a 1 bit is black and a 0 bit white. The release's own
writers of the bit say so (`TV:BLACK-ON-WHITE` sets it, "display one
bits as black and zeros as white"; `TV:WHITE-ON-BLACK` clears it, "one
bits as white and zeros as black", `sys/window/shwarm.lisp` 51-69), and
usim paints the same (the reference fork's `tv.c` 245, 298-303). Every
host shows the polarity the bit selects, the browser page included: the
page does not invert it. Power-on clears the bit and no boot writes it
(E12, TV frame interrupt: the schematics), so a machine started from
power-on shows white on black until the guest sets it, as
`(si:setup-cpt)` does (bits 3 and 2, 8.2); the Listener checkpoint the
page ships is taken after `(si:setup-cpt)` and shows black on white
(design.md 11.2). The screen height is the host's configuration: 896
lines for the CPT monitor, 963 for usim's "other", which the oracle runs
(decimal). The display changes no device state.

At power-on every field is 0 (`power_on`). A bus reset clears mode bit
4 and nothing else (`bus_reset` `tv`): on the CADR the Xbus reset line
clears only the flag, and mode bits 3-0 clear only at power reset
(`cadrtv/nxbctl` E14, F12). The reference fork does the same.

## 9. The Chaosnet interface

### 9.1 Registers

The CSR's bits are: 0 timer interrupt enable (no effect), 1 loopback,
2 match any destination (no effect), 3 receiver clear, 4 receive
interrupt enable, 5 transmit interrupt enable, 6 transmit aborted,
7 transmit done, 8 transmitter clear, 12-9 lost count, 13 reset, 14 CRC
error, 15 receive done.

| Address | Read | Write | DEVS |
|---|---|---|---|
| 764140 | `csr` | the CSR write (9.3) | `csr` |
| 764142 | `host_address` | appends to the transmit buffer | `host_address`, `transmit_buffer`, `transmit_pointer` |
| 764144 | the next received word (9.2) | dropped | `receive_buffer`, `receive_pointer`, `receive_size`, `flags` |
| 764146 | 16 x `receive_size` - 1 (decimal) when nonzero, else 7777 | dropped | `receive_size` |
| 764150 | 0 | dropped | - |
| 764152 | `host_address`, and transmits (9.4) | dropped | - |
| 764154-764156 | 0 | stop `UNIMPLEMENTED` | - |

No access here sets an error bit. `host_address` is power-on
configuration, fixed for the session: the address of the site the disk's
pack name selects ([worlds.md](worlds.md) 3.3), and after a state image
load the address the image holds. Lockstep needs the oracle's, which
usim takes from its host table.

### 9.2 Receiving

The host offers a packet of 1 to 10000 words (4096 decimal): its data,
then the destination, source and CRC words (`receive`). The device takes
it only while `receive_empty` is set, whatever the CSR holds; a packet
not taken stays with the host. Taking it fills `receive_buffer` from
word 0, sets `receive_size` to its length, clears `receive_empty`, sets
`receive_pointer` to 0 and CSR bit 15, and presents the request (9.5).
The core's receive entry point checks 1 <= n <= 10000 and refuses any
other length whole, never truncating.

A read of 764144 with `receive_pointer` below `receive_size` returns
that word and advances; reaching `receive_size` sets `receive_empty`. A
read past the end returns 0, clears bit 15 and sets `receive_size` to 0,
leaving the pointer and `receive_empty`. The bit count does not fall as words are read
(`bit_count`); the microcode reads it before the words (`uc-chaos`
23-28). CSR bit 15 is therefore set whenever `receive_size` is nonzero (step 4
of 9.3 can leave it set with the size 0), and the bit count derives from
the size alone.

A reset or receiver clear (9.3 steps 1 and 2) with a packet unread
leaves `receive_size` 0 and `receive_empty` clear, and the host then
offers nothing until a loopback or self-addressed packet arrives
(usim's behaviour, `receive`). The microcode reads bits 11-4 of the bit
count as its word count (`uc-chaos` 23-28), so a packet over 377 words
(255 decimal) leaves words unread and reaches that state; so does a
packet taken before Lisp's interface reset. `TODO.md` holds the
question of bounding host packets.

### 9.3 The CSR write

With v the written bits (`csr`): bits 3, 7, 11, 14 and 15 keep their
values and the others take v's. Then, in order:

1. if bit 13 is now set: both pointers and `receive_size` become 0, bits
   13 and 15 clear, bit 7 sets;
2. if v bit 3 is set: `receive_pointer` and `receive_size` become 0, bit
   15 clears;
3. if v bit 7 or 8 is set: `transmit_pointer` becomes 0, bit 6 clears,
   bit 7 sets;
4. if bit 4 is set: with `receive_empty` set, `receive_pointer` and
   `receive_size` become 0, bit 15 unchanged; then if `receive_size` is
   nonzero reading restarts: pointer 0, bit 15 set, the request
   presented;
5. if bit 5 is set, bit 7 sets;
6. the request is presented (9.5).

Bits 0-2, 8-10 and 12 read back as written, and bit 6 unless step 3
clears it; lost count and CRC error
are never set.

### 9.4 Transmitting

A write of 764142: if `transmit_pointer` is below 7776 (4094 decimal)
the word is stored there and the pointer advances; otherwise the word
is dropped. Either way CSR bit 7 clears. A read of 764152 transmits (`transmit`): with p the
pointer, word p becomes `host_address` and word p+1 the check word
(`lm_chaos_check_word` in `include/lm/chaos_check.h`, usim's checksum: c = ~fold16(sum of swap16(w_i) for
i = 0..p), the bytes of each word swapped before the sum, the result
stored as is), and the packet is
words 0 to p+1. If CSR bit 1 (loopback) is set, or else word 2 (the
header's destination, `chsncp` 495-510) equals `host_address`, the packet
is received at once (9.2), replacing whatever the receive buffer held.
Otherwise it goes to the host's network service. Then the pointer
becomes 0, bit 7 sets and the request is presented. Transmission takes
no time and never aborts.

**Without a network** the host drops every packet it is given: the guest
sees each transmission complete, receives nothing but its own loopback
and self-addressed packets, and gets no answer to a request such as the
time server's. Nothing reaches the host beyond the packet bytes.

### 9.5 Interrupt, power-on and bus reset

The interface holds a request while bits 15 and 4, or bits 7 and 5, are
set (`chaos_interrupt`). It presents vector 270 only while
interrupt-status bit 15 is clear, after each CSR write, reception and
transmission and after each write of 766040 or 766042 (section 4). The
microcode ends its handler by recomputing the two enables (`uc-chaos`
83-110).

At power-on the CSR is 0, so transmit done is clear (`power_on`; the
documents power it up 1); `receive_empty` is set and the pointers,
size and buffers are 0. A bus reset changes nothing (`bus_reset`
`chaosnet`); CSR bit 13 is the interface's own reset.

### 9.6 Security

The guest controls every index: the transmit pointer stops at 7776, the
receive pointer reads only below `receive_size`, and `receive_size` is
set only from a host packet of at most 10000 words or a transmitted one
of at most 10000. The state-image reader checks all three against their
buffers (section 2.1). The guest reaches the network only through the
host's service, which the host attaches or not (`microcode-engine.md`
8.3).

## 10. Host services

The devices of sections 7-9 need these from the host; none gives the
guest a path, URL or host file.

| Service | Device | Direction | Contract |
|---|---|---|---|
| Keyboard | I/O board | host to guest | 24-bit words, queued by the host and offered while CSR bit 5 is clear (7.2) |
| Boot signal | I/O board | host to guest | `lm_boot_signal` cold or warm (7.2) |
| Mouse | I/O board | host to guest | signed X and Y counts and three switches; under deterministic time from the log only (7.3) |
| Audio | I/O board | guest to host | a click per reference to 764110, with its virtual time (7.4) |
| Time | I/O board, TV | host to guest | monotonic time under interactive time (`microcode-engine.md` 9.2) |
| Display | TV | guest to host | the memory and mode bit 2, read by the host (8.3) |
| Network | Chaosnet | both | packets of 1 to 10000 words offered while `receive_empty` is set; transmitted packets to `net_send`, dropped without a peer (9.2, 9.4) |

Under deterministic time the logged keyboard words, mouse events (7.3)
and packets are the only inputs, with the packets of an attached
Chaosnet peer, which are a function of the guest's packets, the peer's
files and the start time. Each input delivered counts in
`events_delivered` ([`chaosnet-peer.md`](chaosnet-peer.md) 3.1).

### 10.1 Observations the host may make

Besides the services above, the host may read machine state between
slices to show it: the mouse cursor's position (7.3) and the values
below, which the page's Inside view shows. An observation is read-only.
It reads registers, internal memories and physical memory through one
core export, changes no state, takes no step and is not an input, so
a run with and without observations leaves the same machine. It never
starts a memory cycle, a map reload or a disk transfer: a word that is
not in physical memory is reported unavailable. Every value it reads
is untrusted guest data; the host checks data types before following a
pointer and bounds every walk. The addresses are microcode 323's and
System 100's and are used only while the control store's digest is the
microload record's (engine 3.6). Facts, citations and the experiment
are in `profiles/100/evidence/machine-observe.md`; numbers are octal.

* **When.** Macro-level values (function, macro PC, frame) are
  consistent only at a `BOUNDARY` stop (engine 7.1); a host that wants
  them follows the frame's slice with one short call of `lm_run` with
  `boundary` = `icount` + 1 and a small fixed budget, and samples only
  if it stops `BOUNDARY`. Counters may be read at any stop.
* **Function and PC.** `pc` is LC - 2, a virtual byte address. The
  frame's function is the PDL buffer word at `M-AP` (M 21); for a
  `DTP-FEF-POINTER` the PC shown is `(pc - 4 * FEF) / 2` halfwords and
  the name is FEF word 2, a symbol (print name through word 0, an
  `ART-STRING` checked as such) or a list. Other callables are shown by type.
* **Virtual to physical.** Through the level-1 and level-2 maps when
  the level-2 entry's bit 23 is set; otherwise through the page hash
  table (A 376 its address, A 306 its length, A 305 the hash mask),
  after checking those guest-held words against physical memory and
  with a host-fixed cap on probes, string lengths and conses. A
  physical address at or above the configured memory is unavailable;
  no address is routed to the bus or a device. The page hash table and the
  physical page data (A 377 to A 311) are read at their virtual
  addresses, which equal their physical ones. A page in neither is on
  disk: the view shows the function's type and address instead of its
  name.
* **Micro-PC.** At a `BOUNDARY` stop `upc` is always the `OPDTB`
  dispatch (166, 207 or 224) and the SPC stack holds the main loop's
  return only after the stop; a microcode heat map samples `upc` at `BUDGET` stops instead.
  Names come from a table generated from `ucadr.sym`, page material
  under the System 100 AGPL notice.
* **Paging and meters.** Per frame, the physical page data word's low
  16 bits are the word offset of its page hash table entry from A 376, whose swap status, modified
  bit and map status give resident, wired and dirty. The A-memory
  counter block (A 146 to 214, `A-MEMORY-COUNTER-BLOCK-NAMES`, the
  list Peek's `%` mode shows) holds raw 32-bit counts: disk page reads
  and writes (153, 154), disk operations (176, 177), map reloads (146,
  147), cons and scavenger work (166, 167).
* **Garbage collector.** A 64 (`A-INHIBIT-SCAVENGING-FLAG`) non-NIL
  means the scavenger is off, as in the shipped checkpoint, where the
  GC does not run until the user's `(si:gc-on)`; A 73
  (`A-GC-FLIP-READY`) NIL means oldspace exists, so its fall from T to
  NIL marks a flip. A 71 and A 72 count regions and pages given out.
  The region tables (origin A 372, length 373, bits 374 with the space
  type in bits 12-9, free pointer 375, GC pointer 401) give each
  region's fill, its space type (new, old, copy, static, fixed) and the
  scavenger's progress. No counter of transporter work exists.

Provisional, each with the experiment that settles it in the evidence
file: the print-name decode on this image, that the page hash table
lists every page in core, the package prefix's leader slot, the name of a `DTP-U-ENTRY`
function, `BUDGET`-stop samples as an unbiased microcode profile, and
the physical page data's index field, and the flip-time behaviour of
the garbage collector's words, including the flip count at virtual 411. Until settled the view omits the
prefix, shows a U-entry by type and index, and labels the heat map a
sample.

## 11. Unverified points

Every `devices.dl` entry with a `status` names the experiment that
settles it (`confirm`) and the default the models follow until then.
The entries that depart from the documents or stop, all defaulting to
usim's behaviour unless marked:

| Entry | Documents | Default |
|---|---|---|
| `interrupt_clear` | read of 766042 undefined | 0 and Unibus NXM (safety: usim returns host residue) |
| `undecoded_low`, `undecoded_high` | duplicates of other locations | 0 and Unibus NXM (safety, as above) |
| `debugger_link` | debugger link registers | stop (safety) |
| `unibus_map_registers` | map registers | stop (safety) |
| `power_on` (bus interface) | bits 10-13 and error status undefined | 0 |
| `address_clp` | memory-address bits 31-22 type and garbage, CLP bits 31-24 ignored | all 32 bits kept |
| `units` | 1-unit controller ignores the unit | eight units, 1-7 off-line |
| `status_word` | block counter, busy, on-cylinder, transfer aborted | those bits 0 |
| `command_write` | a command write resets error flags; reset is code 16 | flags kept; reset only at exactly 16 |
| `start_offline` | completes with an error | ignored |
| `unsupported_commands` | read-all, write-all defined | stop |
| `transfer_ccw_list` | only CLP bits 15-0 count | 16-bit offset added to the whole CLP |
| `transfer_end_of_disk` | header ECC error | seek error |
| `done_interrupt` | level-triggered, bit 3 live | Xbus request the level of command bit 11 (section 4); status bit 3 set at completion, sticky |
| `attention_interrupt` | level while idle | never |
| `timing` | disk time | synchronous |
| `storage` | (usim cannot fail) | stop `FAULT` (safety) |
| `unibus_acceptance` | arbitration bits 0, 11, 12-13 | ignored, vector overwritten |
| `bus_reset` `bus_interface` | reset bits unspecified | error status cleared only |
| `bus_reset` `disk_controller` | XBUS.INIT resets all devices | no effect |
| `keyboard_high` | bits 8-15 random | 0 |
| `mouse_x` | raw encoder bits | 0 |
| `csr` (I/O board) | clock ready set by the timer; bits 8-15 random | bit 6 never set; bits 15-7 read 0 |
| `interval_timer` | clears clock ready; interrupts only with CSR bit 3 | 274 at expiry whatever bit 3 holds |
| `gpio` | input and output lines | read 0, write stops |
| `power_on` (I/O board) | ready bits random | 0 |
| `keyboard_input` | later key replaces an unread one | host queue, offered while CSR bit 5 is clear |
| `boot_word` | (usim queues it behind unread keys) | taken at once (safety: a hung guest cannot refuse the reset) |
| `mouse_input` | CSR bit 4 set for a change; remote mouse (CSR bit 0) | bit 4 set at every event; the counters take events whatever bit 0 holds |
| `iob_interrupts` | ready bits request while set | edge at the event, not held |
| `mode` (TV) | bits 5-7 read-only sync status | every bit as written |
| `vertical_interrupt` | the flag set at every frame; interrupt only with bit 3 (`cadrtv/nxbctl`) | the flag at every tick; request while bits 3 and 4 are both set (`xbus_line`) |
| `sync_address`, `vertical_spacing`, `undecoded` (TV) | write-only | read 0 and Xbus NXM (safety: usim returns host residue) |
| `csr` (Chaosnet) | bits 3, 8, 13 write-only; lost count; CRC error; bit 6 read-only | bits 8-10, 12 and 6 stored; lost count and CRC error never set |
| `host_address_transmit` | storing clears transmit aborted | bit 6 unchanged; words past 7776 dropped |
| `receive_buffer` | receive done cleared only by CSR bits 3, 13 | cleared by a read past the end |
| `bit_count` | bits remaining | fixed 16n - 1, 7777 when empty |
| `power_on` (Chaosnet) | transmit done powers up 1 | 0 |
| `receive` | hardware filters by destination, counts lost packets | the host filters; taken only when empty |
| `transmit` | waits for the cable, may abort | at once, never aborts; loopback and self-addressed overwrite the receive buffer |
| `lm_chaos_check_word` | CRC word | usim checksum |
| `bus_reset` `iob`, `chaosnet` | Unibus INIT and XBUS.INIT reset devices | no effect |
| `bus_reset` `tv` | XBUS.INIT clears the vertical flag (`cadrtv/nxbctl`) | the same |

The oracle-only entries, whose only source is usim, are listed in
`docs/compatibility.md`.
