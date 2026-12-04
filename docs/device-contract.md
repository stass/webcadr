# Device contract

This contract gives the guest-visible behaviour of the devices the
microinstruction emulator models (`docs/microcode-engine.md` section 8):
for each register, what a read returns, what a write does, its power-on
and bus-reset values, the interrupts it raises and the fields it
contributes to the state image's device record (DEVS). It is the prose
over `profiles/100/devices.json`, which holds every fact with its
citations, its status and, for a disputed fact, its default and the
basis of that default (`microcode-engine.md` 4.2). It is written for the
implementer of the device models, who works from it and the profile
tables alone.

Numbers are octal unless marked decimal; bit positions are decimal, bit 0
the least significant. Xbus addresses are physical word addresses;
Unibus addresses are Unibus byte addresses. A name in parentheses, such
as (`transfer_nxm`), is the `devices.json` entry that holds the fact.

Where the documents and the reference simulator disagree, the model does
what usim does, and the entry records the documents' version as its
discrepancy and the experiment that settles it (section 9). The
exceptions are stops where usim's behaviour would give the guest a host
capability or hide a host failure; each names its safety reason.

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

The addresses agree with `io.json`'s placement of the microcode's and
Lisp's device addresses and lie inside `cadr.json`'s address ranges; the
profile test `tests/tools/test_profile_devices.rb` checks both. An
address no device claims answers as usim's bus does (`cadr.json`
`bus_access`): an Xbus I/O read gives 0, a write is dropped and the bus
interface's Xbus NXM bit is set; an unclaimed Unibus address does the
same with Unibus NXM. The second disk controller's addresses
(17377770-17377773), which Lisp's units 10-17 path uses, are such
addresses. An address of a device usim models and the engine does not
(the tape controller, the debugger link, the Unibus map) stops
`UNIMPLEMENTED` naming it. The diagnostic interface (766000-766036) is
`cadr.json`'s `spy_registers`: a write of the mode register, a read of
either flag register and a write of 1 to clock control act as usim's,
and every other access stops (`microcode-engine.md` 3.3).

## 2. The device record

The DEVS section of the state image (`microcode-engine.md` 6.2) holds
every device register, in one versioned record (`devices.json` `devs`).
Its payload is little-endian:

* a u32 record version, 1;
* one block per device, in the order `devs.blocks` lists them: a 4-byte
  ASCII tag, a u32 byte length, then the device's fields in the order of
  its `devs_fields`. A field is one u32, or a run of u32 where the field
  gives a count. The byte length is 4 times the number of u32.

A reader rejects a version other than 1; a block missing, extra or out
of order; a tag or byte length other than the table's; a field with a
bit set outside its mask; a field that breaks its rule; and any byte
after the last block. Each field's mask and rule are in its
`devs_fields` entry; the masks and cross-field rules refuse every state
the model cannot reach, so a record read and written again stays
byte-identical.

| Block | Device | Fields (u32 each) |
|---|---|---|
| `BUSI` | bus interface | `interrupt_status` (mask 177775), `error_status` (mask 11) |
| `DSKC` | disk controller | `command`, `clp`, `disk_address` (32 bits; 0 in the reset condition), `flags` (mask 277), `memory_address` (32 bits) |

The disk controller's `flags` are: bit 0 reset condition, 1 interrupt
request, 2 read-compare difference, 3 CCW cycle, 4 nonexistent memory,
5-7 unit 0's seek error, fault and attention. CCW cycle implies
nonexistent memory; the reset condition implies bits 1-4 clear. Bit 6
is never set (no unit is read-only and host storage failures stop the
run), and error-status bit 5 never (every Unibus-map access stops).

What the record does not hold is derived. Interrupt-status bit 1 always
reads 1. The disk's interrupt enables are bits 11 and 10 of the stored
command. The controller is never active between steps, so its not-active
bit always reads 1. Units 1-7 never change. Unit 0's head position
is not observable apart from the disk-address register, which a transfer
sets. The interrupt-control register and the mode register are processor
state (the CPU section), not device state. The IOB, TV and Chaosnet
blocks follow the two above (sections 7-9).

## 3. The bus interface

The bit layouts are `cadr.json`'s (`bus_interface_registers`,
`unibus_map`); this section gives the behaviour.

| Address | Register | Read | Write | DEVS |
|---|---|---|---|---|
| 766040 | interrupt status | the stored register, bit 1 set | bits 0 and 10-13 (mask 36001) take the written bits | `interrupt_status` |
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
(Xbus) and 15 (Unibus) (`processor_request`; `cadr.json`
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

**Xbus** (`xbus_line`). Bit 14 is a latch: an Xbus device raising its
interrupt sets it (the disk at a completion, the TV by its contract).
Only a write of 0 to the disk's command register, or a command write
accepted outside the reset condition with bits 11 and 10 clear, clears
it (6.4); a write of 16 does not, nor does a device clearing its own
flag.

## 5. Bus reset

Every write of interrupt control with bit 28 set resets the busses
(`trigger`; `cadr.json` `interrupt_control` `bus_reset`). The PROM does
it before its first Unibus access and the microcode at the start of
each boot. A bus reset does not reach the mode register, main memory or
the processor. Its effect per device:

| Device | Effect |
|---|---|
| Bus interface | error status cleared; interrupt status unchanged (`bus_reset` `bus_interface`) |
| Disk controller | none (`bus_reset` `disk_controller`) |
| IOB, TV, Chaosnet | their contracts (sections 7-9) |

## 6. The disk controller

### 6.1 Units

The controller has units 0-7, selected by disk-address bits 30-28
(`units`). Unit 0 is the attached disk and is on-line; units 1-7 are
off-line and never change. Unit 0's geometry (cylinders, heads, blocks
per track) is its drive type's, which the attach takes from the label
(`disk.json`; the release disk is a T-300: 815 cylinders, 19 heads, 17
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

In the reset condition (6.4) every register reads 0. The CLP and the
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
| 0 | not active | always 1 |

Every other bit reads 0: no rotation, seek time, parity, ECC, overrun,
timeout or selection error is modelled, and transfer aborted (bit 13) is
never set.

### 6.4 Command writes and the reset condition

A write of register 0 (`command_write`):

* 0 stores command 0, leaves the reset condition and clears
  interrupt-status bit 14;
* exactly 16 resets the controller (`reset_condition`): command, CLP and
  disk address become 0, flags 1-4 clear, and the reset condition is
  entered, in which every register reads 0 and every write other than 0
  or 16 to register 0 is dropped, START included. Unit 0's flags and
  memory address and interrupt-status bit 14 are unchanged;
* any other value is dropped in the reset condition; otherwise it
  becomes the command, and if its bits 11 and 10 are both clear,
  interrupt-status bit 14 is cleared.

A command write changes no error flag and not status bit 3. Of the
command, bits 3-0 (code), 8 (fault clear), 9 (recalibrate), 10
(attention interrupt enable) and 11 (done interrupt enable) have an
effect; 16 with other bits set is an ordinary command whose START stops
(6.5).

### 6.5 START

A START runs the command code (command bits 3-0) on the selected unit
to completion before the write's step ends (`start`, `timing`). If the
selected unit is off-line nothing happens at all: no register, flag or
interrupt changes and no completion follows (`start_offline`).

| Code | Command | Effect on unit 0 |
|---|---|---|
| 0, 10, 11 | read, read-compare, write | the transfer of 6.6 |
| 4 | seek | moves to the disk address's position; seek error if outside the geometry; attention set |
| 5 | at ease, and with bit 9 recalibrate, and with bit 8 fault clear, in that order | at ease clears attention; recalibrate moves to block 0 and clears fault and seek error and sets attention; fault clear clears fault |
| 6 | offset clear | none |
| any other | | stop `UNIMPLEMENTED` naming the command word (`unsupported_commands`) |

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
(decimal powers), the last block the transfer reached, so bit 31 and any
other bits of a outside the four fields are 0. The memory address is the
last word of the last page moved (its address + 377), or the failing CCW
address, or the failing page's first address.

A block is 400 words, 1024 bytes (decimal), each word low-order byte
first (`block_format`), the band format's order.

**Storage** (`storage`). A read takes the block as last written, or the
base image's block when none was. A write stores the block in the write
overlay and advances the disk's write generation. A base read that
fails, a full overlay, or a block a partial state image (a fixture that
records only some blocks, `microcode-engine.md` 6.2) does not hold stops
the run `FAULT` naming the block, before that block moves; what moved
before it stays moved. The controller never reports a host failure in
its status.

### 6.7 Completion and interrupts

Every command that runs completes inside its START write
(`done_interrupt`). At completion, if command bit 11 is set, the
controller sets its interrupt request (status bit 3, `flags` bit 1) and
sets interrupt-status bit 14. Status bit 3 then stays set until a
controller reset; bit 14 stays set until a command write with bits 11
and 10 clear (section 4). Setting bit 11 while the controller is idle
raises nothing. The controller never raises an attention interrupt
(`attention_interrupt`).

### 6.8 Timing

A command takes no time (`timing`): the not-active bit never reads 0 and
no seek, rotation or recalibrate delay exists. Under deterministic time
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

## 7. The IOB

The keyboard, mouse, beeper and clock registers at 764000-764176, their
interrupts and vectors, their bus reset and their DEVS block. Plan
package S2.2b writes this section.

## 8. The TV

The TV memory at 17000000-17077777, the control registers at
17377760-17377767, the TV's Xbus interrupt and its DEVS block. Plan
package S2.2b writes this section.

## 9. The Chaosnet interface

The interface registers at 764140-764156, its held interrupt request
(section 4) and its DEVS block. Plan package S2.2b writes this section.

## 10. Unverified points

Every `devices.json` entry with a `status` names the experiment that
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
| `done_interrupt` | level-triggered, bit 3 live | edge at completion, bit 3 sticky |
| `attention_interrupt` | level while idle | never |
| `timing` | disk time | synchronous |
| `storage` | (usim cannot fail) | stop `FAULT` (safety) |
| `unibus_acceptance` | arbitration bits 0, 11, 12-13 | ignored, vector overwritten |
| `xbus_line` | bit 14 is the live line | latch |
| `bus_reset` `bus_interface` | reset bits unspecified | error status cleared only |
| `bus_reset` `disk_controller` | XBUS.INIT resets all devices | no effect |

The oracle-only entries, whose only source is usim, are listed in
`docs/compatibility.md`.
