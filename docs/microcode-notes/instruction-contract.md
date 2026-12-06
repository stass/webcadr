# Instruction contract: operand fetch, destination delivery, data operations and branches

Specifies no code: microcode 323 implements what it describes. The design.md references are to design.md at 52fa4de.

This contract fixes, for every macroinstruction that carries a source
address or a destination, what the operand fetch reads and changes, what
delivery to each destination changes, and the order of the phases
(design.md section 6); for the data movement, list and predicate
operations, what they do between fetch and delivery (section 12); for
fixnum arithmetic, comparison and logic, what they compute and where
they stop (section 13); for calls and returns, how a call block is
opened, a FEF entered and a value returned (section 14); for special
binding, what binding and unbinding read and write (section 15); for
the first group of misc primitives (list, type, length, array and
instance accessors), what they read, write and trap on (section 16),
and the same for the second group (shifts, remainder and raw byte rows;
array stores, multi-dimensional and indirect arrays; section 18); and
for the branches, which carry neither, what they test and where they
go (section 11). It is written for the
implementer of the T0 interpreter, who works from it and the profile
tables alone; every statement cites the System 100 microcode or compiler
it comes from.

Citations name files of the System 100 release by path and line:
`uc-macrocode` is `sys/ucadr/uc-macrocode.lisp`, `uc-parameters`
`sys/ucadr/uc-parameters.lisp`, `uc-call-return`
`sys/ucadr/uc-call-return.lisp`, `disass` `sys/sys2/disass.lisp`,
`defmic` `sys/cold/defmic.lisp`. Microcode labels are given with them
so the reader can find the routine; the labels are the microcode's own names. Numbers are octal unless marked
decimal. State fields are those of `docs/state-contract.md` section 2.1
(`fef`, `pc`, `ap`, `ipmark`, `sp`, `t`); word fields are those of
`profiles/100/strata/word.dl`.

The contract covers the address modes of `strata/isa.dl` `isa_address_mode`
(one-word and extended), the store side of the same addresses, the four
destination codes, and what `t` means to the conditional branches.
Section 11 gives the branches themselves (S2.6), section 12 the data
movement, list and predicate operations (S2.4), section 13 the fixnum
arithmetic, comparison and logic (S2.5), section 14 the calls and
returns of FEF callees (S2.7), section 15 special binding (S2.8) and
section 16 the first group of misc primitives (S3.10).
Where a destination hands over to the call and return package, the
earlier sections stop at that interface and say "S2.7"; section 14
continues from it.

## 1. Words and the typed pointer

A word is 32 bits: the CDR code in bits 30-31, the data type in bits
25-29, the pointer in bits 0-24 (uc-parameters 92-103). The **typed
pointer** of a word is its bits 0-29, with the CDR code bits zero
(`Q-TYPED-POINTER`). CDR codes: `CDR-NEXT` 3, `CDR-NIL` 2 (`word.dl`).

An address formed from a word adds to the whole word on the CADR; only
the address bits reach memory. The runtime forms every address as
`pointer(word) + displacement` and passes it to the access funnel
(`include/lm/mem.h`), which routes and bounds-checks it. No mode below
checks the displacement against the size of the object it indexes; the
CADR makes no such check either, and the funnel keeps a wild address
inside guest memory or stops with its own status. The sum is taken in
the 25-bit pointer field; a sum that does not fit in 25 bits has no
defined meaning (the CADR's map ignores the carry; `GET-MAP-BITS`, uc-page-fault 206-222, and the map-miss fills, 379 and 397-413), and the runtime stops with a report on it. No
compiled code forms one.

**The regular PDL bounds every PDL address.** A LOCAL, ARG or PDL-POP
read, a LOCAL or ARG store, and a pop must address a word at or below
`sp` and at or above the origin of the current stack group's regular PDL
(`sg.json` `regular_pdl_structure`). A word above `sp` is not machine
state (`docs/state-contract.md` exclusion X8): the CADR reads or writes
whatever its PDL buffer holds there, which the runtime cannot reproduce,
and a raw write there would bypass the GC write test. A word below the
origin is not on the PDL at all. The compiler allocates every local and
argument slot at entry and balances its pops, so no compiled code
crosses either bound; the runtime stops with a report when an address
would. Pushes are bounded by open decision D6 of the state contract.

Two kinds of read appear below:

* **Typed read** (`TRANSPORT`): `lm_mem_read_typed(va,
  LM_KIND_TRANSPORT, ...)`. The microcode's `DISPATCH TRANSPORT
  READ-MEMORY-DATA` (`QADR4`, uc-macrocode 216-218). The outcome of each
  data type is, from the sources listed after these bullets: it
  returns the word, follows external-value-cell, one-Q, header and body
  forwards, traps `TRANS-TRAP` on `DTP-TRAP` and `DTP-FREE` (and on
  `DTP-NULL` outside old space), halts on `DTP-GC-FORWARD`, and stops
  `UNIMPLEMENTED` on `DTP-SELF-REF-POINTER` and on a pointer into old
  space (the funnel's `LM_MEM_UNIMPLEMENTED` and
  `LM_MEM_NEEDS_TRANSPORT`).
* **Raw read**: `lm_mem_read(va, ...)`. The word is used as stored: the
  microcode reads the PDL buffer or memory without a transport dispatch.

The outcomes of a typed access are read from the transporter's own
tables and code: the data-type dispatches `D-TRANSPORT` and
`D-TRANSPORT-NO-EVCP` (uc-parameters 1869 and 1936) and
`D-GC-WRITE-TEST` (2073); the `ASSIGN`s that give each access kind its
I-ARG (uc-parameters 320-353; `GC-WRITE-TEST`, 369) and the legend of
the I-ARG bits (355-360); and the handlers the dispatch entries name
(`sys/ucadr/uc-transporter.lisp` 23-268, `EXTRA-PDL-TRAP` at 447, and
`STACK-CLOSURE-TRAP`, `sys/ucadr/uc-stack-closure.lisp` 22). They are
derived by reading, not observed; the lockstep differential against
the reference microcode (design 13.1) is the experiment that confirms
them.

## 2. Inputs

The interpreter has the decoded instruction (`include/lm/decode.h`
`lm_op_t`) and the machine state. The fields this contract uses:

| Field | Use |
|---|---|
| `form` | `LM_FORM_MAIN` (CALL to CAAR) and `LM_FORM_MISC` and `LM_FORM_AREFI` carry a destination; MAIN, ND1, ND2 and ND3 carry an address. CALL and CALL0 do not deliver at the instruction: they record the destination in the call block for the return (S2.7) |
| `raw` | The first halfword. The address the microcode uses is always taken from it (section 4.9) |
| `len` | 2 for an extended-address instruction (section 4.9) |
| `reg` | The register field, bits 6-8 of `raw` (`M-INST-REGISTER`, uc-parameters 526). When `len` is 2 the decoder fills `reg`, `offset` and `index` from the second halfword; the interpreter takes them from `raw` instead (section 4.9) |
| `offset` | Bits 0-5 of `raw` (`M-INST-DELTA`, uc-parameters 527) for a one-word address |
| `index` | For registers 0-3, the whole displacement, bits 0-8 of `raw` (`M-INST-ADR`, uc-parameters 524), 0 to 377 |
| `mode` | `lm_amode_t`; for a one-word address it selects section 4.1-4.8 |
| `dest` | Bits 14-15 of `raw` (`M-INST-DEST`, uc-parameters 519) |

`pc` has already been advanced past the first halfword when the operand
is fetched: the CADR's `LOCATION-COUNTER` holds the next instruction's
address at dispatch (uc-macrocode 86-88).

## 3. Phase order

Every instruction with an address and a destination runs three phases in
this order, and the order is observable (design.md section 6):

1. **Fetch.** Compute the address from the register field, read the
   operand, pop if the mode pops, and set `t` to the operand (section 4).
   A trap or stop here leaves the state as section 4 says for the mode.
2. **Operate.** The operation transforms `t` (MOVE leaves it; CAR
   replaces it with its car, and so on). Not part of this contract.
3. **Deliver.** Dispatch on the destination code with the result in `t`
   (section 6).

The CADR builds the same order out of micro-subroutine returns: the
opcode's routine calls the address dispatch (`QADCM1`, `QADCM4` or
`QADCM5`), which returns into the operation, which returns into the
destination dispatch `QMDTBD` (uc-macrocode 370-406 for CAR to MOVE).
A pop in the fetch therefore happens before a push in the delivery:
`MOVE D-PDL PDL-POP` leaves `sp` unchanged (example E7).

### 3.1 Traps and their continuations

A trap inside an instruction switches to the error handler's stack
group, and a restart resumes the instruction where it trapped (design
5.4, 8.3). On the CADR what survives the switch is the PDL, memory, the
micro-stack (saved as a block of tokens, design 5.4) and the registers
a stack group saves (`sg.json` `saved_state`): the M-memory words 4-20,
`M-ZR`, `M-A`, `M-B`, `M-C`, `M-D`, `M-E`, `M-T`, `M-R`, `M-Q`, `M-I`,
`M-J`, `M-S` and `M-K`, in `SG-AC-*` (`accumulators`; `M-T` is `t`);
`M-1`, `M-2` and `VMA` in `SG-AC-1`, `SG-AC-2`, `SG-VMA-M1-M2-TAGS` and
`SG-SAVED-VMA` (`vma_m1_m2`); and the registers that are `lm_state_t`
fields (`M-AP` as `ap`, `M-FLAGS`). MD is not saved, but the resume
reloads it by a raw read at the saved `VMA` (`RESTORE VMA AND MD`,
uc-stack-groups 346-347), so a continuation that needs MD keeps `VMA`
and gets MD as the word memory holds there at the restart (15.8's old
word `w` is such a value). `M-3`, `M-4` and the other M registers do not
survive. The transport trap pushes the trapping word (4.1) because the
location may change before the restart rereads it (uc-transporter
143-145).

In the runtime's design the same rule holds by construction: **every
operation that can raise a guest trap takes the instruction's
continuation as a required, typed argument**: the trap entry, the
typed read (inside which 4.1's `TRANS-TRAP` is raised), and every
helper that calls either (the bind operations, `lm_ucall`'s special-PDL
check), so a trap site that names no continuation does not compile. No
value the rest of the instruction needs is kept in a host local across
the trap. The continuation is data:

1. **The entry**: the error-table entry the trap names (its microcode
   address and the restart it gives, if any; `strata/ucode.dl`
   `error_table`). An entry with no restart has no resume point; the
   other two parts are still given for the error handler's message.
2. **The resume point**: the row and the step that runs after a
   restart, as each section's continuation table names it. It is held
   only as design 5.4 tokens, the form the stack-group contract saves
   (its section 3: the frame's micro-stack block and
   `SG-TRAP-MICRO-PC`): the trap writes its error-table key to
   `SG-TRAP-MICRO-PC` (A 54) and the tokens the CADR holds under the
   trap (the callers' return addresses: 17.10, `strata/ucode.dl`
   `continuation_tokens`) as the trapping frame's block, and a proceed
   adds the restart address or the key's successor on top of that
   block (`SG-PROCEED-MICRO-PC`, `sys/eh/ehf.lisp` 1480-1505; without
   it, the resume returns to the innermost caller token). The row and
   step are the runtime's fixed binding of those tokens, never saved
   beside them: each restart address and trap key names one row and
   step, and a key several rows share (a trap inside a routine they all
   call) is told apart by the caller tokens below it. Which caller
   tokens a saved stack group shows for a site no section lists (the
   routine's and the transporter's return addresses, for example in
   `QCAR4`) is provisional: experiment, export a stack group at a
   `TRANS-TRAP` in CAR and read the block. Default: the runtime writes
   the key and the tokens its section lists; a block it reads that
   holds an unlisted token, or a shared key without the caller tokens
   that tell its rows apart, stops with a report (stack-group contract
   7.4's last row).
3. **The kept registers**: each value the remaining steps read that is
   not in `lm_state_t`, memory or the guest PDL, under the name of the
   CADR register that holds it at the trap, drawn from the closed set
   above (M-memory words 4-20, `M-1`, `M-2`, `VMA`, and MD through
   `VMA`'s reload). The trap
   package saves them into the stack group's words for those registers
   as the CADR does, and a restart reloads them from there, so a value
   the error handler changed (a replacement written into `SG-AC-T`, a
   corrected `SG-AC-1`) is the one the resumed step uses. A trap site
   whose remaining steps need a value outside that set is a contract
   error: the CADR could not resume it either.

Each section states what its trap sites pass as this argument: 4.1
step 3 (the operand fetch's `TRANS-TRAP`), 12.2, 13.5, 14.7 and 14.8
(`CALL-TRAP`, `FUNCTION-ENTRY`, `EXIT-TRAP`), 15.8, 16.12, 17.10,
18.A9, 18.B6, 19.10 and 20.8.

### 3.2 The work budget

The CADR finishes every instruction however long its routine runs, and
takes a sequence break inside one only where the routine tests for one
(12.15 U8; the bignum loops of numbers contract 5.3 and 5.4 test for
none). The runtime retires an instruction as one count of the slice's
instruction budget (design 9.2) and checks for events only between
instructions, so it bounds the counted work of every unit of work it
runs by construction: every loop inside a unit whose trip count comes
from guest data charges at least one work unit on each iteration, and
every other loop runs a number of times fixed before it starts
(below). What the count leaves out, the translation fills and pager
operations inside an access, has a bound of its own.

**Units of work.** The count belongs to a unit of work: a span of work
that the run loop or the host starts and that ends before the next one
starts. The units are:

1. **An instruction**, from its start (T0's run loop, T1's code) until
   the next instruction or the boundary's work starts. Everything it
   does in that span is in the unit: a guest call whose callee runs
   without an instruction boundary (an inline U-entry callee, 17.7 and
   callee contract 3 step 9; a `D-MICRO` resume, 17.8), an
   activation's redispatches and searches (callee contract 1.1), nested
   walks, and a stack-group switch with what it runs before the next
   instruction starts: a trap that enters a resumable group, or a
   resume of a trapped instruction's continuation, runs that
   continuation inside the instruction making the switch (stack-group
   contract 7.1, 7.4), so a chain of switches that never reaches an
   instruction start shares one budget.
2. **Each step of a boundary's work** (stack-group contract 10; device
   contract 4): the sequence break `lm_sb_take`, with its binding swap,
   its entry to the scheduler and the pending tokens that entry runs
   (a state-2 scheduler can resume a trapped instruction's
   continuation, a list walk included); the tick (`lm_devices_tick`);
   each event delivery (`lm_kbd_deliver` and the Chaosnet receive,
   device contract 3.2 and 13.6); and the Chaosnet interrupt service
   (`lm_chaos_service`, device contract 13.4). Each step is its own
   unit, so a resumed continuation that spends most of the budget does
   not leave the delivery after it a remnant.
3. **Each host call that runs guest work through the funnel outside
   the run loop**: `lm_boot` (its page-ins and writes, boot contract)
   and each call of the host interface that reads or writes guest
   memory through the funnel.

Host inspection is not a unit: a tool's or debugger's reads and the
reads that build a stop's report use `lm_mem_peek`, which serves a
resident page only, answers absent for any other, never enters the
pager or a device handler and counts nothing. Inspecting a stopped
machine therefore neither changes its state nor fails on the count
the stopped unit left.

**Opening and closing a unit.** `lm_mem_work_begin()` opens a unit,
setting the work count and the service count below to 0, and
`lm_mem_work_end()` closes it. The run loop's one dispatcher pairs
them around each instruction and each boundary step, T1's code opens
each instruction it runs as the dispatcher does, and the host
interface's one wrapper pairs them around each call; nothing else sets
either count. An access, `lm_mem_charge` or service made while
no unit is open is refused (`LM_MEM_NO_UNIT`) and stops `FAULT`, so an
entry that forgot to open a unit fails at its first access instead of
inheriting another unit's count. No unit therefore inherits a count:
a stop at the limit always names the unit that spent it.

**What the count is not.** A row's own counters that are part of its
result (a position, a length) are a different thing: they are kept
across a trap as the row's continuation says, and the work count is
not reset there. Neither count is machine state: state images, stack
groups and lockstep records are taken between units, where the counts
are about to be reset, so none holds them.

**The count.** The funnel keeps one count of **work units**, the
**work count**. Each word the funnel reads or writes at a virtual
address adds one, once, when the access to it succeeds: the raw read
and write (`lm_mem_read`, `lm_mem_write`), the tested write
(`lm_mem_write_tested`) and the typed read and write built on them,
each word they touch counted (a typed read that follows k forwarding
words counts k + 1; a typed write counts the destination words it
reads and the word it stores), the PDL's pushes and pops and the
allocator's reads and writes included. `lm_mem_write_test` touches no
word and adds nothing. A word at a device window counts as any other,
so a loop over device registers or TV memory is bounded as a list walk
is. Each run of the CAR step, the CDR step or the CAR-and-CDR step
(12.3-12.5) also adds one work unit, before its type dispatch and
whatever it then reads, through `lm_mem_charge(1)`, the funnel's
entry that adds to the count with the same check and status as an
access.

**Why a list step counts.** A step on a symbol or a number can return
without a read: in car-of-symbol mode 2 a symbol's car is `NIL`, and in
cdr-of-symbol mode 2 its cdr is the symbol itself (12.3, 12.4). MEMQ or
any walk down such a symbol therefore reads nothing and would otherwise
run forever, as it does on the CADR. Charging the step itself bounds
every walk built on the steps, whatever they meet.

**Not counted.** Code fetches (`lm_mem_fetch_code`: an instruction's
word and a long branch's second halfword, 11.3); physical accesses
(`lm_mem_read_phys`, `lm_mem_write_phys`: the disk transfer's page
moves and the physical-address rows' single words; the disk transfer
of `%DISK-OP` instead charges one work unit per page through
`lm_mem_charge` before it moves the page, device contract 2.4, so a
transfer repeated inside one unit is bounded too);
and whatever the funnel does inside one access before it succeeds: the
fill of a missed `xlate` entry, the pager's operation on a page fault
or a write fault and the funnel's retries after it (pager contract 3).
Whether those happen depends on which `xlate` entries earlier table
writes and pager operations dropped and on which pages are resident,
and so on the configured store size, which is host configuration;
counting them would make the count differ between hosts. The count is
therefore a function of the unit's inputs (an instruction's operands),
guest memory and the accesses its operations make. Those services have
a count of their own (below).

**Services.** A **service** is host work an access or a row starts
that the work count leaves out, of two kinds:

* a **fill**: the funnel's lookup of a page whose `xlate` entry is a
  miss in the guest's tables (include/lm/mem.h, "Resident pages"), one
  search of the page hash table, at most `limit` / 2 probes
  (`lm_pht_search`), whether it fills the entry for an access or reads
  the map bit of the page a typed access's word points to;
* a **pager operation** (pager contract 18), whichever caller starts
  it: a fault, the allocator's page touch, a misc row of pager
  contract 12, the devices' `lm_pager_fault_needs_disk`. Its own work
  (its table searches and deletions, its frame scan, its ager passes,
  its disk transfer and the page copies inside it) is bounded by the
  pager contract.

Every loop over the page hash table inside a unit runs inside a
service (`lm_mem_peek` searches it too, outside every unit, at most
once a call), and the guest controls that table: it writes the entries, and so the probe
chains, and each write to an entry drops the `xlate` entry built from
it (design 4.3). A unit of L accesses could otherwise make about 2^24
fills, rewriting a resident page's table entry and reading the page in
turn, each fill walking a long chain; or about 2^25 pager operations,
each moving pages. The funnel therefore keeps a second per-unit count,
the **service count**. It is charged at the two places services begin,
and nowhere else: the funnel's one table lookup, which every fill
goes through, and the pager's one shared start step (pager contract
3) each take one from it through `lm_mem_charge_service()` before
they read or change anything, so no caller of either has to remember
it; `lm_mem_peek`'s search is a separate one that charges nothing.
One access runs at most two pager operations (the swap-in or
swap-status change, then the read/write-first update; a third miss on
one access is `FAULT`, pager contract 3).

A service that would make the count exceed S is not started: the entry
returns `LM_MEM_SERVICE_LIMIT` with no effect, the access neither
completing nor faulting, and the unit stops as at the work limit
(below), the report naming the service limit. S is a resource limit of
the host, as the store size is, not guest semantics: how many services
a unit needs depends on the configured store and on which pages are
resident, so a unit can reach S on one host and not on another, and
the stop is reported as a resource limit (`UNIMPLEMENTED`, the reason
naming the limit and the configured store size). S = 2^17 = 2^16 +
2^16: one fill of every page of the paged space (2^16 pages) and as
many services again, enough to replace every frame of the largest
store (`LM_STORE_MAX_FRAMES`, 2^14) four times. The value is provisional, with L's
experiment below, which also records each unit's largest service
count, fills and pager operations apart, with the store sizes it runs,
from a cold `xlate` (after a load, when every entry is a miss) and a
warm one, and the largest allocation (each new page's touch is a
service); default if the experiment cannot be run: 2^17. If it finds a
legitimate unit above S, S is raised to twice the largest count
measured. The experiment also times S of the costliest service (a
pager operation that scans every frame of the largest store and moves
a page); if that passes about two seconds in the Wasm build, S is
lowered to what fits there, provided no legitimate unit measured is
above it, and otherwise the case is a limit of the runtime listed in
`docs/compatibility.md`, as for L. A host may configure a larger S, as it configures the store
(`lm_mem_set_service_limit`).

**The same count in T0 and T1.** T1 calls T0's operations (design 9.2),
so it makes exactly the funnel accesses, `lm_mem_charge` calls and
services T0 makes for each instruction, none removed or merged (an
inlined hit path reads the same `xlate`, so it misses where T0's
access misses and leaves the fill to the funnel).
Compiled code opens a unit at the start of each instruction it runs,
as the run loop does. A funnel hit path it inlines
(design 4.5) for an access of `n` words adds `n` to the count, and
leaves to the funnel when count + `n` would exceed L, so the funnel
refuses the same word T0 refuses.

**The limit and the stop.** The limit L is 2^24 - 1 work units
(provisional, below). The funnel checks before each word it touches:
an access whose word would make the count exceed L does not touch that
word, and the funnel returns `LM_MEM_WORK_LIMIT` (`include/lm/mem.h`);
`lm_mem_charge` refuses the same way, adding nothing. A device access
refused this way never reaches its handler. The check is per word, so
a typed access of several words refused at a later word has made its
earlier words' accesses, with their effects: a device read among them
has had its side effects, and the refused word and those after it have
none. A row propagates the status as it propagates every other funnel
stop status; it is not a guest trap and has no continuation. The unit
stops `UNIMPLEMENTED` with a report naming the count and what was
refused: the virtual address of the refused access; for an
`lm_mem_charge` refusal, what it charged (a list step, CAR, CDR or
CAR-and-CDR, and the object it was given; a %DRAW-CHAR row and its
index; a %DISK-OP page and its CCW); for a service refusal, the
service (a fill and its page, or the pager operation and its page or
frame). For an instruction the report also names the row
(and, inside an inline callee or a `D-MICRO` resume, the innermost
token, 17.8) and the instruction's `pc` and `sp` at its start (its
operands are in the stopped state, where a row that has overwritten
one, as LENGTH its list, leaves it overwritten).
For a boundary step it names the step (sequence break, tick, event
delivery, Chaosnet service), the boundary's `icount` and, when the step
ran pending tokens, the innermost token running; for a host entry, the
entry. No row defines a step of its own: every row reaches the funnel
or a list step, so every row can stop here, whether or not its stop
list names the budget.

**The stop is terminal.** A stop at L or at S is a host resource stop,
not a guest event: no guest state records it and the machine does not
run on from it. One rule covers every unit and every point where the
funnel can refuse (each access, each `lm_mem_charge`, a fill or a pager
operation, the stack-group binding swap): the state is as the unit
left it at the refused access. Every access before it has been made,
with its effects, and every store, push and pop stays; nothing after
it has run, and nothing is rewound. A row's partial work is part of
that state: a list count written over its argument slot (LENGTH,
16.5), a bignum consed and partly filled (numbers contract 5.3), a
rectangle partly drawn (21.8). The report says where the unit stopped
(above), which is all a stop needs. A machine stopped at a limit is
for inspection only: it is not run on, and no state image is written
from it, as images are taken between units. The stop record marks a
limit stop as such, set only by the funnel when it returns
`LM_MEM_WORK_LIMIT` or `LM_MEM_SERVICE_LIMIT`; the one shared
rewind helper, through which every row restores the state its stop
rule names (13.9), never rewinds a limit stop, so no handler tests for
one. So no row's stop list needs to name the budget, no row has a
rule or a rewind of its own for it (a row's state rule for its stops,
such as 13.9's instruction start, covers its own stops and never this
one), and
no row checks ahead of its work whether the work will fit: the CADR
has no such check and runs on (12.15 U8), so a check would add
nothing guest-visible.

**Every guest-sized loop charges.** Every iteration of a loop whose
trip count comes from guest data charges at least one work unit:
through an access it makes, through a list step it runs, or, where an
iteration can make neither, through `lm_mem_charge(1)` at the
iteration's start. The contracts have two loops of the last kind:
%DRAW-CHAR's rows, which a sheet clips without reading (21.7 step 7),
and the disk transfer of `%DISK-OP`, which moves its pages physically
and charges each page (device contract 2.4). Every other such loop in
the contracts (the list walks of MEMQ, LENGTH, ASSQ and 20.2,
NTHCDR's CDR steps, 17.4's comparison and 17.6's string loop, 18.B4's
indirect walk, %DRAW-RECTANGLE's columns and rows (21.8), the bignum
digit loops, which read their digits through the funnel (numbers
contract 9.1), the callee contract's redispatches and searches,
nonlocal contract 7.4's offers, the stack-group binding swap of
stack-group contract 6 and the token loop of its 7.4) runs a list step
or reads guest memory on each iteration. A loop whose trip count does
not come from guest data runs a number of times fixed before it
starts: the bit and digit loops of the fixnum and flonum rows, whose
length is the word's or the mantissa's width. Loops inside a service
(a table search's probes, the pager's frame scans) charge no work
unit: the service's own bound caps each of them, and the service
count bounds the services. A row that adds a loop states which of
these it is.

**What the budget bounds.** One unit makes at most L work units and
starts at most S services, each bounded (a fill by one table search,
a pager operation by the pager contract); every other host loop inside
a unit charges at least one work unit per iteration or runs a fixed
number of times per work unit charged. A unit's host time is therefore
bounded by L work units plus S of the largest service, whatever guest
memory holds.

**The value.** A walk's cost per link depends on its row: the step's
charge, one or two reads of the cell (more when the cell is
forwarded), and the row's own PDL traffic (LENGTH rewrites its count
on each link, 16.5; ASSQ pushes and pops around its CAR step, 19.8). A
row that spends at most 8 work units a link walks at least 2^21 links
before the limit when no cell is forwarded. A list walk that stops at
the limit is circular, runs down a symbol that is its own cdr, or is
longer than L divided by its row's cost per link. Where a row can pass
the limit on finite data (such a list; 17.4's comparison of two large
structures; 20.2's nested walks; a row that touches each word of a
large object several times), the CADR would finish, and the stop is a
limit of the runtime.

**The funnel's interface.** The counts are module state of the
funnel, as the store is, so these take no machine:

| Function | Contract |
|---|---|
| `lm_mem_work_begin()`, `lm_mem_work_end()` | open and close a unit (above) |
| `lm_mem_charge(n)` | add `n` work units; `LM_MEM_WORK_LIMIT`, adding nothing, past L; `LM_MEM_NO_UNIT` with no unit open |
| `lm_mem_charge_service()` | add one to the service count, at the start of a fill or a pager operation only; `LM_MEM_SERVICE_LIMIT`, adding nothing, past S; `LM_MEM_NO_UNIT` with no unit open |
| `lm_mem_set_service_limit(s)` | the host's S, set with the store's size before the first unit |
| `lm_mem_peek(va, &q)` | host inspection: the word at `va` if its page is resident, else absent; no pager, device or count |

L is provisional: whether it is above every legitimate unit's count is
not yet measured. Experiment: run the engine over the reference traces
and fixtures recording each unit's largest count by row (and by
boundary step), and run the worst-case legitimate instructions: a
full-screen `%DRAW-RECTANGLE` (23,112 column words, 21.2), a `%BLT` of
the largest array once its row is specified, the largest bignum
product and division the traced worlds make (numbers contract 11),
the division with an add-back on every pass, and MEMQ, LENGTH and ASSQ walks of the longest lists the traced worlds
hold; time the last in both builds (a native walk of 2^24 CAR-and-CDR
steps takes about 0.8 s, 12.11; the Wasm build is unmeasured). Default
if the experiment cannot be run: L = 2^24 - 1. If it finds a legitimate
unit above L, L is raised to twice the largest count measured, provided
a unit of that size stays within about two seconds in the Wasm build;
otherwise that row's instruction is a limit of the runtime, listed in
`docs/compatibility.md` with the row, the count and its stop. Operations
whose work their operands bound, such as a disk transfer, charge the
slice's budget in proportion (design 11.2) and are not counted.

## 4. Operand fetch

The register field selects the routine through the dispatch `QADCM1`
(uc-macrocode 129-137; `strata/isa.dl` `isa_dispatch` section `isa_registers`). MOVE uses `QADCM4`
(155-162) and ND1 and ND2 use `QADCM5` (142-149): the same routines,
`QADCM4` entering with the 6-bit offset already loaded, which for
register 0 equals the 9-bit displacement because the register bits are
zero. The result is the same for all three.

Dynamic frequencies are from the S0.11 run (`evidence/S0.11.md`,
`evidence/S0.11-histogram.txt`, 345000000 decimal instructions; the
percentage is of the 207798204 decimal executed instructions of the
MAIN, ND1, ND2 and ND3 groups, which all carry an address):

| Mode | `reg`, offset | Address | Read | `t` after | Pops | Traps | Share |
|---|---|---|---|---|---|---|---|
| FEF | 0-3, any | `pointer(word at ap) + index` | typed | typed pointer | no | transport | 22.5% |
| QAQT | 4, any | `constants origin + offset` | typed | typed pointer | no | transport | 2.1% |
| LOCAL | 5, any | `ap + local origin + offset` | raw | typed pointer | no | none | 68.8% |
| ARG | 6, any | `ap + 1 + offset` | raw | typed pointer | no | none | 4.9% |
| PDL-POP | 7, 77 | `sp` | raw | typed pointer | yes | none | 1.6% |
| SELF | 7, 0-37 | `pointer(SELF) + 1 + offset` | typed | typed pointer | no | SELF-NOT-INSTANCE, transport | 0 |
| SELF-MAP | 7, 40-67 | `pointer(SELF) + 1 + map[offset]` | typed | typed pointer | no | SELF-NOT-INSTANCE, transport | 0 |
| undefined | 7, 70-76 | none | none | section 4.8 | no | SELF-NOT-INSTANCE or ILLEGAL-INSTRUCTION | 0 |
| extended | `len` 2 | as register 7, offset 76 | | | | | 0 |

No SELF, SELF-MAP, undefined or extended operand ran in the S0.11 trace;
their rows rest on the microcode alone (section 9).

### 4.1 FEF (registers 0-3)

`QAFE`, `QAFE1`, `QADR4` (uc-macrocode 213-218). The displacement is the
whole 9-bit field (`index`, 0 to 377), so the four register values
address the first 400 words of the function.

* Address: the pointer field of the word at `ap` (the frame's `%LP-FEF`
  slot, `frame.json` `call_block`, index 0) plus `index`. The base is
  the word at `ap`, not the `fef` state field: the microcode reads it
  from the frame (`QAFE1`). The two are equal except after a store into
  the frame's `%LP-FEF` slot (`docs/state-contract.md` section 2).
* Read: typed (`TRANSPORT`). A FEF slot that holds an
  external-value-cell pointer, as the compiler stores for a special
  variable (`sys/sys/qclap.lisp` 83-87), is followed to the value cell,
  and the value found there is the operand.
* `t`: the typed pointer of the word the read returns.
* Pops: none. `sp` unchanged.
* Traps: the `TRANSPORT` outcomes of section 1, with the funnel's
  stops for the outcomes it does not run (`illegal` halts, old space and
  `DTP-SELF-REF-POINTER` stop `UNIMPLEMENTED`; the latter's outcome is
  unverified, `TRANS-SRP`, uc-transporter 155, and the compiler stores
  such pointers for SELF-REF quote entries, `sys/sys/qclap.lisp` 98).
  A `TRANS-TRAP` (for example an unbound special, `DTP-NULL` in the
  value cell) runs the **transport trap protocol**
  (`TRANS-REALLY-TRAP`, `sys/ucadr/uc-transporter.lisp` 143-151):
  1. Before trapping, push two words with CDR code 0: first a
     `DTP-FIX` word whose pointer is the pointer of the word that
     trapped, then a `DTP-FIX` word whose pointer is that word's data
     type. `sp` rises by 2. The guest's error handler reads the trapping
     word from these two (`sys/eh/ehf.lisp`, `trans-trap-decode`), since
     the CADR keeps it in MD, which a stack group does not save.
  2. Trap `TRANS-TRAP`. `t` is what the mode had set before the read
     (for FEF and QAQT, its value from before the instruction); `pc` is
     past the instruction.
  3. Restart (`TRANS-TRAP-RESTART`, the `RESTART` entry after it): the
     error handler leaves the replacement word pushed on top of the two.
     Pop it, then pop and discard the two words of step 1. The
     replacement is the word read, used as it is: it is not dispatched
     through the transport again (`TRANS-TRAP` returns through the
     drop-through entry, uc-transporter 132-136; `TRANS-REALLY-TRAP`, 143-151), so a forward, `DTP-NULL` or `DTP-TRAP` replacement
     is not followed or trapped on. `t` becomes its typed pointer and
     the instruction continues with its operate phase.
  The trap entry and restart themselves are the trap package's (design
  8.3); this protocol is what the operand fetch hands it.

### 4.2 QAQT (register 4)

`QAQT`, `QAQT1`, then `QADR4` (uc-macrocode 249-251). The disassembler
names no mode; it prints the constant (`disass` 175-176).

* Address: the constants origin plus the 6-bit `offset`. The constants
  origin is the microcode's `A-V-CONSTANTS-AREA` (uc-parameters 1070),
  the origin of the area `CONSTANTS-AREA` (`sys/cold/qcom.lisp` 249), a
  constant of the booted world that the boot contract (S3.1) supplies
  (`docs/state-contract.md` section 1.2, A 366-427).
* Read: typed (`TRANSPORT`), as in 4.1, with the same traps and restart.
* `t`: the typed pointer of the word read. Pops: none.

### 4.3 LOCAL (register 5)

`QADLOC`, `QADLOC1` (uc-macrocode 237-240).

* Address: `ap` plus the local block origin plus `offset`. The local
  block origin is the field `%%LP-ENS-MACRO-LOCAL-BLOCK-ORIGIN` (bits
  0-7) of the entry state word at `ap - 1` (`%LP-ENTRY-STATE`,
  `frame.json`). The microcode keeps the sum `ap + origin` in
  `A-LOCALP`; the runtime derives it (`docs/state-contract.md` section
  1.2, A 433); the two differ only after a guest store into the frame's
  entry-state word, which compiled code does not make (the runtime
  follows its derivation and the lockstep would show such a store as a
  divergence). At the first macroinstruction of a boot `A-LOCALP` is 0,
  not the derived value (state contract D7), so a LOCAL operand before
  the first frame is entered (14.4) or returns (14.8) stops with a
  report; System 100's initial function has none
  (`docs/microcode-notes/boot-contract.md` section 7).
* Read: raw. The microcode reads the PDL buffer word directly; the
  comment at `QADLOC` says a local cannot be an invisible pointer.
* `t`: the typed pointer of the slot. Pops: none.

### 4.4 ARG (register 6)

`QADARG`, `QADARG1` (uc-macrocode 243-246).

* Address: `ap + 1 + offset`: the arguments start at index 1 from the
  frame pointer (`%LP-INITIAL-LOCAL-BLOCK-OFFSET`, `frame.json`
  `call_block_layout` `first_argument`).
* Read: raw. `t`: the typed pointer of the slot. Pops: none.

The address is bounded by the regular PDL as section 1 says.

### 4.5 PDL-POP (register 7, offset 77)

`QADPDL`, `QADPDL1` (uc-macrocode 256-259; `strata/isa.dl` `isa_bounds`
`pop`).

* Read: raw, the word at `sp`.
* `t`: its typed pointer (the popped word's CDR code is dropped).
* Pops: `sp` decreases by 1, in the fetch phase, before the operation
  and the delivery.
* Traps: none. The CADR does not check the pop against the frame; the
  runtime checks only the PDL bound of section 1.

### 4.6 SELF (register 7, offsets 0-37)

`QADPDLT` (uc-macrocode 263-275).

1. `SELF` is the Lisp-visible variable `SELF` (`A-MEMORY-LOCATION-NAMES`,
   `sys/cold/qcom.lisp` 990, A-memory word 61, `A-SELF`), read from its
   A-memory window word in guest memory.
2. If bits 25-31 of `SELF` (data type and CDR code together) are not
   `DTP-INSTANCE` with CDR code 0, the instruction traps
   `SELF-NOT-INSTANCE` (error table, `strata/ucode.dl` `error_table`, an
   `error` entry with no arguments and no restart). At the trap `t` is
   the word `SELF` with its pointer field zero (the microcode loads
   that into `M-T` for the test, uc-macrocode 266) and `sp` is unchanged.
3. Address: `pointer(SELF) + 1 + offset`, the instance's slot `offset`
   after its header word.
4. Read: typed (`TRANSPORT`), as in 4.1; at a `TRANS-TRAP` `t` is
   the word `SELF` with its pointer field zero. `t`: the typed pointer of the
   word read. Pops: none (the microcode pops and pushes back,
   uc-macrocode 258, 264; there is no net effect).

### 4.7 SELF-MAP (register 7, offsets 40-67)

`QADPDLT` and `QADPDLT-MAPPED` (uc-macrocode 263-290).

1. The `SELF` check of 4.6, step 2, with the same trap.
2. The mapping table is the Lisp-visible variable `SELF-MAPPING-TABLE`
   (`strata/ucode.dl`, A-memory word 134, `A-SELF-MAPPING-TABLE`), a 16-bit
   array. Raw read of the word at `pointer(SELF-MAPPING-TABLE) + 1 +
   (offset >> 1)`; the slot number `j` is that word's bits 0-15 when
   `offset` is even and bits 16-31 when it is odd (uc-macrocode
   281-287). That is element `offset` of the array's data, which starts
   one word after the array pointer.
3. Address: `pointer(SELF) + 1 + j`. Read: typed (`TRANSPORT`); at a
   `TRANS-TRAP` `t` is the plain number `offset >> 1`, all other bits
   zero (the microcode leaves it in `M-T`, uc-macrocode 281).
   `t`: the typed pointer of the word read. Pops: none.

The disassembler prints this mode as `SELF-MAP|n` with `n = offset -
40` (`disass` 191-194), while the microcode indexes the table by
`offset` itself. The contract follows the microcode (section 9, U2).

### 4.8 Undefined register-7 offsets (70-76)

`QADPDLT-MAPPED` (uc-macrocode 277-279): the `SELF` check of 4.6 runs
first (and traps `SELF-NOT-INSTANCE` when `SELF` is not an instance);
otherwise the instruction traps `ILLEGAL-INSTRUCTION` (an `error` entry,
no restart). At either trap `t` is the word `SELF` with its pointer
field zero and `sp` is unchanged. The decoder marks these modes
`LM_AMODE_UNDEFINED`; the interpreter runs this path for them, it does
not stop `UNIMPLEMENTED`.

### 4.9 Extended addresses

An instruction of the MAIN, ND1, ND2 or ND3 groups whose first halfword
has the displacement 776 (register 7, offset 76) is two halfwords long
(`strata/isa.dl` `isa_length`), and the second halfword carries a
register and a 10-bit offset (`extended_address`). The compiler emits
this, as the source `EXTEND`, for a LOCAL or ARG index above 77
(`defmic` 609; `sys/sys/qcp2.lisp` 2168-2190; `sys/sys/qclap.lisp`
82, 101-108).

Microcode 323 has no extended-address path. The first halfword reaches
the register-7 routine with offset 76 like any one-word address, which
traps as section 4.8 says; no operand path of the microcode advances
the instruction stream (the long branch and the stack-group resume
do, uc-macrocode 559, 572, 578 and uc-call-return 698).
So the runtime does what the microcode does: it ignores `ext` and the
decoder's extended `mode`, `reg` and `offset`, and executes section 4.8
for offset 76, with `pc` past the first halfword only (the CADR's
location counter has moved one halfword). On the store side register
7 traps at once, without the `SELF` check, so an extended store takes
section 5's stop for register 7. This is provisional (section 9, U1).

## 5. Store to an address

The ND3 forms `MOVEM` and `POP` store `t` to an address, and `SET-NIL`
and `SET-ZERO` store `NIL` or `FIX 0` through the same path (uc-macrocode
639-643; their rows are S2.4's). The dispatch is `D-ND3`
(uc-macrocode 423-430: `QIMVM` and `QIPOP`). The address is the
instruction's source address, read through the store dispatch `QADCM2`
(uc-macrocode 165-176), and the same rules of section 4 locate it.
`MOVEM` first sets `t` to the whole word at `sp`, CDR code included,
without popping (`QIMVM`, 306); `POP` sets `t` to the whole word at `sp`
and decreases `sp` by 1 (`QIPOP`, 302). Then:

| `reg` | Store | `t` after |
|---|---|---|
| 0-3 (FEF) | Typed write: `lm_write_typed(vm, va, LM_KIND_TRANSPORT_WRITE, t)` at `pointer(word at ap) + index`. It follows forwards by the `TRANSPORT-WRITE` outcomes (section 1's sources), stores the typed pointer of `t` with the CDR code of the word it replaces, and runs the GC write test on the stored word (`QSTFE`, `XSET2`, uc-macrocode 312-324) | typed pointer of `t` |
| 5 (LOCAL) | Raw write of the whole word `t`, CDR code included, at the LOCAL address of 4.3 (`QSTLOC`, 327-329) | unchanged |
| 6 (ARG) | Raw write of the whole word `t` at the ARG address of 4.4 (`QSTARG`, 332-334) | unchanged |
| 4, 7 | The dispatch traps (`P-BIT TRAP`, uc-macrocode 172, 175). The error table has no entry at the trapping dispatch (the table, `strata/ucode.dl` `error_table`, has no entry between I-memory 301 and 535 octal), so what the guest's error handler does with it is not known. The runtime stops `UNIMPLEMENTED` with a report naming the store; `POP` has already popped | unchanged |

The GC write test of a FEF store has outcomes the funnel does not run:
storing a `DTP-EXTENDED-NUMBER`, `DTP-LOCATIVE` or `DTP-ARRAY-POINTER`
that points into the extra-PDL area (`EXTRA-PDL-TRAP`, uc-transporter 447), or a `DTP-STACK-CLOSURE` (`STACK-CLOSURE-TRAP`, uc-stack-closure 22), makes the CADR copy the
object out first, which allocates (`D-GC-WRITE-TEST` and `GC-WRITE-TEST`, uc-parameters 2073 and 369). The extra-PDL outcome is
`lm_alloc_write_test` (`docs/microcode-notes/allocator-contract.md` section 7); the
stack-closure outcome stops `LM_MEM_UNIMPLEMENTED`, and so does the
store.

The `TRANSPORT-WRITE` outcomes differ from `TRANSPORT`: a `DTP-NULL`,
`DTP-TRAP` or `DTP-FREE` word in the target is overwritten, not
trapped on, so a store into an unbound special succeeds.

## 6. Destination delivery

### 6.1 Codes

The destination is two bits (`%%MACRO-DEST-FIELD`, `defmic` 614;
`strata/isa.dl` `isa_destination_field`). The compiler's names and their codes
(`defmic` 616-625, in units of 40000 octal of the instruction word):

| Code | Names | Delivery | Changes |
|---|---|---|---|
| 0 | `D-IGNORE`, `D-INDS` | none | nothing beyond `t` |
| 1 | `D-PDL`, `D-NEXT` | push | `sp`, the word at the new `sp` |
| 2 | `D-RETURN` | return from the frame | S2.7 |
| 3 | `D-LAST` | push the last argument, activate the call | the word pushed, then S2.7 |

The microcode's dispatch is `QMDTBD` (uc-parameters 1340-1349), on
`M-INST-DEST` for the MAIN forms (`QIMOVE1`, uc-macrocode 404-406, and
the same dispatch after CAR to CAAR) and for the AREFI forms
(`sys/ucadr/uc-array.lisp` 182). Each use is followed by a push of `M-T`
with `CDR-NEXT`, which only code 1 executes.

### 6.2 Code 0: ignore (`D-IGNORE`, `D-INDS`)

The result stays in `t` and nothing else changes (`QMDTBD` entry 0:
return at once, the push not executed). `D-INDS` is the same code: the
"indicators" are `t` (section 7).

### 6.3 Code 1: push (`D-PDL`, `D-NEXT`)

`sp` increases by 1 and the word at the new `sp` becomes the typed
pointer of `t` with CDR code `CDR-NEXT` (3): `(3 << 30) | (t &
0x3FFFFFFF)` (`QMDTBD` entry 1 executes the push that follows the
dispatch, uc-macrocode 405-406). `t` keeps the result, without the CDR
code bits it already lacks. `D-NEXT`, an argument of an open call, is
the same push: the open call block at `ipmark` gains an argument because
the words above it are its arguments (design.md section 5.3); neither
`ipmark` nor the block changes. The push is a raw write. A push past the
regular PDL's limit follows open decision D6 of the state contract (the
runtime stops with a report where the push's address `sp + 1` would
not be below `A-QLPDLH`, the exclusive limit of state contract section 3).

### 6.4 Code 2: return (`D-RETURN`)

Hands `t` to the return package: `lm_return(vm, t)` (design.md section
5.3), the microcode's `QMDDR` (`QMDTBD` entry 2; uc-call-return 756).
`t` is passed as it is, CDR code bits included (section 14.8 shows that
no step of the return reads them). Everything after that point is S2.7
(section 14.8): the unwind-protect check
when `ap` differs from `ipmark`, popping the frame, restoring `ap`,
`ipmark`, `pc` and `fef`, and delivering `t` to the destination recorded
in the frame's call state.

### 6.5 Code 3: last argument (`D-LAST`)

`sp` increases by 1 and the word at the new `sp` becomes the typed
pointer of `t` with CDR code `CDR-NIL` (2), marking it the last
argument (`QMDDL`, uc-macrocode 799-800). Then the call at `ipmark` is
activated: `lm_call_activate(vm)` (design.md section 5.3; `QMRCL`,
uc-macrocode 803-808, which takes the argument count as `sp - ipmark`
and the function as the word at `ipmark`). Activation, including what
`t` holds afterwards, is S2.7.

### 6.6 Miscellaneous instructions

A MISC instruction dispatches on the same two bits before it runs the
operation (`D-MISC-DEST`, uc-macrocode 501, 506-512), with the same four
outcomes: code 0 runs the operation and leaves its result in `t`; code
1 pushes the typed pointer of the result with `CDR-NEXT`
(`M-T-TO-STACK`, 516-520); code 2 enters `QMDDR` (S2.7) and code 3
`QMDDL` (6.5). The instructions of `strata/isa.dl` `isa_required`
accept only the codes listed there, because they rely on how the
dispatch leaves the micro-stack; their own rows (S2.4 onwards) state
what they do with another code.

### 6.7 Codes recorded in a frame

A frame's call state records the destination of its call in
`%%LP-CLS-DESTINATION` (`frame.json`), and a return delivers through the
same `QMDTBD` (`QIMOVE-EXIT`, uc-call-return 803-806). That table also
has code 4, `D-MICRO` (return to the microcode that made the call), and
codes 5-7, which halt (`ILLOP`). Only codes 0-3 occur in an instruction.
Section 14.8 gives the handling of codes 4-7.

## 7. `t` and the indicators

The CADR has no indicator bits. "Indicators" is the compiler's name for
`M-T` (`D-INDS` has code 0, `defmic` 618): the result of an instruction
is left in `M-T` whatever its destination, and the conditional branches
test `M-T` (`docs/state-contract.md` section 1.1, M 12). The state field
is `t`.

What sets `t`, from this contract's paths: every operand fetch (section
4) sets it to the operand's typed pointer; a store (section 5) sets it
as its table says; delivery codes 0, 1 and 3 leave it as the operate
phase left it; code 2 and an activation leave it to S2.7.

The contract for the branches (S2.6), on `t` as the previous
instruction left it (`QBRNL` to `QBRNNP`, uc-macrocode 567-597;
`strata/isa.dl` `isa_branch_condition`):

* **NIL test** (`NILIND`): true when bits 0-29 of `t` equal the typed
  pointer of `NIL` (`A-V-NIL`, a constant of the booted world). The CDR
  code bits of `t` are ignored.
* **Atom test** (`ATOMIND`): on the data type of `t` (`SKIP-IF-ATOM`,
  uc-parameters 1351-1385). `DTP-LIST` is not an atom. `DTP-SYMBOL`,
  `DTP-FIX`, `DTP-EXTENDED-NUMBER`, `DTP-LOCATIVE`, `DTP-U-ENTRY`,
  `DTP-FEF-POINTER`, `DTP-ARRAY-POINTER`, `DTP-STACK-GROUP`,
  `DTP-CLOSURE`, `DTP-SMALL-FLONUM`, `DTP-SELECT-METHOD`,
  `DTP-INSTANCE`, `DTP-ENTITY`, `DTP-STACK-CLOSURE` and
  `DTP-CHARACTER` are atoms. Every other data type, and the unused
  codes, halt the microcode (`ILLOP`); the runtime stops with a report
  there.
* The branches that pop (`pop` in `branch_conditions`) pop the stack
  when the branch is not taken; the pop does not change `t`.

## 8. Worked examples

The values are invented. Addresses and words are octal; a word is
written `DATA-TYPE pointer` with its CDR code after a slash when it is
not zero (`/NEXT` 3, `/NIL` 2). In every example `ap` = 5000, the word
at `ap` is `FEF-POINTER 200000`, the entry state at 4777 has local block
origin 3, `ipmark` = 5000, `sp` = 5010 and the word at 5010 is `FIX
7/NEXT`, unless the example says otherwise. `t` before is `FIX 1`.

**E1. FEF.** `MOVE D-IGNORE FEF|12`. The word at 200012 is
`EXTERNAL-VALUE-CELL-POINTER 300100`, and the word at 300100 is
`SYMBOL 400000/NIL`. The typed read follows the forward. After: `t` =
`SYMBOL 400000` (the CDR code dropped), `sp` = 5010, memory unchanged,
`pc` + 1.

**E2. FEF, unbound special.** As E1, but the word at 300100 is
`NULL 300077`. Before the trap the words `FIX 300077` (at 5011) and
`FIX 1` (at 5012, the data-type code of `DTP-NULL`) are pushed; `sp` =
5012, `t` = `FIX 1`. If the error handler proceeds, it pushes `FIX 42`
(`sp` 5013); the restart pops it and the two words (`sp` 5010), `t`
becomes `FIX 42`, and the instruction's delivery runs.

**E3. QAQT.** `MOVE D-PDL` register 4, offset 5, with the constants
origin 1000. The word at 1005 is `FIX 0`. After: `t` = `FIX 0`, `sp` =
5011, the word at 5011 = `FIX 0/NEXT`.

**E4. LOCAL.** `MOVE D-PDL LOCAL|2`. The address is 5000 + 3 + 2 =
5005; the word there is `LIST 123456/NIL`. After: `t` = `LIST 123456`,
`sp` = 5011, word at 5011 = `LIST 123456/NEXT`.

**E5. ARG.** `MOVE D-IGNORE ARG|0`. The address is 5001; the word there
is `FIX 3/NEXT`. After: `t` = `FIX 3`, `sp` = 5010.

**E6. PDL-POP.** `MOVE D-IGNORE PDL-POP`. After: `t` = `FIX 7`, `sp` =
5007; the word at 5010 is no longer state.

**E7. PDL-POP then push.** `MOVE D-PDL PDL-POP`. The fetch pops (`sp`
5007), the delivery pushes (`sp` 5010). After: `t` = `FIX 7`, the word
at 5010 = `FIX 7/NEXT`.

**E8. SELF.** `SELF` = `INSTANCE 600000`; `MOVE D-IGNORE` register 7,
offset 4. The word at 600005 is `FIX 11`. After: `t` = `FIX 11`.

**E9. SELF, not an instance.** `SELF` = `SYMBOL 400000` (NIL, say),
same instruction. Trap `SELF-NOT-INSTANCE`; `t` = `SYMBOL 0`, `sp` =
5010.

**E10. SELF-MAP.** `SELF` = `INSTANCE 600000`, `SELF-MAPPING-TABLE` =
`ARRAY-POINTER 700000`; register 7, offset 43. The word at 700000 + 1 +
21 = 700022 holds 000005 in bits 16-31 and 000002 in bits 0-15; offset
43 is odd, so `j` = 5. The word at 600006 is `FIX 2`. After: `t` =
`FIX 2`.

**E11. Undefined offset.** Register 7, offset 72, `SELF` an instance:
trap `ILLEGAL-INSTRUCTION`; `t` = `INSTANCE 0`, `sp` = 5010.

**E12. Extended address.** The halfwords `MOVE D-PDL` with displacement
776, then a second halfword naming LOCAL 100. With `SELF` =
`INSTANCE 600000` the instruction traps `ILLEGAL-INSTRUCTION` as E11,
with `pc` one halfword past the instruction's start; the second
halfword is not used.

**E13. D-RETURN.** `MOVE D-RETURN LOCAL|0`, the word at 5003 being
`FIX 5`. Fetch: `t` = `FIX 5`. Delivery: `lm_return(vm, FIX 5)`; the
rest is S2.7.

**E14. D-LAST.** `ipmark` = 5006 (an open call block, its function at
5006, one argument at 5007, the word at 5010 a second); `MOVE D-LAST
ARG|1`, the word at 5002 being `FIX 4`. Fetch: `t` = `FIX 4`. Delivery:
`sp` = 5011, the word at 5011 = `FIX 4/NIL`, then
`lm_call_activate(vm)` with three arguments (5011 - 5006); the rest is
S2.7.

**E15. D-IGNORE after CAR.** `CAR D-IGNORE LOCAL|1`: fetch sets `t` to
the word at 5004, the operation replaces `t` with its car; delivery
changes nothing more. A following `BR-NIL` tests that car.

**E16. Store: MOVEM to a local.** `MOVEM LOCAL|0`. `t` = the word at
5010 with its CDR code, `FIX 7/NEXT`; the word at 5003 becomes `FIX
7/NEXT`; `sp` = 5010; `t` = `FIX 7/NEXT`.

**E17. Store: POP to a special.** `POP FEF|12` with the FEF slot of E1
and the word at 300100 `NULL 300077/NIL`. `sp` = 5007; the write follows
the forward to 300100 and stores `FIX 7/NIL` there (the target's CDR
code, the value's typed pointer); `t` = `FIX 7`.

## 9. Unverified points and open questions

* **U1. Extended addresses trap.** Section 4.9 rests on reading the
  microcode: no macrocode path reads an operand from a second halfword,
  and offset 76 of register 7 reaches the trap. No extended-address
  instruction ran in the S0.11 trace. Experiment: run in the reference a
  fixture FEF with `MOVE D-PDL` and an extended LOCAL address (with
  `SELF` an instance and not) and compare the trap and state; the
  adapter's count of displacement 776 over a boot and Listener session
  shows whether any System 100 code depends on it. If the reference
  reads the extended operand instead, the contract changes to read it
  as section 4.3 or 4.4 with the 10-bit offset. Until then the runtime
  traps as specified.
* **U2. The SELF-MAP index.** The microcode reads mapping-table element
  `offset`, the disassembler names element `offset - 40`. Experiment:
  the reference over a fixture whose method reads a mapped instance
  variable. No such operand ran in the S0.11 trace; the default is the
  microcode's reading.
* **U3. SELF and SELF-MAP at all.** No register-7 operand other than
  PDL-POP ran in the S0.11 trace (instance variables were reached
  through AREFI-NEW forms instead). Rows that depend on them are
  `specified` from the microcode only until a fixture exercises them;
  the runtime follows this contract meanwhile.
* **U4. Store to register 4 or 7.** The microcode traps with no
  error-table entry (section 5). Experiment: a fixture `MOVEM` with
  register 4 in the reference shows what the error handler makes of it.
  Default: stop `UNIMPLEMENTED`.
* **U5. Self-reference pointers in a FEF.** A FEF operand that is a
  `DTP-SELF-REF-POINTER` stops `UNIMPLEMENTED` until the outcome of `TRANS-SRP` (uc-transporter 155) is settled by the lockstep (S2.4).
* **Q1. Operands above `sp`.** Section 4.4 stops on a LOCAL or ARG
  address above `sp`. If a fixture or the lockstep shows compiled code
  that reads such a slot, the contract must define its value.

## 10. Catalog rows

`profiles/100/catalog/contracts.json` gives the rows whose whole effect
is the data movement above: `QIMOVE MOVE` (sections 3, 4, 6), `QIND3
MOVEM` and `QIND3 POP` (sections 4 and 5). It also gives the eight
`QIBRN` rows, `BR` to `BR-ILL-7` (section 11), the rows of section
12.1 (section 12) and the fixnum rows of section 13. The other rows that fetch by section 4, deliver by
section 6 or store by section 5 get their rows with their operations.

Two ND3 address paths are not section 4: `PUSH-E` (section 12.9)
computes a locative to the address without reading through it as
section 4 does (dispatch `QADCM3`, uc-macrocode
179-192: FEF slots are followed by `TRANSPORT-WRITE`, LOCAL and ARG
give a locative to the PDL slot, registers 4 and 7 trap), and the BIND
forms locate the cell to bind with one level of indirection through
the FEF (dispatch `QADCM6`, 197-206).

## 11. Branches

The branch group is opcode 14 (`QIBRN`, uc-macrocode 529-530; the
microcode's opcode table sends 14 and 34 there, uc-macrocode 103 and
119). The sub-opcode, bits 13-15 of the first halfword
(`M-INST-SUB-OPCODE`, uc-parameters 520; the decoder's `sub`), selects
the kind through the dispatch `BRDTAB` (uc-macrocode 537-544; `strata/isa.dl`
`isa_dispatch` section `isa_branches`). A branch has no source address
and no destination: it reads `t` and, for two kinds, pops the stack; it
never changes `t`, and it neither traps nor allocates.

### 11.1 Kinds

`P` is the halfword index of the branch's first halfword, so `pc` is
`P + 1` when the branch runs (section 2). "Taken" sets `pc` to the
target (11.2); "not taken" sets `pc` to `P + len`, past the second
halfword of a long branch (11.3). Section 7 defines the NIL and atom
tests; the bullets below add what a branch does at their edges.

| `sub` | Name | Routine | Taken when | Not taken also | Compiler condition (`QB2`) |
|---|---|---|---|---|---|
| 0 | `BR` | `QBRALW` (549) | always | (never not taken) | `(ALWAYS NIL NIL)` |
| 1 | `BR-NIL` | `QBRNL` (567-568) | `t` is NIL | nothing | `(NILIND TRUE NIL)` |
| 2 | `BR-NOT-NIL` | `QBRNNL` (575-579) | `t` is not NIL | nothing | `(NILIND FALSE NIL)` |
| 3 | `BR-NIL-POP` | `QBRNLP` (589-592) | `t` is NIL; no pop | pops 1 | `(NILIND TRUE T)` |
| 4 | `BR-NOT-NIL-POP` | `QBRNNP` (594-597) | `t` is not NIL; no pop | pops 1 | `(NILIND FALSE T)` |
| 5 | `BR-ATOM` | `QBRAT` (581-583) | `t` is an atom | nothing | `(ATOMIND TRUE NIL)` |
| 6 | `BR-NOT-ATOM` | `QBRNAT` (585-587) | `t` is not an atom | nothing | `(ATOMIND FALSE NIL)` |
| 7 | `BR-ILL-7` | `ILLOP` (544) | section 11.6 | | none |

Routine lines are uc-macrocode. The compiler's encoding of each
condition is `QB2`'s table (`sys/sys/qclap.lisp` 1103-1114), whose third
element is the pop flag: true when the branch pops one word if it is
not taken (qclap 62-66).

* **NIL test.** Bits 0-29 of `t` equal the typed pointer of NIL
  (`A-V-NIL`); `t`'s CDR code bits are ignored (the microcode compares
  `Q-TYPED-POINTER M-T`). A `t` that `MOVEM` or `POP` left with a CDR
  code (section 5) is tested the same way.
* **Atom test.** By the data type of `t` (`SKIP-IF-ATOM`, section 7). A
  data type for which that dispatch halts (`ILLOP`) stops the runtime
  with a report naming the branch, `P` and `t`; `pc`, `sp` and `t` stay
  as the branch found them.
* **Pop.** `sp` decreases by 1; the word at the old `sp` is discarded
  unread (the microcode moves the PDL buffer word into `M-GARBAGE`). The
  pop is bounded by the regular PDL origin as section 1 says: where it
  would cross it the runtime stops with a report, before any change. The
  pop happens only when the branch is not taken: the taken path jumps to
  `QBRALW` first, and the pop sits in the `JUMP-XCT-NEXT` slot of the
  not-taken path (uc-macrocode 590-592, 595-597).

Dynamic counts per row are in `profiles/100/catalog/catalog.json`
(`counts`); `BR-ILL-7` never ran.

### 11.2 Target

The decoder gives the displacement and the target relative to `P`
(`include/lm/decode.h` `branch_disp`, `branch_target`):

* **Short** (`len` 1; the displacement field `D`, bits 0-8 of `raw`, is
  not 777): the displacement `d` is `D` for `D` below 400 and `D - 1000`
  for `D` from 400 to 776; the target is `P + 1 + d`.
* **Long** (`len` 2, `D` = 777): `d` is the second halfword `ext` read as
  a 16-bit two's-complement number (`ext - 200000` for `ext` from 100000
  up); the target is `P + 2 + d`.

In the decoder's terms the target is `P + branch_target` in both cases.
The arithmetic is the microcode's. `QIBRN` loads `M-B` with the
displacement field times two plus an indeterminate low bit
(`M-INST-ADR-*2+X`, uc-parameters 525: a byte offset whose low bit the
location counter ignores, uc-macrocode 530-532). `QBRALW` tests the
field's top bit (bit 9 of `M-B`, uc-macrocode 549). Clear, it adds `M-B`
to the location counter, which already holds `P + 1` (`QBRLZ2`,
550-552). Set, `QBRLZ1` (555-565) compares `M-B` with 1776. Below, it
copies bit 9 of `M-B` into bits 10-31 and returns to `QBRLZ2`, which gives
`D - 1000`. At 1776 or above (`D` = 777) it advances the instruction
stream (the location counter now holds `P + 2`), loads `M-B` with the
second halfword times two, copies its bit 16 (the halfword's bit 15)
into bits 17-31, and returns to `QBRLZ2`. The compiler agrees:
it encodes a short branch as the distance from `P` less 1 and a long one
as that distance less 2 (`QB2`, qclap 1116, 1125-1132).

The decoder and the microcode both read `D` = 400 as -400 (target
`P - 377`); the guest disassembler reads it as +400 (`disass` 85;
`strata/isa.dl` `isa_branch_displacement`), and the decoder marks such a branch
`unverified`. The contract follows the microcode (section 11.8, BU1). The
compiler never emits it: it refuses a short distance of 0 or of more
than 376 in magnitude (qclap 1129), so its short displacements lie in
-377 to 375.

`branch_disp` and `branch_target` are signed. The interpreter computes
the target in signed arithmetic (`P` is below 2^25 and `branch_target`
lies in -77776 to 100001, so 32 bits do not overflow) and checks it
before it changes `pc` (11.4).

### 11.3 The second halfword

The interpreter fetches the second halfword of a long branch after it
has decided the branch's kind and test and before it changes any state
(the decoder then takes it as `ext`). Both paths of the microcode read it: the taken path in `QBRLZ1`,
the not-taken path in `QBRNOT` (uc-macrocode 571-573, and 577-579 for
`BR-NOT-NIL`), which advances past it whenever `M-B` is 1776 or above.
So a not-taken long branch leaves `pc` = `P + 2`, and a not-taken long
`BR-NIL-POP` or `BR-NOT-NIL-POP` pops and skips the second halfword. A
second halfword at or past the FEF's limit PC is a code fetch failure
(`LM_MEM_CODE_BOUND`): the runtime stops with a report naming `P`, before
any change. The compiler emits a long branch's two halfwords together
inside the code, so compiled code does not meet the stop.

When several stops apply they are reported in the microcode's order,
which decides the kind and its test before it touches the second
halfword: first `BR-ILL-7` (11.6), then the atom dispatch's halt (11.1),
then a second halfword past the limit PC, then a pop below the PDL
origin or a target outside the code (11.4). A `BR-ILL-7` stops before
any second halfword is read, so its report carries no `ext`.

### 11.4 Target outside the code

The CADR adds the displacement to the location counter without a bound:
a target outside the function's code runs whatever halfwords lie there.
The runtime runs instructions only from the FEF's start PC up to its
limit PC (`strata/fef.dl` `fef_start_pc`, `fef_limit_pc`; design.md section 4.5, code
fetch). A taken branch whose target `P + branch_target` is negative,
below the start PC, or at or above the limit PC stops with a report
naming the FEF, `P` and the target; `pc`, `sp` and `t` stay as the
branch found them. The check is the branch's own: the code fetch bounds
only the limit PC, so a target in the FEF's header or constants would
otherwise run them as instructions. Every compiled target is a tag in
the function's code (`QB2` computes the distance from the tag's address,
qclap 1116), so compiled code does not reach the stop (section 11.8,
BU2). The not-taken path needs no check of its own: the next
instruction's code fetch checks `P + len`.

A branch to itself (a long `BR` whose second halfword is 177776, target
`P`) is a legal loop, not a stop. The CADR leaves it only through the
sequence-break and interrupt check at the top of its main loop (`QMLP`,
uc-macrocode 9), which runs before every instruction; the runtime's
instruction boundary, with its budget and event checks, does the same
after every branch, taken or not.

### 11.5 Code that crosses a page

Nothing is special about a branch whose target, or whose second
halfword, lies on another page than the branch. Every halfword the
interpreter runs, a long branch's second halfword and the instruction at
a target included, comes through the code fetch of the access funnel
(`lm_mem_fetch_code`, design.md section 4.5), which reads the word as
stored (no transport) and translates its page like any other virtual
access; a page that is not resident is the pager's
(`LM_MEM_PAGE_FAULT`). The CADR does the same: the main loop and the
instruction-stream advance read the instruction word through the map and
service a page fault before they continue (`QMLP`, uc-macrocode 9-11;
`INSTRUCTION-STREAM-FETCHER`, 75-78), and a taken branch starts the read
of its target's word in the cycle after it loads the location counter
(`QBRLZ2`, 550-552). A page fault during a branch's fetches is serviced
before the branch changes any state (11.3), so the branch then runs
once, as it would without the fault.

### 11.6 `BR-ILL-7`

Sub-opcode 7 dispatches to `ILLOP` (`BRDTAB`, uc-macrocode 544), which
halts the CADR (`sys/ucadr/uc-cadr.lisp` 88); there is no error-table
entry and no guest trap. The decoder marks it `LM_OP_INVALID`, without a
displacement. The runtime stops with a report naming the halfword and
`P`; nothing changes. The compiler has no condition for it (`QB2`), and
it never ran in the traced run.

### 11.7 Worked examples

Values are invented and numbers octal, in the notation of section 8.
The FEF's start PC is 40 and its limit PC 2000; NIL is `SYMBOL 400000`;
`sp` = 5010 with the word there `FIX 7/NEXT`. A branch halfword is
`sub * 20000 + 14000 + D`.

* **B1. BR, short forward.** At `P` = 100 the halfword 14012 (`BR`,
  `D` = 12). Target 100 + 1 + 12 = 113: `pc` = 113; `t` and `sp`
  unchanged.
* **B2. BR-NIL taken.** At `P` = 100 the halfword 34012, `t` = `SYMBOL
  400000`: `pc` = 113. With `t` = `SYMBOL 400000/NIL`, as `MOVEM` can
  leave it, the branch is still taken.
* **B3. BR-NIL not taken.** As B2 with `t` = `FIX 0`: `pc` = 101.
* **B4. BR-NIL-POP not taken.** At `P` = 100 the halfword 74012, `t` =
  `FIX 3`: `sp` = 5007, `pc` = 101, `t` = `FIX 3`.
* **B5. BR-NOT-NIL-POP taken.** At `P` = 100 the halfword 114012, `t` =
  `FIX 3`: `pc` = 113, `sp` = 5010.
* **B6. Short backward.** At `P` = 100 the halfword 14770 (`D` = 770,
  `d` = 770 - 1000 = -10). Target 100 + 1 - 10 = 71.
* **B7. Displacement 400.** At `P` = 600 the halfword 14400. Target
  600 + 1 - 400 = 201 (the guest disassembler would print 1201). The
  decoder marks it `unverified`; the runtime branches to 201.
* **B8. Long, taken.** At `P` = 1000 the halfwords 14777 and 177400
  (`d` = 177400 - 200000 = -400). Target 1000 + 2 - 400 = 402.
* **B9. Long, not taken, with pop.** At `P` = 1000 the halfwords 74777
  and 000600 (`BR-NIL-POP`), `t` = `FIX 3`: `sp` = 5007, `pc` = 1002.
  With `t` = NIL it is taken to 1000 + 2 + 600 = 1602, `sp` = 5010.
* **B10. BR-ATOM.** At `P` = 100 the halfword 134012. With `t` = `LIST
  123456`: not taken, `pc` = 101. With `t` = `FIX 5`: `pc` = 113. With
  `t` = `NULL 300077`: the atom dispatch halts on `DTP-NULL`, so the
  runtime stops with a report; `pc` (101), `t` and `sp` stay as the
  branch found them.
* **B11. Target past the code.** At `P` = 1770 the halfword 14010:
  target 1770 + 1 + 10 = 2001, at or above the limit PC 2000. Stop with
  a report; nothing changes.
* **B12. Across a page.** The FEF starts at word 377600 (pages are 400
  words). At `P` = 377, the high half of word 377600 + 177 = 377777, the
  last word of its page, is a long `BR` 14777; its second halfword, `P`
  = 400, is the low half of word 400000, on the next page, which is not
  resident. The fetch of the second halfword faults, the pager brings
  the page in, and the branch then runs; no state changes in between.
* **B13. BR-ILL-7.** The halfword 174012: stop with a report; nothing
  changes.

### 11.8 Unverified points

* **BU1. The sign of displacement 400.** The microcode's sign test reads
  `D` = 400 as negative; the disassembler reads it as positive (11.2).
  The compiler never emits it, and the decoder marks it. Experiment: run
  in the reference a fixture FEF with a `BR` of `D` = 400 and compare
  the PC after it (E2's comparison with the guest's `DISASSEMBLE` shows
  only the disassembler's reading). Until the fixture runs, the runtime
  follows the microcode.
* **BU2. Targets outside the code.** Section 11.4 stops where the CADR
  runs whatever lies at the target. Experiment: an adapter watch over a
  boot and Listener session for a taken branch whose target lies outside
  its FEF's start and limit PC; if one fires, the contract must say what
  runs there. Default: stop.
* **BU3. The long branch's targets.** `strata/isa.dl` `isa_long_branch` derives
  the marker from the microcode and the targets and sign from the
  disassembler; section 11.2 reads the same targets and sign from
  `QBRLZ1`. Experiment: the lockstep over a boot and Listener session
  compares the target of every long branch it runs; if it
  disagrees, the reference wins and the table is corrected. Until then
  the runtime follows section 11.2.

## 12. Data movement, list and predicate operations (S2.4)

This section gives the operate phase (section 3, phase 2) of the rows in
12.1. Fetch, store and delivery are sections 4 to 6 and are not restated
here. A further file is cited: `uc-fctns` is `sys/ucadr/uc-fctns.lisp`.
Error-table entries are `strata/ucode.dl` `error_table` entries, named by
their name and arguments.

### 12.1 Rows

Counts are the S0.11 run's (`catalog/frequency.txt`, rank and total,
decimal). A MISC row's number is decimal, as in the catalog; the octal
DEFMIC number follows the name.

| Row | Name | Section | Rank | Count |
|---|---|---|---|---|
| `QICAR CAR` | CAR | 12.6 | 4 | 16241715 |
| `QICAAR CAAR` | CAAR | 12.6 | 6 | 12180589 |
| `QIND2 SETE-CDR` | SETE-CDR | 12.8 | 8 | 10130293 |
| `QIND2 EQ` | EQ | 12.11 | 10 | 8678250 |
| `MISC 183` | CADDDR (267) | 12.7 | 11 | 8381622 |
| `QIND3 SET-NIL` | SET-NIL | 12.9 | 12 | 8361194 |
| `QIND4 PUSH-NUMBER` | PUSH-NUMBER | 12.10 | 13 | 7627991 |
| `QICADR CADR` | CADR | 12.6 | 21 | 4818066 |
| `MISC 171` | CADDR (253) | 12.7 | 22 | 4817604 |
| `MISC 226` | NOT, NULL (342) | 12.11 | 23 | 4557243 |
| `MISC 153` | POPPDL-11 (231) | 12.12 | 32 | 2059392 |
| `MISC 411` | EQ (633) | 12.11 | 39 | 1000226 |
| `MISC 343` | %P-CONTENTS-OFFSET (527) | 12.12 | 43 | 509239 |
| `MISC 264` | MEMQ (410) | 12.11 | 48 | 233235 |
| `MISC 146` | POPPDL-2 (222) | 12.12 | 53 | 22916 |
| `MISC 148` | POPPDL-4 (224) | 12.12 | 54 | 22800 |
| `MISC 292` | %P-DATA-TYPE (444) | 12.12 | 56 | 15699 |
| `MISC 227` | ATOM (343) | 12.11 | 72 | 2162 |
| `QICDR CDR` | CDR | 12.6 | 80 | 1493 |
| `QICDDR CDDR` | CDDR | 12.6 | 112 | 288 |
| `QIND3 SET-ZERO` | SET-ZERO | 12.9 | 131 | 157 |
| `QICDAR CDAR` | CDAR | 12.6 | 134 | 150 |
| `QIND3 PUSH-E` | PUSH-E | 12.9 | 182 | 48 |
| `QIND2 SETE-CDDR` | SETE-CDDR | 12.8 | 186 | 44 |
| `MISC 325` | FIND-POSITION-IN-LIST (505) | 12.11 | 196 | 31 |
| `QIND4 PUSH-CDR-STORE-CAR-IF-CONS` | PUSH-CDR-STORE-CAR-IF-CONS | 12.10 | 211 | 19 |

The MISC rows are the data-movement, list and predicate rows among the
40 most executed MISC rows, with ATOM and FIND-POSITION-IN-LIST added
(the latter shares MEMQ's walk). The rows of these kinds
left out are listed in 12.13.

### 12.2 Shared definitions

**`NIL` and `T`.** `NIL` is the typed pointer `A-V-NIL` and `T` the
typed pointer `A-V-TRUE`, constants of the booted world that the boot
contract supplies (`docs/state-contract.md` section 1.2, A 142-145). An
operation that returns `T` or `NIL` sets `t` to that typed pointer, CDR
code 0 (`XTRUE`, uc-macrocode 612; `XFALSE`, uc-fctns 99).

**Same object.** "`a` is `b`" compares bits 0-29 of the two words (the
typed pointers); CDR codes never take part.

**Error modes.** The CAR and CDR of a symbol or a number depend on four
2-bit fields of `%MODE-FLAGS` (`M-FLAGS`, `docs/state-contract.md`
section 1.1, M 26; `frame.json` `m_flags_fields`; uc-parameters
439-456): car-of-symbol mode in bits 1-2, car-of-number mode in bits
3-4, cdr-of-symbol mode in bits 5-6, cdr-of-number mode in bits 7-8.
The microcode's initial values are 1, 0, 1, 0 (uc-parameters 487-490),
and the guest changes them with `SET-ERROR-MODE` (`sys/sys/qmisc.lisp`
52-59). A step reads them from the state each time; it never assumes
the initial values.

**Typed read with location.** A typed read (section 1) returns a word.
The CDR step (12.4), PUSH-E (12.9) and %P-CONTENTS-OFFSET (12.12) also
need its **location**: the address the word was read from, which after a
forward is not the address the read started at. The microcode keeps it
in `VMA`, whose pointer each forward replaces while its data type is
kept (`TRANS-INVZ` and `TRANS-BFWD`, `sys/ucadr/uc-transporter.lisp`
238-245 and 258-268). The funnel's typed read (`include/lm/mem.h`)
reports the location with the word: the address of the word returned,
after the last forward it followed by the address rule of `TRANS-INVZ` and `TRANS-BFWD` (above). No
operation below follows a forward itself.

**Argument-type trap.** A step that meets an object it cannot take traps
with the error-table entry `ARGTYP` whose arguments are `CONS M-T T CAR
CAR` (the CAR step) or `CONS M-T T CDR CDR` (the CDR step) (uc-fctns 26,
36, 39, 43, 70, 83, 86, 89). At the trap `t` is the object (its typed
pointer), `pc` is past the instruction, and `sp` and memory are as the
instruction has left them so far: a fetch pop, a MISC argument pop and
an earlier step have taken effect. The **restart** is the error-table
restart the entry names (`RESTART CAR` and `RESTART CDR`, at I-memory
3027 and 3045 decimal in `strata/ucode.dl`, just before the steps' entry
points): the error handler leaves a replacement object in `t` (it writes
the saved `M-T`), the step runs again from its type dispatch on that
`t`, and the instruction then continues with its remaining steps and
its delivery.

**Transport trap in a step.** A `TRANS-TRAP` in a step's typed read runs
the protocol of section 4.1 (two words pushed, the trap, a restart with
a replacement word used as read), with `t` holding the step's input at
the trap.

**Continuations.** Each trap site hands the trap package (design 8.3)
the continuation of section 3.1: the entry, the resume point and the
kept registers under the names of the CADR registers that hold them,
which the trap package saves and restores with the stack group as the
CADR does. The table below lists section 12's trap sites with their resume points and kept registers. These registers are therefore live state at these sites
(`docs/state-contract.md` open decision D1; 12.15, U10). The error
handler also reads some of them for its message (the error table's
`DEFAULT-ARG-LOCATIONS` annotations).

| Row | Trap site | Resumes with | Live values |
|---|---|---|---|
| CAR to CDDR | any step | the trapped step, the rest of 12.6's steps, the delivery | `t` |
| CADDR, CADDDR | any step | the trapped step, the rest, the delivery | `t`; `M-A` the argument (uc-fctns 282-286, 482-487) |
| SETE-CDR, SETE-CDDR | any step | the trapped step, the rest, the store | `t` |
| MEMQ | the CAR-and-CDR step | that step, then the comparison of 12.11 | `t`; `M-C` the item `x`; `M-D` the link; `M-B` the list as popped (uc-fctns 2143-2154); at a trap in the cdr part, `M-A` the car (uc-fctns 116-117, 126) |
| FIND-POSITION-IN-LIST | the CAR-and-CDR step | that step, then the comparison of 12.11 | `t`; `M-D` the item `x`; `M-C` the list as popped (its typed pointer); `M-B` the count `m`, `FIX (i + 1)` when the link being stepped is at position `i` (uc-fctns 2183-2195); at a trap in the cdr part, `M-A` the car |
| PUSH-CDR-STORE-CAR-IF-CONS | the CAR-and-CDR step | that step, the push, the store | `t`; at a trap in the cdr part, `M-A` the car (uc-macrocode 770-773) |
| %P-CONTENTS-OFFSET | the read of step 1 | step 2 | `M-B` the offset; `VMA` the location `L` of step 1 (uc-fctns 1700-1704) |

At a trap in either read of %P-CONTENTS-OFFSET, `t` is what the
previous instruction left: the operation sets it only at the end.
`BAD-CDR-CODE` names no restart; its argument `VMA`, the location `L`
with `t`'s data type, is handed over with it.

### 12.3 The CAR step

`QCAR` and its dispatches (uc-fctns 24-45; `CAR-PRE-DISPATCH` 148-179;
`CAR-SYM-DISPATCH` 231-236; `CAR-NUM-DISPATCH` 240-245). Input and
output are `t`. On the data type of `t`:

| Data type of `t` | Result |
|---|---|
| `DTP-LIST`, `DTP-LOCATIVE` | Typed read (`TRANSPORT`) at `pointer(t)`; `t` := the typed pointer of the word returned (uc-fctns 28-31) |
| `DTP-SYMBOL` | By the car-of-symbol mode. 1: `NIL` if `t` is `NIL`, else the argument-type trap. 2: `NIL`. 0 and 3: the argument-type trap |
| `DTP-FIX`, `DTP-EXTENDED-NUMBER`, `DTP-CHARACTER` | By the car-of-number mode. 1: `NIL`. 0, 2 and 3: the argument-type trap (mode 2 is "whatever it is" in the field's comment, uc-parameters 444-447, but its dispatch entry traps) |
| `DTP-INSTANCE` | Out of scope (12.13): the CADR sends the instance a message (`QCARCDR-INSTANCE`, uc-fctns 47-51). The runtime stops `UNIMPLEMENTED` |
| every other data type, and the unused codes | The argument-type trap |

The read's outcomes are section 1's outcomes for `TRANSPORT`: a
list cell holding an external-value-cell pointer or a one-Q, header or
body forward is followed to the word it names; `DTP-TRAP`, `DTP-FREE`
and new-space `DTP-NULL` take the transport trap; `DTP-GC-FORWARD`
halts; old space and `DTP-SELF-REF-POINTER` stop `UNIMPLEMENTED`
(section 1).

### 12.4 The CDR step

`QCDR` and its dispatches (uc-fctns 68-107; `CDR-PRE-DISPATCH` 184-215;
`CDR-CDR-DISPATCH` 222-227; `CDR-SYM-DISPATCH` 249-254;
`CDR-NUM-DISPATCH` 258-263). On the data type of `t`:

**`DTP-LIST`.** Two parts.

1. Typed read by `TRANSPORT-CDR` at `pointer(t)`, giving the word `w`
   and its location `L` (12.2). This access kind exists to find the CDR
   code, not the car: in new space it follows only header and body
   forwards, and returns every other word as it is without trapping,
   `DTP-NULL`, `DTP-TRAP`, `DTP-FREE`, external-value-cell pointers and
   one-Q forwards included (section 1's sources, for `TRANSPORT-CDR`; `TRANS-OQF`, uc-transporter 252-256). In old space
   a one-Q or header forward stops `LM_MEM_NEEDS_TRANSPORT`.
   `DTP-GC-FORWARD` halts and `DTP-SELF-REF-POINTER` stops, as in
   section 1.
2. Dispatch on the CDR code of `w`:

| CDR code of `w` | Name | Result |
|---|---|---|
| 3 | `CDR-NEXT` | `t` keeps its data type and gets the pointer `L + 1`: the word after the car is the next cons, and nothing more is read. `t` := `(t & ~0x1FFFFFF) | (L + 1)`, with section 1's rule when `L + 1` does not fit in 25 bits (uc-fctns 79) |
| 2 | `CDR-NIL` | `t` := `NIL` (`CDR-IS-NIL`, uc-fctns 97-100) |
| 0 | `CDR-NORMAL` | Typed read (`TRANSPORT`) at `L + 1`; `t` := the typed pointer of the word returned. This read forwards and traps as the CAR step's does (`CDR-FULL-NODE`, uc-fctns 91-95) |
| 1 | `CDR-ERROR` | Trap `BAD-CDR-CODE` with the argument `VMA`, which is the location `L` with `t`'s data type. The entry names no restart. `t` is unchanged (uc-fctns 76-77) |

**`DTP-LOCATIVE`.** As the CAR step: a typed read (`TRANSPORT`) at
`pointer(t)`, `t` := its typed pointer. The cdr of a locative is the
contents of the cell it points to (the dispatch entry goes to the CAR
read, uc-fctns 198).

**`DTP-SYMBOL`.** By the cdr-of-symbol mode:

* 1: `NIL` if `t` is `NIL`, else the argument-type trap. 0: the trap.
* 2: `t` is unchanged, the symbol itself (`NIL` for `NIL`). The field's
  comment says mode 2 gives `NIL`, but the dispatch entry returns the
  symbol (uc-fctns 81-82, 252); the contract follows the microcode
  (12.15, U7).
* 3, the property list: `NIL` gives `NIL`. Any other symbol: `t` becomes
  a `DTP-LOCATIVE` whose pointer is `pointer(t) + 3` (the symbol's
  property-list cell; section 1's rule if the sum does not fit in 25
  bits) and the CDR step runs again on it, so `t` := the
  typed pointer of that cell's contents by a `TRANSPORT` read (`QCDPRP`,
  uc-fctns 103-107).

**`DTP-FIX`, `DTP-EXTENDED-NUMBER`, `DTP-CHARACTER`.** By the
cdr-of-number mode, as the CAR step's number row, with the CDR entry.

**`DTP-INSTANCE`.** Out of scope, as in the CAR step.

**Every other data type, and the unused codes.** The argument-type trap.

### 12.5 The CAR-and-CDR step

`CARCDR` (uc-fctns 111-128; the dispatch `SKIP-IF-LIST`, uc-parameters
1426-1459). Input `t`; output the car and the cdr of `t`. MEMQ,
FIND-POSITION-IN-LIST and PUSH-CDR-STORE-CAR-IF-CONS use it. On the
data type of `t`:

* `DTP-LIST`: the car is the CAR step's result and the cdr the CDR
  step's, both on `t`. The microcode reads the cell once: when the
  `TRANSPORT` read followed no forward it takes the CDR code from the
  word read, and otherwise it runs the whole CDR step (uc-fctns
  113-121). Both give the result above, since a word the `TRANSPORT`
  read returns without forwarding is one that `TRANSPORT-CDR` returns
  too. One case differs: when the car read takes the transport trap
  before following any forward and is restarted, the cdr is taken from
  the CDR code of the replacement word, by the table of 12.4 with `L` =
  `pointer(t)` (the replacement is in the register the CDR code is read
  from, and the location is unchanged; 12.15, U11). The read allows a
  sequence break
  (`CHECK-PAGE-READ-SEQUENCE-BREAK`, uc-parameters 250-251; 12.15, U8).
* `DTP-GC-FORWARD`, `DTP-EXTERNAL-VALUE-CELL-POINTER`,
  `DTP-ONE-Q-FORWARD`, `DTP-HEADER-FORWARD`, `DTP-BODY-FORWARD`,
  `DTP-SELF-REF-POINTER` and the unused codes: the microcode halts
  (`ILLOP`); the runtime stops with a report.
* Every other data type (`CARCDR-NOT-LIST`, uc-fctns 123-128): push `t`
  as a whole word (a raw push, CDR code 0, `sp` + 1), run the CAR step
  on `t` and keep the car, pop the pushed word back into `t`, then run
  the CDR step on it. An argument-type trap in the car part therefore
  finds the extra word on the stack; one in the cdr part does not.

### 12.6 CAR, CDR, CAAR, CADR, CDAR, CDDR (main opcodes)

`QICDDR` to `QICDAR` (uc-macrocode 370-401). Fetch by section 4 (the
dispatch `QADCM1`), run the steps below on `t` in the order given,
deliver by section 6:

| Row | Steps | Result |
|---|---|---|
| CAR | CAR | `(car x)` |
| CDR | CDR | `(cdr x)` |
| CAAR | CAR, CAR | `(car (car x))` |
| CADR | CDR, CAR | `(car (cdr x))` |
| CDAR | CAR, CDR | `(cdr (car x))` |
| CDDR | CDR, CDR | `(cdr (cdr x))` |

Stack effect: the fetch's (PDL-POP pops 1) and the delivery's. A trap in
a step stops the instruction before its delivery; the restart (12.2)
finishes the steps and delivers. After D-IGNORE or D-PDL, `t` is the
result; D-LAST and D-RETURN leave it to S2.7 (sections 6.4, 6.5).

### 12.7 CADDR and CADDDR (MISC 171 and 183)

`XCADDR` (uc-fctns 484-487) and `XCADDDR` (284-290). Pop the argument (a
raw pop within section 1's bound); `t` := its typed pointer. CADDR runs
the steps CDR, CDR, CAR; CADDDR runs CDR, CDR, CDR, CAR. Deliver `t` by
section 6.6. Stack effect: pops 1, then the delivery's. Traps: the
steps', with the argument handed over as `M-A` (12.2).

### 12.8 SETE-CDR and SETE-CDDR (ND2)

`QISCDR` and `QISCDDR` (uc-macrocode 618-622; `QCDDR`, uc-fctns 312).
Fetch by section 4, run CDR (SETE-CDR) or CDR, CDR (SETE-CDDR), then
store `t` to the same address by section 5 (`STOCYC`, which locates the
address again from the instruction through `QADCM2`). There is no
delivery: an ND2 instruction has no destination field. `t` after is
section 5's: for a FEF slot the stored typed pointer; for a local or an
argument the result, which has CDR code 0, so the slot is written with
CDR code 0. A PDL-POP operand pops in the fetch, and the store then
reaches register 7 and stops as section 5 says. After a step's restart
(12.2) the store follows.

### 12.9 SET-NIL, SET-ZERO and PUSH-E (ND3)

**SET-NIL and SET-ZERO** (`QISETN`, `QISETZ`, uc-macrocode 639-643). No
fetch. `t` := `NIL` (SET-NIL) or `DTP-FIX` 0 with CDR code 0
(SET-ZERO), then `t` is stored to the instruction's address by section
5, whose table gives `t` after and the traps.

**PUSH-E** (`QIPSHE`, uc-macrocode 635-637; the dispatch `QADCM3`,
179-192; `QEAFE` 222-231; `QVMALCL` and `QVMAARG` 337-364). Pushes a
locative to the instruction's address without reading through it as a
fetch would. `t` is unchanged and there is no delivery. By the register
field:

* 0-3 (FEF): typed read by `TRANSPORT-WRITE` at `pointer(word at ap) +
  index` (section 4.1's address). It follows every forward and does not
  trap on `DTP-NULL`, `DTP-TRAP` or `DTP-FREE` (section 1's sources, for `TRANSPORT-WRITE`). Push
  a word with CDR code `CDR-NEXT`, data type `DTP-LOCATIVE` and as
  pointer the read's location (12.2). For a special variable's FEF slot
  this is a locative to its value cell, bound or not.
* 5 (LOCAL) and 6 (ARG): push a word with CDR code `CDR-NEXT`, data
  type `DTP-LOCATIVE` and as pointer the slot's address by section 4.3
  or 4.4; nothing is read. Then set bit 15 (`%%LP-ENS-UNSAFE-REST-ARG`,
  `frame.json`) of the entry-state word at `ap - 1`, by a raw read and
  write that keep its other bits; the bit records that a pointer into
  the frame exists. Section 4.3's D7 rule applies to LOCAL.
* 4 and 7: trap `ILLEGAL-INSTRUCTION` (the error-table entry after the
  dispatch, uc-macrocode 637), with no restart and nothing pushed.

Stack effect: pushes 1, except at the trap.

### 12.10 PUSH-NUMBER and PUSH-CDR-STORE-CAR-IF-CONS (ND4)

**PUSH-NUMBER** (uc-macrocode 452-456). No fetch. Let `n` be bits 0-8
of `raw` (`M-INST-ADR`, 0 to 777). Push the word with CDR code
`CDR-NEXT`, data type `DTP-FIX` and pointer `n`, and set `t` to that
same word, CDR code bits included: `t` = `(3 << 30) | (DTP-FIX << 25) |
n`. It is the one row here that leaves CDR code bits in `t`; section 7's
tests ignore them. Stack effect: pushes 1.

**PUSH-CDR-STORE-CAR-IF-CONS** (uc-macrocode 762-775). No fetch.

1. Pop the word at `sp`; `t` := its typed pointer.
2. If its data type is not `DTP-LIST`: `t` := `NIL`, and the instruction
   ends.
3. Otherwise run the CAR-and-CDR step (12.5) on `t`. Push the cdr as a
   whole word, CDR code 0 (not `CDR-NEXT`: the push copies the result
   register as it is). `t` := the car, and `t` is stored to the
   instruction's address by section 5.
4. `t` := `T`.

Stack effect: pops 1, and pushes 1 when the popped word is a list. The
push comes before the store, so a store that stops (register 4 or 7,
section 5) leaves the cdr pushed.

### 12.11 Predicates and list searches: EQ, NOT, ATOM, MEMQ and FIND-POSITION-IN-LIST

**EQ, ND2** (`QIEQ`, uc-macrocode 608-613). Fetch by section 4, then pop
the word at `sp`; `t` := `T` if `t` is the popped word, else `NIL`. No
delivery. Stack effect: pops 1, and 1 more when the operand is PDL-POP
(the fetch pops first, so `EQ PDL-POP` compares the top two words).

**EQ, MISC 411** (`XMEQ`, uc-macrocode 605-613). Pop the second
argument, then the first; `t` := `T` if they are the same object, else
`NIL`; deliver by 6.6. Pops 2.

**NOT and NULL, MISC 226** (`XNOT`, uc-fctns 1983-1986). Pop the
argument; `t` := `T` if it is `NIL`, else `NIL`; deliver. Pops 1.

**ATOM, MISC 227** (`XATOM`, uc-fctns 1988-1991; `SKIP-IF-ATOM`,
uc-parameters 1351-1385). Pop the argument; on its data type,
`DTP-LIST` gives `NIL` and the atom types of section 7 give `T`; every
other data type and the unused codes halt the microcode (`ILLOP`), and
the runtime stops with a report. Deliver. Pops 1.

**MEMQ, MISC 264** (`XMEMQ`, uc-fctns 2143-2154). Arguments `(X LIST)`.
Pop `LIST` into `t`, then `X` into `x`, both as typed pointers. Then
repeat:

1. If `t` is `NIL`, the result is `NIL`.
2. `link` := `t`; run the CAR-and-CDR step on `t`; `t` := the cdr.
3. If the car is `x`, the result is `link`.

Deliver the result. Pops 2. A list that ends in an atom other than `NIL`
takes that atom into the CAR-and-CDR step, whose CAR step traps or not
by the error modes.

**MEMQ on a circular list.** The guest controls the list, and on the CADR
a circular one loops until a sequence break is taken inside the
CAR-and-CDR read (12.5; 12.15, U8). The runtime retires MEMQ as one
instruction, as the reference counts it, and the work budget of 3.2
bounds the walk: each CAR-and-CDR step adds to the work count, a walk
that reaches the limit is circular, runs down a symbol that is its own
cdr (12.4, cdr-of-symbol mode 2), or is longer than 3.2's bound for
the row, and the funnel's `LM_MEM_WORK_LIMIT` stops MEMQ
`UNIMPLEMENTED` with 3.2's report and state, `pc` past the
instruction. That is where the CADR's macro PC stands throughout the routine: the instruction stream
advances it when `QMLP` fetches the instruction, before the dispatch
(uc-macrocode 6-11, 61-63), so no microcode routine sees its own
instruction's address in it. A native walk of 2^24 CAR-and-CDR steps
through the funnel takes about 0.8 s (the Wasm build's time is
unmeasured), which a slice overruns once, at the stop; a walk that
ends before the limit retires the instruction, and the slice ends at
the next instruction boundary as usual.

**FIND-POSITION-IN-LIST, MISC 325** (`XFPIL`, uc-fctns 2183-2195;
`DEFMIC` 505, `sys/cold/defmic.lisp` 204). Arguments `(ELEMENT LIST)`.
Pop `LIST` into `t`, then `ELEMENT` into `x`, both as typed pointers;
`m` := the word of data type `DTP-FIX`, pointer 0 and CDR code 0 (the
count, `FIX 0`). Then repeat:

1. If `t` is `NIL`, the result is `NIL`.
2. `m` := `m + 1`, a 32-bit add on the whole word; run the CAR-and-CDR
   step on `t`; `t` := the cdr.
3. If the car is `x`, the result is the word `m - 1`, a 32-bit subtract
   on the whole word.

Deliver the result. Pops 2. While fewer than 2^24 links have been
counted the result is the fixnum `FIX (n - 1)`, CDR code 0, where `n` is
the number of links counted: the position of the link whose car is
`x`, counting the first link as 0. The whole-word arithmetic is the
microcode's (`M-B`, uc-fctns 2189, 2192, 2195): a result `m - 1` of
2^24 or more in the pointer field reads as a negative fixnum, and one
of 2^25 or more has carried into the data-type field. Within one run of the walk 3.2
bounds the count below that; a walk restarted by trap handlers keeps
its count across the traps (12.2) and can pass it, and the result is
then the word as computed.

"Is" is 12.2's comparison, as in MEMQ: a fixnum, character or small
flonum item matches the same immediate value, and an extended number
(bignum, flonum) only the same object. A list that ends in an atom other
than `NIL` takes that atom into the CAR-and-CDR step, as in MEMQ.

**Traps.** A trap in the CAR-and-CDR step (12.2's table) leaves `m` with
the trapped link already counted. The restart reruns the trapped CAR or
CDR step of 12.2 on the replacement in `t`, then the rest of the
CAR-and-CDR step as 12.5 gives it, then step 3; `m` is not incremented
again (the add precedes the step, and the restart resumes inside it).

**FIND-POSITION-IN-LIST on a circular list** loops on the CADR as MEMQ
does, until a sequence break is taken inside the CAR-and-CDR read. The
runtime bounds the walk by 3.2, as it bounds MEMQ's, and the row defines
no limit of its own: a walk that reaches 3.2's limit stops
`UNIMPLEMENTED` with a report naming FIND-POSITION-IN-LIST, the list and
the count, with the state 3.2 gives for the stop. Some walks make no
memory access at all: a symbol other than `NIL` under car-of-symbol mode
2 and cdr-of-symbol mode 2 (12.3, 12.4) has car `NIL` and cdr itself,
read from no word, so on the CADR the routine loops without a sequence
break and the machine hangs. 3.2's limit must end such a walk too
(MEMQ's likewise).

### 12.12 POPPDL-n, %P-CONTENTS-OFFSET and %P-DATA-TYPE

**POPPDL-2, POPPDL-4 and POPPDL-11, MISC 146, 148 and 153** (`XPOPIP`
to `XPOPIP-1`, uc-call-return 2795-2824; `POP-OPEN-CALL` 2901-2908).
The count `n` is the low four bits of the misc number, which is the
name's suffix read in octal (2, 4, and 11 octal = 9). `sp` := `sp - n`,
within section 1's bound. Then, while `sp < ipmark`, flush the open
call block at `ipmark`: if `ap` equals `ipmark`, trap
`ILLEGAL-INSTRUCTION` (no restart; `sp` already lowered); otherwise
`ipmark` := `ipmark` minus the field `%%LP-CLS-DELTA-TO-OPEN-BLOCK`
(bits 8-15) of the call-state word at `ipmark - 3` (`%LP-CALL-STATE`,
`frame.json`), read raw. The call-state word is guest-writable, so the
runtime checks each new `ipmark`: it must be below the old one and at
or above `ap`, else the runtime stops with a report. This bounds the
loop and every call-state read; the compiler's blocks always satisfy
it (a block is opened above the frame and above the block before it),
while the CADR would follow any delta around its PDL buffer. The
popped words are not examined. `t` is unchanged, and the delivery of
6.6 delivers it as it is, CDR code bits included: after PUSH-NUMBER
they are `CDR-NEXT`, which a POPPDL with D-RETURN hands to `lm_return`
unchanged and which the return does not read (section 14.8).

**%P-CONTENTS-OFFSET, MISC 343** (`XOMR` and `XOMR0`, uc-fctns
1695-1704). Arguments `(POINTER OFFSET)`. Pop the offset `o`, then the
pointer `p`, as whole words with no type check.

1. Typed read by `TRANSPORT-HEADER` at `pointer(p)`. It follows header
   and body forwards, takes the transport trap of 4.1 on `DTP-TRAP`,
   `DTP-FREE` and new-space `DTP-NULL`, and halts on a new-space
   external-value-cell pointer or one-Q forward (section 1's sources, for `TRANSPORT-HEADER`: `TRANS-EVCP-1` and `TRANS-OQF`, uc-transporter 247-255, test I-ARG bit 2). Keep its location `L`.
2. Typed read (`TRANSPORT`) at `(L + pointer(o)) mod 2^25`; `t` := the
   typed pointer of the word returned. The sum wraps, unlike section 1's
   rule: the CADR adds the two whole words (uc-fctns 1705), and System
   100 passes negative offsets, which reach the word before `L`
   (`(%P-CONTENTS-OFFSET x -1)`, `sys/sys/eval.lisp` 1417 and 2262).
   The 25-bit result goes to the funnel, which maps it as it maps any
   pointer (`GET-MAP-BITS`, uc-page-fault 206-222, and the map-miss fills, 379 and 397-413; 12.15, U9).

Deliver. Pops 2.

**%P-DATA-TYPE, MISC 292** (`XPDATP` and `XPDAT1`, uc-fctns 1638-1646).
Pop the argument `p` (whole word, no type check). Raw read at
`pointer(p)`: there is no transport dispatch, so a forward or a
`DTP-NULL` there is neither followed nor trapped on. `t` := the word
with CDR code 0, data type `DTP-FIX` and as pointer the data type of the
word read (bits 25-29, 0 to 37). Deliver. Pops 1.

### 12.13 Out of scope

* **CAR or CDR of an instance.** The CADR sends the instance a message
  (`INSTANCE-INVOKE-1`, uc-fctns 47-51), which needs the call package
  (S2.7) and instance invocation (`TODO.md`). The runtime stops
  `UNIMPLEMENTED` naming the row.
* **`QIND4 PUSH-CDR-IF-CAR-EQUAL`** (uc-macrocode 742-760; one
  execution in S0.11) calls `EQUAL` (`XEQUAL`), a structural comparison
  that can call Lisp: section 17 gives both.
* **Pointer and byte subprimitives** among the 40 most executed MISC
  rows, `%POINTER-DIFFERENCE`, `%MAKE-POINTER-OFFSET` and `%P-LDB`,
  compute on pointer fields or bytes rather than move data; they belong
  with the arithmetic and logic of S2.5.
* **Old space.** Every `LM_MEM_NEEDS_TRANSPORT` above waits for the
  collector (S3).
* **The other ND rows.** BIND-NIL, BIND-POP and the obsolete BIND are
  S2.8; SETE-1+, SETE-1- and the ND1 rows are S2.5; the stack-closure
  rows of ND4 belong to the stack-closure work.
* **Other MISC rows of these kinds** (`M-CAR`, `M-CDR`, the four-step
  CxR forms and the like) are outside the 40 most executed MISC rows and
  stay `unverified`. Their microcode reuses the steps above, so each is
  a short row to add. The three-step CxR forms, `SYMBOLP` and
  `%DATA-TYPE` are section 16.

### 12.14 Worked examples

The values are invented. The state is section 8's (`ap` 5000, local
block origin 3, `sp` 5010 holding `FIX 7/NEXT`, `t` `FIX 1`), with the
error modes at their initial values, `NIL` = `SYMBOL 2000` and `T` =
`SYMBOL 2005`. Memory holds the CDR-coded list `(1 2 3)` at 100000 (the
words `FIX 1/NEXT`, `FIX 2/NEXT`, `FIX 3/NIL`) and a full node at 250000
(`FIX 7` with CDR code 0, then `LIST 100000`). The local at 5003
(`LOCAL|0`) holds `LIST 100000`.

**E18. CAR.** `CAR D-PDL LOCAL|0`. Fetch: `t` = `LIST 100000`. CAR: the
word at 100000 is `FIX 1/NEXT`, so `t` = `FIX 1`. Push: the word at 5011
= `FIX 1/NEXT`, `sp` = 5011.

**E19. CDR, CDR-NEXT.** `CDR D-IGNORE LOCAL|0`. The word at 100000 has
CDR code 3: `t` = `LIST 100001`; 100001 is not read.

**E20. CDDR, CDR-NIL.** `CDDR D-IGNORE LOCAL|0`: the first CDR gives
`LIST 100001`, the second `LIST 100002`. A CDR of that finds CDR code 2
and gives `NIL`.

**E21. CDR, CDR-NORMAL.** CDR with `t` = `LIST 250000`: the word there
has CDR code 0, so the word at 250001 is read: `t` = `LIST 100000`.

**E22. Forwarded cell.** The word at 100001 is `HEADER-FORWARD 300000`;
300000 holds `FIX 2` (CDR code 0) and 300001 holds `LIST 400100`. CAR of
`LIST 100001`: the `TRANSPORT` read follows the forward, `t` = `FIX 2`.
CDR of `LIST 100001`: `TRANSPORT-CDR` follows it too, `L` = 300000, CDR
code 0, so 300001 is read: `t` = `LIST 400100`. CDR of `LIST 100000`
still gives `LIST 100001`, because the word at 100000 is not forwarded.

**E23. One-Q forward in a cell.** The word at 100000 is `ONE-Q-FORWARD
500000/NEXT`, and 500000 holds `FIX 9`. CAR of `LIST 100000` = `FIX 9`
(followed). CDR of `LIST 100000` = `LIST 100001`: `TRANSPORT-CDR`
returns the forward itself, whose CDR code is 3.

**E24. CAR of NIL and of a number.** CAR with `t` = `SYMBOL 2000` gives
`NIL` (car-of-symbol mode 1). CAR with `t` = `FIX 5` traps `ARGTYP`
(car-of-number mode 0) with `t` = `FIX 5` and `pc` past the
instruction. If the error handler proceeds with `LIST 100000` in `t`,
the CAR step runs again, `t` = `FIX 1`, and the delivery runs.

**E25. CDR-ERROR.** CDR of `LIST 600000`, whose word has CDR code 1:
trap `BAD-CDR-CODE` with `VMA` = `LIST 600000`; `t` is unchanged.

**E26. SETE-CDR.** `SETE-CDR LOCAL|0`: the fetch gives `LIST 100000`,
CDR gives `LIST 100001`, and the word at 5003 becomes `LIST 100001`
with CDR code 0; `t` = `LIST 100001`, `sp` = 5010.

**E27. EQ.** `EQ LOCAL|0` with the word at 5010 `LIST 100000/NEXT`:
the fetch gives `LIST 100000`, the pop gives the same typed pointer
(`sp` 5007): `t` = `SYMBOL 2005`.

**E28. PUSH-NUMBER.** `PUSH-NUMBER 12`: the word at 5011 =
`FIX 12/NEXT`, `sp` = 5011, `t` = `FIX 12/NEXT`.

**E29. PUSH-E.** `PUSH-E LOCAL|2`: the word at 5011 = `LOCATIVE
5005/NEXT`, `sp` = 5011; bit 15 of the word at 4777 is set; `t` stays
`FIX 1`.

**E30. MEMQ.** The item `FIX 3/NEXT` was pushed at 5011 and the list
`LIST 100000/NEXT` at 5012 (`sp` 5012). `MEMQ` with D-IGNORE pops both
(`sp` 5010) and walks the links `LIST 100000` (car `FIX 1`), `LIST
100001` (car `FIX 2`) and `LIST 100002` (car `FIX 3`, the item): `t` =
`LIST 100002`.

**E31. POPPDL-4.** `sp` = 5020 and `ipmark` = 5016, an open block whose
call-state word at 5013 has the delta field 16. POPPDL-4: `sp` = 5014,
which is below 5016, so the block is flushed: `ipmark` = 5016 - 16 =
5000 = `ap`. `sp` is not below 5000, so the loop ends.

**E32. %P-CONTENTS-OFFSET.** Arguments `ARRAY-POINTER 700000` and
`FIX 2`. The word at 700000 is an array header, which the
`TRANSPORT-HEADER` read returns, so `L` = 700000; the word at 700002 is
`FIX 44`: `t` = `FIX 44`.

**E33. %P-DATA-TYPE.** Argument `LOCATIVE 300100`, whose word is
`NULL 300077`: `t` = `FIX 1`, the data-type code of `DTP-NULL`; nothing
traps.

**E34. FIND-POSITION-IN-LIST.** The list of E30 (the word at 100002
has `CDR-NIL`), with the item `FIX 3/NEXT` at 5011 and the list `LIST
100000/NEXT` at 5012 (`sp` 5012). `FIND-POSITION-IN-LIST` with D-PDL
pops both (`sp` 5010) and walks `LIST 100000` (`n` = 1, car `FIX 1`),
`LIST 100001` (`n` = 2, car `FIX 2`) and `LIST 100002` (`n` = 3, car
`FIX 3`, the item): `t` = `FIX 2`, pushed as `FIX 2/NEXT` at 5011, `sp`
5011. With the item `FIX 4` the third step's cdr is `NIL` (`CDR-NIL`)
and the walk ends there: `t` = `NIL`. In the reference window
`s011/body-150026696`, boundary 150026718 is `FIND-POSITION-IN-LIST`
with D-PDL (instruction 55505: opcode 15, destination 1, misc number
505; 13, 1 and 325 decimal) with `sp` 634327: the list at 634327 is `LIST 6767025/NEXT` (word
33406767025) and the item at 634326 is the symbol `SYMBOL 2023254/NEXT`
(word 30602023254). At the next boundary `sp` is 634326 and holds `FIX
6/NEXT` (word 31200000006): the item is the car of the seventh link.

### 12.15 Unverified points and open questions

* **U7. CDR of a symbol in cdr-of-symbol mode 2.** The microcode returns
  the symbol, while its field comment says `NIL`. Only a guest that has
  called `SET-ERROR-MODE` reaches it. Experiment: a fixture with that
  mode taking the CDR of a symbol other than `NIL`, in the reference.
  Default: the microcode's reading.
* **U8. Sequence breaks inside a step.** The CAR-and-CDR step's read is
  a point where the CADR takes a pending sequence break inside the
  instruction (MEMQ, FIND-POSITION-IN-LIST,
  PUSH-CDR-STORE-CAR-IF-CONS). The runtime takes
  sequence breaks at instruction boundaries only, so a request pending
  during a long MEMQ is taken after it. Experiment: the lockstep with a
  sequence-break request raised during a MEMQ over a long list; if the
  reference switches inside it, the comparison defines the equivalence
  (the same switch, at the next instruction boundary). Default:
  boundaries only. A circular list, which the CADR leaves only
  through such a switch, stops the runtime with a report (12.11).
* **U9. The width of the %P-CONTENTS-OFFSET wrap.** 12.12 wraps the sum
  modulo 2^25 and lets the funnel map the result; the CADR's map reads
  fewer address bits, so a sum that differs only above them reaches the
  same word on both. Experiment: the lockstep over the interpreter's
  special binding (`sys/sys/eval.lisp` 1417), whose offset is -1.
  Default: modulo 2^25.
* **U10. Registers at a trap.** The continuations of 12.2 make `M-A`,
  `M-B`, `M-C`, `M-D` and the saved `VMA` live across a trap at the
  sites listed; whether anything else depends on them is open decision
  D1 of the state contract. Experiment: the lockstep over fixtures that
  trap in CADDR, MEMQ and %P-CONTENTS-OFFSET and are proceeded, comparing
  the saved stack-group words and the results. Default: save and
  restore the values listed.
* **U11. A transport trap in the CAR-and-CDR step's read.** 12.5 takes
  the cdr from the replacement word's CDR code after a restart in the
  car read when no forward had been followed, reading the microcode:
  the replacement is restored into the register the CDR code comes from
  (`sys/ucadr/uc-transporter.lisp` 143-151) and the location test then
  passes (uc-fctns 116). Experiment: a fixture whose MEMQ list has an
  unbound marker (`DTP-NULL`) as a car, proceeded in the reference.
  Default: the microcode's reading.

## 13. Fixnum arithmetic, comparison and logic

This section gives the operations of the ND1 group (opcode 11), the
numeric comparisons and the increment forms of the ND2 group (opcode
12), and the misc instructions of the same kind that ran most often in
the traced run. Each runs the microcode's fixnum path exactly. Every
other number (bignum, flonum, small flonum) and every result that does
not fit in a fixnum leaves the fixnum path for the bignum and flonum
paths of `docs/microcode-notes/numbers-contract.md` (S3.11); a runtime without those
paths stops there `UNIMPLEMENTED`, naming S3.11 (13.9). Operands of a
non-numeric type take the microcode's argument-type trap (13.5).

Citations in this section add `uc-arith` (`sys/ucadr/uc-arith.lisp`),
`uc-logical` (`sys/ucadr/uc-logical.lisp`), `uc-fctns`
(`sys/ucadr/uc-fctns.lisp`) and `ehf` (`sys/eh/ehf.lisp`). Error-table
entries are named by their I-memory address in octal, their name and
their arguments as `strata/ucode.dl` `error_table` gives them. Misc numbers
are the catalog's (decimal), with the octal `DEFMIC` number after them.

### 13.1 Rows

| Row | Routine | Operation | Result to |
|---|---|---|---|
| `QIND1 ND1-UNUSED` | `ILLOP` (uc-parameters 2177) | none: halts (13.4) | |
| `QIND1 +` | `QIADD` (uc-arith 1022-1031) | `a + b` | pushed, and `t` |
| `QIND1 -` | `QISUB` (1038-1047) | `a - b` | pushed, and `t` |
| `QIND1 *` | `QIMUL` (1054-1070) | `a * b` | pushed, and `t` |
| `QIND1 /` | `QIDIV` (1080-1090) | `a / b`, truncated | pushed, and `t` |
| `QIND1 LOGAND` | `QIAND` (uc-logical 115-132) | `a AND b` | pushed, and `t` |
| `QIND1 LOGXOR` | `QIXOR` (153-170) | `a XOR b` | pushed, and `t` |
| `QIND1 LOGIOR` | `QIIOR` (134-151) | `a OR b` | pushed, and `t` |
| `QIND2 =` | `QIEQL` (uc-arith 1354-1366) | T if `a = b` | `t` |
| `QIND2 >` | `QIGRP` (1372-1383) | T if `a > b` | `t` |
| `QIND2 <` | `QILSP` (1389-1400) | T if `a < b` | `t` |
| `QIND2 SETE-1+` | `QISP1` (uc-macrocode 628-630), `X1PLS` | `b + 1` | the address, and `t` |
| `QIND2 SETE-1-` | `QISM1` (624-626), `X1MNS` | `b - 1` | the address, and `t` |
| `MISC 267` (413) `INTERNAL-=` | `XMEQL` (uc-arith 1351-1352), then `QIEQL` | T if `a = b` | destination |
| `MISC 266` (412) `INTERNAL->` | `XMGRTH` (1369-1370), then `QIGRP` | T if `a > b` | destination |
| `MISC 265` (411) `INTERNAL-<` | `XMLESS` (1386-1387), then `QILSP` | T if `a < b` | destination |
| `MISC 213` (325) `1+` | `X1PLS` (952-959) | `a + 1` | destination |
| `MISC 214` (326) `1-` | `X1MNS` (961-968) | `a - 1` | destination |
| `MISC 217` (331) `ZEROP` | `XZEROP` (904-912) | T if `a = 0` | destination |
| `MISC 236` (354) `PLUSP` | `XPLUSP` (914-922) | T if `a > 0` | destination |
| `MISC 237` (355) `MINUSP` | `XMINUSP` (924-932) | T if `a < 0` | destination |
| `MISC 205` (315) `LDB` | `XLDB` (uc-fctns 1233-1265, 1330-1334) | byte of a number (13.8) | destination |
| `MISC 206` (316) `DPB` | `XDPB` (uc-fctns 1426-1475, 1551-1555) | number with a byte replaced (13.8) | destination |

The dispatch tables are `D-ND1` and `D-ND2` (uc-parameters 2177-2199):
ND1 sub-opcodes 1-7 are `+ - * / LOGAND LOGXOR LOGIOR`, ND2 sub-opcodes
0-2 and 6-7 are `= > <` and `SETE-1+ SETE-1-` (`disass` 72-75; the
compiler's `*PLUS` to `*LOGIOR`, `INTERNAL-=` to `INTERNAL-<` and `SETE
1+`, `SETE 1-`, `defmic` 499-515). ND2 sub-opcodes 3-5 (`EQ`, `SETE-CDR`,
`SETE-CDDR`) belong to S2.4. The misc names and argument lists are
`defmic` 72-73, 81-82, 85, 107-108 and 138-140. Every misc row above also
has a call entry (catalog `call_entry`): a CALL of the function reaches
the same routine through S2.7.

### 13.2 Fixnums and their values

A fixnum is a word of data type `DTP-FIX` whose 25-bit pointer field is
a two's-complement integer (`word.dl` `fixnum`: 25 bits, from
-16777216 to 16777215 decimal, -100000000 to 77777777 octal; its top bit
is `%%Q-BOXED-SIGN-BIT`). `word.dl` derives the width and marks it for
confirmation by E1 (13.11, AU1).

The **value** of an operand on the fixnum path is its pointer field
sign-extended from bit 24 to a 32-bit integer (`FXUNPK-P-1` and
`FXUNPK-T-2`, uc-arith 611-620: bits 25-31 are filled with bit 24). The
microcode computes in these 32-bit registers.

**A character is a fixnum here.** Every numeric dispatch below sends
`DTP-CHARACTER` down the fixnum path with `DTP-FIX` (13.3), and the byte
specifier check of 13.8 accepts it too. So `(+ #\A 1)` is the fixnum
102 octal, and a `DTP-CHARACTER` word compares `=` to the fixnum with
the same pointer. Only DPB returns a character (13.8); every other row
returns `DTP-FIX`.

**Packing a result.** A result value `r` is returned as the word
`DTP-FIX` with pointer `r mod 2^25` (bits 0-24 of `r`) when `r` lies in
the fixnum range. `FIXPACK-T` leaves that word in `t` with CDR code 0.
`FIXPACK-P` writes one word to both the new top of stack and `t`, with
CDR code `CDR-NEXT` (uc-arith 642-647): after `+ - * /` `t` carries CDR
code 3, which the branches ignore (section 11). The microcode checks the range in one of
two ways, both exact for the operations that use them:

* `FIXPACK-T` and `FIXPACK-P` (uc-arith 635-655) dispatch on bits 24 and
  25 of `r` (`D-FXOVCK`, 656-663): equal, the result is packed; unequal,
  it is an overflow (`FIX-OVERFLOW`, 667). Two sign-extended 25-bit
  values sum to at most 26 significant bits, so for `+`, `-`, `1+` and
  `1-` the test is exactly "r outside -2^24 to 2^24 - 1".
* `RETURN-M-1` (629-633) compares `r` with `NEGATIVE-SETZ` and
  `POSITIVE-SETZ` (-2^24 and 2^24, uc-parameters 127-128) before it
  enters `FIXPACK-T`; DPB uses it.

An overflow makes a bignum (`FIX-OVERFLOW-1`, `FIX-2-WORD-OVERFLOW`,
`OVERFLOW-BIGNUM-CREATE`, uc-arith 670-710), which allocates; the runtime
stops instead (13.9).

**T and NIL.** A comparison or predicate leaves in `t` either the word
`A-V-TRUE` (the symbol T) or `A-V-NIL` (the symbol NIL), both constants
of the booted world that the boot contract supplies
(`docs/state-contract.md` section 1.2, A 142-145; uc-parameters 788-789).
They carry CDR code 0.

### 13.3 Operand classes

The numeric routines dispatch on the data type of each operand, CDR
code ignored: `D-NUMARG` for a one-operand routine and for the word
operand of LDB and DPB, `D-NUMARG1` for the first of two and `D-FIXNUM-NUMARG2` for
the second when the first was a fixnum (uc-arith 1439-1543). The three
tables sort the data types (`word.dl` `word_data_types`, codes decimal) the
same way:

| Class | Data types | What happens |
|---|---|---|
| fixnum | `DTP-FIX` (5), `DTP-CHARACTER` (28) | the value of 13.2; the fixnum path continues |
| number | `DTP-EXTENDED-NUMBER` (6), `DTP-SMALL-FLONUM` (21) | the microcode's bignum and flonum paths (`ARITH-XNM-ANY`, `ARITH-SFL-ANY`, `ARITH-ANY-XNM`, `ARITH-FIX-SFL`, `ARITH-XNM`, `ARITH-SFL`), specified in `docs/microcode-notes/numbers-contract.md`; without them the runtime stops `UNIMPLEMENTED` naming S3.11, whatever the other operand is (13.9) |
| wrong type | `DTP-SYMBOL` (3), `DTP-LOCATIVE` (13), `DTP-LIST` (14), `DTP-U-ENTRY` (15), `DTP-FEF-POINTER` (16), `DTP-ARRAY-POINTER` (17), `DTP-STACK-GROUP` (19), `DTP-CLOSURE` (20), `DTP-SELECT-METHOD` (22), `DTP-INSTANCE` (23), `DTP-INSTANCE-HEADER` (24), `DTP-ENTITY` (25), `DTP-STACK-CLOSURE` (26) | `TRAP` with the routine's `ARGTYP` entry (13.5) |
| halt | `DTP-TRAP` (0), `DTP-NULL` (1), `DTP-FREE` (2), `DTP-SYMBOL-HEADER` (4), `DTP-HEADER` (7), `DTP-GC-FORWARD` (8), `DTP-EXTERNAL-VALUE-CELL-POINTER` (9), `DTP-ONE-Q-FORWARD` (10), `DTP-HEADER-FORWARD` (11), `DTP-BODY-FORWARD` (12), `DTP-ARRAY-HEADER` (18), `DTP-SELF-REF-POINTER` (27), codes 29-31 | `ILLOP`: the CADR halts; the runtime stops with a report (13.9) |

The operands are classified in the microcode's order and the first one
that leaves the fixnum path decides: for two operands, the first (`a`)
before the second (`b`).

The byte specifier of LDB and DPB and the new byte of DPB go through
`TRAP-UNLESS-FIXNUM` instead (uc-parameters 1510-1543): `DTP-FIX` and
`DTP-CHARACTER` pass, and every other data type, the halt and number
classes above included, traps with the routine's `ARGTYP` entry.

### 13.4 Two-operand instructions (ND1 and ND2)

`QIND1` and `QIND2` (uc-macrocode 409-414) run the operand fetch of
section 4 (through `QADCM5`) before they dispatch on the sub-opcode, so
the address's operand is in `t`, and a PDL-POP address has popped it,
when the operation starts. Then:

1. **Operands.** `b` is `t`, the fetched operand. `a` is the word at
   `sp` after the fetch: the value pushed before the instruction (the
   compiler pushes the first argument and addresses the second). The
   routines name them so: `a` is "PP", argument 0, and `b` is "M-T",
   argument 1, in their error-table entries (13.5).
2. **Classify** `a`, then `b` (13.3).
3. **Pop `a`.** `sp` decreases by 1 (`FXUNPK-P-1`). This happens when
   `a` is a fixnum, before `b` is classified.
4. **Compute** on the values (13.2), as below.
5. **Deliver.** ND1 pushes the packed result with CDR code `CDR-NEXT`
   and leaves it in `t`: for `+ - * /` through `FIXPACK-P` (uc-arith
   642-647), so `t` has CDR code `CDR-NEXT` as well; for the logical
   rows `t` is set with CDR code 0 and `M-T-TO-CPDL` (679-683) pushes it
   with `CDR-NEXT`. ND2 leaves T
   or NIL in `t` and pushes nothing. The groups have no destination
   field; nothing else is delivered.

So a two-operand instruction moves `sp` by: ND1 0 (pop `a`, push the
result), or -1 with a PDL-POP address; ND2 -1, or -2 with PDL-POP. The
push is bounded as section 6.3 says.

The operations, with `x` the value of `a` and `y` that of `b`:

* **`+`, `-`.** `r = x + y`, `r = x - y` (`QIADD` 1031, `QISUB` 1047).
  Packed by `FIXPACK-P`; out of range is an overflow (13.9).
* **`*`.** The full product `x * y` (`MPY`, uc-arith 33-39, 64 bits:
  `QIMUL` puts `y` in Q and multiplies by `x`). It is a fixnum exactly
  when bits 24-55 of the 64-bit product are all equal, that is when the
  product lies in -2^24 to 2^24 - 1 (`QIMUL` 1064-1070 tests the
  discarded bits and the sign together); otherwise it is an overflow
  (`FIX-2-WORD-OVERFLOW`). The packed result is the product's low 25
  bits.
* **`/`.** Integer division truncated toward zero (`DIV`, uc-arith
  45-60): the magnitude of `x` is divided by `y`, and the quotient is
  negated when `x` and `y` differ in sign; the remainder is discarded.
  So 7/-2 = -3, -7/2 = -3, -7/-2 = 3 (13.11, AU2). The quotient is
  packed by `FIXPACK-P`; the only quotient out of range is `-2^24 / -1
  = 2^24`, an overflow (the routine's own comment, 1090). A zero `y`
  traps `DIVIDE-BY-ZERO` (13.5) after `a` has been popped.
* **`LOGAND`, `LOGXOR`, `LOGIOR`.** The bitwise operation on the two
  32-bit values; the result's low 25 bits are the pointer (`QIAND0`
  uc-logical 131-132 and the like). Two sign-extended values give a
  sign-extended result, so the logical rows never overflow.
* **`=`, `>`, `<`.** Signed comparison of the 32-bit values: `t` = T
  when `x = y`, `x > y`, `x < y` respectively, else NIL (`QIEQL`
  1365-1366, `QIGRP` 1382-1383, `QILSP` 1399-1400). The first operand is
  on the left: `> ` asks whether the pushed operand exceeds the
  addressed one.

**`ND1-UNUSED`** (sub-opcode 0) dispatches to `ILLOP` (uc-parameters
2177) and halts; the runtime stops with a report naming the halfword and
`P`. The operand fetch has run before the dispatch, so a trap of the
fetch (section 4) comes first.

### 13.5 Traps

Every trap below is the microcode's `TRAP` (`sys/ucadr/uc-interrupt.lisp`
9-28) with the error-table entry at the trapping instruction; the trap
entry, the guest's error handler and the restart are the trap package's
(design 8.3). This contract gives what the trap package needs: the
entry, the restart tag, and the state at the trap.

**Argument-type traps.** An `ARGTYP` entry's arguments are the expected
type, where the offending operand is (`PP`, the word at `sp`, or `M-T`,
which is `t`), its argument number (`T` for the only argument), and the
restart tag (`ehf` 1509-1520). The error handler reads the operand from
that place, and a proceed stores a replacement there and restarts at the
tag. Each `ARGTYP` entry has an `ARG-POPPED` entry at the same address,
which the System 100 error handler records but does not read
(`sys/eh/eh.lisp` 2311-2317); both are in `strata/ucode.dl`. The registers an
entry does not name (for example `M-1` at an `a`-wrong trap or at
`DIVIDE-BY-ZERO`) have no defined value; the trap package writes a
deterministic value there (`docs/state-contract.md` X4, D2).

**Continuation after a restart.** The restart re-enters the routine
only; what follows it is the instruction's own remaining work, which the
runtime runs after the restarted routine returns: an ND1 row pushes its
result as 13.4 step 5 says (for the logical rows the push is
`M-T-TO-CPDL`, which `QIAND`, `QIXOR` and `QIIOR` call after the
routine, uc-logical 115-116, 134-135, 153-154); an ND2 row ends; a misc
row delivers `t` to its destination (section 6.6); `SETE-1+` and
`SETE-1-` store `t` to their address (13.6 step 3, `STOCYC`).

| Row | `a` wrong (argument 0) | `b` wrong (argument 1) |
|---|---|---|
| `+` | 13717 `ARGTYP NUMBER PP 0 QIADD` | 13721 `ARGTYP NUMBER M-T 1 QIADD0` |
| `-` | 13726 `ARGTYP NUMBER PP 0 QISUB` | 13730 `ARGTYP NUMBER M-T 1 QISUB0` |
| `*` | 13735 `ARGTYP NUMBER PP 0 QIMUL` | 13737 `ARGTYP NUMBER M-T 1 QIMUL0` |
| `/` | 13752 `ARGTYP NUMBER PP 0 QIDIV` | 13754 `ARGTYP NUMBER M-T 1 QIDIV0` |
| `LOGAND` | 12337 `ARGTYP (FIXNUM BIGNUM) PP 0 QIAND0` | 12341 `ARGTYP (FIXNUM BIGNUM) M-T 1 QIAND1` |
| `LOGXOR` | 12361 `ARGTYP (FIXNUM BIGNUM) PP 0 QIXOR0` | 12363 `ARGTYP (FIXNUM BIGNUM) M-T 1 QIXOR1` |
| `LOGIOR` | 12350 `ARGTYP (FIXNUM BIGNUM) PP 0 QIIOR0` | 12352 `ARGTYP (FIXNUM BIGNUM) M-T 1 QIIOR1` |
| `=`, `INTERNAL-=` | 14174 `ARGTYP NUMBER PP 0 QIEQL` | 14176 `ARGTYP NUMBER M-T 1 QIEQL0` |
| `>`, `INTERNAL->` | 14203 `ARGTYP NUMBER PP 0 QIGRP` | 14205 `ARGTYP NUMBER M-T 1 QIGRP0` |
| `<`, `INTERNAL-<` | 14212 `ARGTYP NUMBER PP 0 QILSP` | 14214 `ARGTYP NUMBER M-T 1 QILSP0` |

State at the trap, for these rows:

* **`a` wrong.** Nothing has been popped beyond the fetch: `a` is the
  word at `sp`, `t` is `b`. The restart tag (`QIADD` and so on) is the
  routine's entry: the operation runs again from step 2 of 13.4 with the
  word at `sp` and `t` as they are after the proceed.
* **`b` wrong.** `a` has been popped (`sp` is one lower) and its value
  (13.2), a 32-bit integer, is in the microcode register `M-1`; `t` is
  `b`. The restart tag (`QIADD0` and so on) continues with the
  classification of `t`, `M-1` still holding `a`'s value. The trap
  package saves `M-1` as the stack group's `SG-AC-1`
  (`docs/state-contract.md` X4), so the runtime must hand it `a`'s value
  there (13.11, AU4).

For the misc comparisons `INTERNAL-=`, `INTERNAL->` and `INTERNAL-<`
the misc entry first pops the second argument into `t` (typed pointer,
uc-arith 1352, 1370, 1387); from there they run the ND2 routine and its
entries, so the state at the trap is the same with `b` the popped
second argument.

The one-operand routines:

| Row | Entry | State at the trap |
|---|---|---|
| `1+`, `SETE-1+` | 13653 `ARGTYP NUMBER PP T X1PLS` | the operand at `sp`, not popped (for `SETE-1+` it is the copy pushed at the fetch's `sp + 1`, 13.6) |
| `1-`, `SETE-1-` | 13657 `ARGTYP NUMBER PP T X1MNS` | the same |
| `ZEROP` | 13622 `ARGTYP NUMBER PP T XZEROP` | the same |
| `PLUSP` | 13627 `ARGTYP NUMBER PP T XPLUSP` | the same |
| `MINUSP` | 13634 `ARGTYP NUMBER PP T XMINUSP` | the same |

The restart tag is the routine's entry; it classifies the word at `sp`
again. LDB's and DPB's entries are in 13.8.

**Division by zero.** `DIV1A` (uc-arith 49-50) traps when the divide's
first step overflows, which happens when `y` is 0, with the entry at
12732 `DIVIDE-BY-ZERO` and no arguments. The entry has no restart: the
error handler reports the error and cannot proceed (`ehf` 1829-1849). At
the trap `a` has been popped (`sp` one lower) and `t` is `b`, the zero
(a `DTP-FIX` or `DTP-CHARACTER` word with pointer 0).

### 13.6 `SETE-1+` and `SETE-1-`

`QISP1` and `QISM1` (uc-macrocode 624-630): after the operand fetch of
section 4,

1. push `t` (the fetched operand, CDR code 0) at `sp + 1`;
2. run `X1PLS` (`SETE-1+`) or `X1MNS` (`SETE-1-`) on it, as the misc
   `1+` and `1-` of 13.7 do: classify the word at `sp`, pop it, compute
   `r = x + 1` or `r = x - 1`, and pack `r` into `t` with `FIXPACK-T`
   (overflow: 13.9);
3. store `t` to the instruction's address through the store path of
   section 5 (`STOCYC`, uc-macrocode 307-308, the path `MOVEM` uses
   after it has set `t`).

The store follows section 5's table with `t` the packed result, CDR code
0: a FEF slot gets the result with the target's CDR code; a LOCAL or ARG
slot gets the whole word, so its CDR code becomes 0 (13.11, AU5); an
address in register 4 or 7 stops as section 5 says. `sp` ends where the
fetch left it. A PDL-POP address (register 7, offset 77) is fetched and
popped and then reaches the register-7 store stop; the compiler does not
emit it.

### 13.7 Misc instructions

A misc instruction finds its arguments on the stack, the last argument
at `sp` (section 6.6 for its destination). The routines below pop their
arguments and leave the result in `t`; the misc dispatch then delivers
`t` to the destination as section 6.6 says.

* **`INTERNAL-=`, `INTERNAL->`, `INTERNAL-<`** (two arguments). `b` is
  the word at `sp` and `a` the word below it. The entry pops `b` into `t`
  (its typed pointer) and runs 13.4 steps 2-4 for `=`, `>`, `<`: classify
  `a` then `b`, pop `a`, compare. Two pops; the result is T or NIL.
* **`1+`, `1-`** (one argument). Classify the word at `sp` (`D-NUMARG`),
  pop it, `r = x + 1` or `r = x - 1`, packed by `FIXPACK-T` (13.2;
  overflow 13.9).
* **`ZEROP`, `PLUSP`, `MINUSP`** (one argument). Classify the word at
  `sp`, pop it, and set `t` to T when `x = 0`, `x > 0`, `x < 0`
  respectively, else NIL (`XZEROP` 909-912, `XPLUSP` 919-922, `XMINUSP`
  929-932).

### 13.8 LDB and DPB

A **byte specifier** is a fixnum (or character, 13.3) whose pointer bits
0-5 are the byte's size `s` and bits 6-23 its position `p`, the number
of bits below the byte; bit 24 is not read (uc-fctns 1244, 1252). The
microcode handles sizes 0 to 24 (decimal); a size above 24 traps with a
`FIXNUM-FIELD` entry. The byte is taken from, or put into, the number's
value of 13.2 as though its sign extended without limit.

**LDB** (`(LDB PPSS WORD)`, `defmic` 72; uc-fctns 1233-1265, 1330-1334).
The word is at `sp`, the byte specifier below it.

1. Classify the word at `sp` by `D-NUMARG` (13.3); a wrong type traps
   6737 `ARGTYP NUMBER PP 1 XLDB`, nothing popped. Pop it; `x` is its
   value.
2. The byte specifier, now at `sp`, must pass `TRAP-UNLESS-FIXNUM`,
   else 6741 `ARGTYP FIXNUM PP 0 XLDB0`, with the word popped and `x` in
   `M-1` (the `ARG-POPPED` entry names `(FIXPACK M-1)`).
3. `s` = 0: pop the byte specifier; `t` = `FIX 0` (`XLDB-ZERO`).
4. `s` above 24: trap 6744 `ARGTYP FIXNUM-FIELD PP 0 XLDB0`, state as in
   step 2.
5. Otherwise pop the byte specifier; `t` is `DTP-FIX` with pointer
   `floor(x / 2^p) mod 2^s`: bits `p` to `p + s - 1` of `x`, with `x`'s
   sign bit copied above bit 31. The microcode shifts `x` right
   arithmetically, one bit at a time, until the byte lies within 32 bits
   (`XLDB2`, `XLDB3`), then extracts it, so a position of 32 or more
   gives `s` copies of the sign. The runtime computes the closed form
directly, with the shift count clamped to 31 (a C shift by 32 or more is
undefined), and does not loop per bit. The result is never negative and always
   fits (`s` is at most 24).

Two pops in every completed case; LDB never overflows or allocates on
the fixnum path.

**DPB** (`(DPB VALUE PPSS WORD)`, `defmic` 73; uc-fctns 1426-1475,
1551-1555). The word is at `sp`, the byte specifier at `sp - 1`, the new
byte (`VALUE`) at `sp - 2`.

1. The new byte, at `sp - 2`, must pass `TRAP-UNLESS-FIXNUM`, else 7124
   `ARGTYP FIXNUM (PP -2) 0 XDPB`, nothing popped.
2. Note the word's data type. Classify the word by `D-NUMARG`; a wrong
   type traps 7126 `ARGTYP NUMBER PP T XDPB`, nothing popped. Pop it;
   `x` is its value.
3. The byte specifier must pass `TRAP-UNLESS-FIXNUM`, else 7130
   `ARGTYP FIXNUM PP 1 XDPB0`, with the word popped and `x` in `M-1`.
4. `s` = 0: pop the byte specifier and the new byte; `t` is `DTP-FIX`
   with pointer bits 0-24 of `x`, a character word included
   (`XDPB-ZERO`).
5. `s` above 24: trap 7133 `ARGTYP FIXNUM-FIELD PP 0 XDPB0`, state as in
   step 3.
6. Pop the byte specifier. `p + s` above 32: the microcode takes its
   bignum path (`XDPB2A`, uc-fctns 1479); the runtime stops (13.9).
7. Pop the new byte. `r` is `x` with bits `p` to `p + s - 1` replaced by
   the new byte's pointer bits 0 to `s - 1`, in 32 bits (`ASHDPB`,
   1449-1475). If the sign of `r` (bit 31) differs from the sign of `x`,
   the microcode builds a bignum; the runtime stops (13.9). This happens
   only when the byte reaches bit 31.
8. If the word was a `DTP-CHARACTER`, `t` is `DTP-CHARACTER` with
   pointer bits 0-24 of `r`, with no range check (`XDPB1`, 1462-1464).
   Otherwise `r` goes through `RETURN-M-1`: in the fixnum range, `t` is
   `DTP-FIX` with pointer bits 0-24 of `r`; outside it, the runtime
   stops (13.9).

Three pops in every completed case.

### 13.9 Stops

Where the microcode leaves the fixnum path for a bignum or a flonum, or
halts, the runtime stops with a report. The report names the row, the
instruction's `P` and the reason:

* **`UNIMPLEMENTED`, S3.11:** an operand of the number class (13.3); an
  overflow of `+`, `-`, `*`, `/`, `1+`, `1-`, `SETE-1+`, `SETE-1-`
  (13.2, 13.4); DPB's bignum cases (13.8, steps 6-8). The report also
  gives the operands. `docs/microcode-notes/numbers-contract.md` replaces the first two
  with the bignum and flonum paths; DPB's bignum cases stay stops
  (that contract's section 1).
* **halt:** an operand of the halt class (13.3); `ND1-UNUSED`.

Neither is a guest-visible event, so the runtime chooses the state it
reports and leaves (this rule, and every row's rule that follows it,
covers a row's own stops; 3.2's limits keep 3.2's state): the state as it was when the operation began, that
is after the operand fetch of section 4 for an ND1 or ND2 instruction
(the fetch's pop done, `t` the fetched operand, `pc` past the
instruction) and the state at the
instruction's start, `pc` past it, for a misc instruction. Nothing the
operation would pop has been popped, and nothing has been pushed or
stored. These are the stops before an operation allocates; the overflow
and number-class paths of the numbers contract allocate (its section
9.2).

### 13.10 Worked examples

The values are invented; numbers and words are written as in section 8,
and a negative fixnum also with its value, so `FIX 177777776` (-2). The
most positive fixnum is `FIX 77777777` (2^24 - 1), the most negative
`FIX 100000000` (-2^24). NIL is `SYMBOL 400000` and T `SYMBOL 400005`.
Unless an example says otherwise, `sp` = 5010 before the instruction and
the local at 5003 (`LOCAL|0`) is the addressed operand; a misc
instruction has destination D-IGNORE.

* **N1. `+`.** The word at 5010 is `FIX 5/NEXT`, the local `FIX 3`.
  Fetch: `t` = `FIX 3`. Pop `a` (`sp` 5007); 5 + 3 = 10. Push: the word
  at 5010 = `FIX 10/NEXT`, `sp` = 5010, `t` = `FIX 10/NEXT`.
* **N2. Operand order.** `-` with `FIX 3` at 5010 and the local `FIX
  5`: 3 - 5 = -2, so `t` = `FIX 177777776/NEXT` (-2), pushed.
* **N3. Overflow by one.** `+` with `FIX 77777777` at 5010 and the local
  `FIX 1`: the sum is 2^24. Stop `UNIMPLEMENTED` (S3.11) with `sp` =
  5010, the word at 5010 still `FIX 77777777/NEXT`, `t` = `FIX 1`.
* **N4. Most negative.** `+` with `FIX 100000000` (-2^24) at 5010 and
  the local `FIX 1`: `t` = `FIX 100000001` (-2^24 + 1). With the local
  `FIX 177777777` (-1) instead, the sum is -2^24 - 1: stop as N3. `-`
  with `FIX 100000000` and `FIX 177777777`: -2^24 + 1, `FIX 100000001`.
* **N5. `*`.** `FIX 4000` times `FIX 10000` = 2^23, `FIX 40000000`.
  `FIX 10000` times `FIX 10000` = 2^24: stop. `FIX 100000000` (-2^24)
  times `FIX 1` = `FIX 100000000`; times `FIX 177777777` (-1) = 2^24:
  stop.
* **N6. `/`.** `FIX 7` by `FIX 177777776` (-2): `FIX 177777775` (-3).
  `FIX 177777771` (-7) by `FIX 2`: -3. `FIX 177777771` by `FIX
  177777776`: `FIX 3`. `FIX 100000000` by `FIX 177777777`: 2^24, stop.
* **N7. Division by zero.** `FIX 5` at 5010 by the local `FIX 0`: trap
  `DIVIDE-BY-ZERO` (12732) with `sp` = 5007, `t` = `FIX 0`.
* **N8. Logic.** `LOGAND` of `FIX 177777770` (-10 octal) and `FIX 17`:
  `FIX 10`. `LOGXOR` of `FIX 177777777` and `FIX 1`: `FIX 177777776`.
  `LOGIOR` of `FIX 100000000` and `FIX 77777777`: `FIX 177777777` (-1).
* **N9. Comparison.** `<` with `FIX 100000000` at 5010 and the local
  `FIX 77777777`: `t` = T (`SYMBOL 400005`), `sp` = 5007, nothing
  pushed. `>` with the same operands: `t` = NIL. `=` with `CHARACTER
  101` at 5010 and the local `FIX 101`: `t` = T.
* **N10. Wrong type, first operand.** `+` with `SYMBOL 400000` at 5010
  and the local `FIX 3`: trap 13717 `ARGTYP NUMBER PP 0 QIADD`; `sp` =
  5010, `t` = `FIX 3`.
* **N11. Wrong type, second operand.** `+` with `FIX 5` at 5010 and the
  local `LIST 123456`: trap 13721 `ARGTYP NUMBER M-T 1 QIADD0`; `sp` =
  5007, `M-1` = 5, `t` = `LIST 123456`. If the error handler proceeds
  with `FIX 2` in `t`, the routine continues at `QIADD0`: `t` = `FIX
  7/NEXT`, pushed at 5010.
* **N12. Flonum.** `+` with `FIX 5` at 5010 and the local `SMALL-FLONUM
  ...` (any pointer): stop `UNIMPLEMENTED` (S3.11), state as N3.
* **N13. Halt.** `+` with `NULL 300077` at 5010: stop (halt class);
  state as N3.
* **N14. `SETE-1+`.** `SETE-1+ LOCAL|0` with the local `FIX
  77777776/NEXT`: fetch `t` = `FIX 77777776`; push it (5011), pop it,
  `t` = `FIX 77777777`; store: the word at 5003 = `FIX 77777777` (CDR
  code 0); `sp` = 5010. Run again: 2^24, stop with the local unchanged.
* **N15. `PLUSP`, D-PDL.** The word at 5010 is `FIX 0/NEXT`: pop it,
  `t` = NIL, push: the word at 5010 = `SYMBOL 400000/NEXT`, `sp` = 5010.
* **N16. `INTERNAL-<`, D-IGNORE.** The word at 5007 is `FIX 3`, at 5010
  `FIX 4`: `t` = T, `sp` = 5006.
* **N17. LDB.** The byte specifier `FIX 1404` (`p` = 14 octal, `s` = 4)
  at 5007, the word `FIX 123456` at 5010: bits 12-15 decimal of 123456
  octal, `t` = `FIX 12`, `sp` = 5006. With the word `FIX 177777770`
  (-10 octal) and the byte specifier `FIX 777704` (`p` = 7777 octal):
  `t` = `FIX 17`. With the byte specifier `FIX 3030` (`p` = 30, `s` =
  30, both octal) and the word `FIX 177777777`: `t` = `FIX 77777777`.
  With `FIX 0031` (`s` = 31 octal, 25 decimal): trap 6744 with `sp` =
  5007.
* **N18. DPB.** The new byte `FIX 5` at 5006, the byte specifier `FIX
  0303` (`p` = 3, `s` = 3) at 5007, the word `FIX 0` at 5010: `t` = `FIX
  50`, `sp` = 5005. With the word `CHARACTER 101` and the byte specifier
  `FIX 0003`, the new byte `FIX 7`: `t` = `CHARACTER 107`. With the byte
  specifier `FIX 3001` (`p` = 30 octal, `s` = 1), the new byte `FIX 1`
  and the word `FIX 0`: `r` = 2^24, stop.

### 13.11 Unverified points

* **AU1. Fixnum width.** `word.dl` derives 25 bits and marks the value
  for E1 (`MOST-POSITIVE-FIXNUM` and `MOST-NEGATIVE-FIXNUM` in the booted
  world). Every range in this section follows it. If E1 disagrees, the
  table changes and the rules here follow it unchanged.
* **AU2. Division with negative operands.** The truncation rule rests on
  reading `DIV` and the comment at its end: the divide steps run on the
  dividend's magnitude and the divisor as it is, and the quotient is
  negated when the signs differ. The CADR's divide-step hardware is not
  in the release's Lisp sources. Experiment: a fixture FEF with `/` on
  each sign pair, `-2^24 / -1` and `x / 0` run in the reference, the
  results compared bit for bit. Default: truncation toward zero. The
  product of `*` rests the same way on the multiply-step hardware
  (`MPY` states only that it leaves the correct high half); the same
  fixture runs `*` on each sign pair and at the -2^24 and 2^24 - 1
  boundaries. Default: the exact signed product.
* **AU3. The divide-by-zero condition.** The trap fires when the
  hardware's first divide step overflows; with a dividend below 2^25 in
  magnitude that is read as `y` = 0 only. The fixture of AU2 checks it
  with the largest dividends and divisors of both signs. Default: trap
  exactly when `y` = 0.
* **AU4. The registers at a second-operand trap.** The restarts at
  `QIADD0` and the like need `M-1` to hold the first operand's value
  after the error handler has run; the state contract leaves `M-1`
  provisional (`docs/state-contract.md` M 22-25, X4, D2). Experiment: a
  reference fixture with `+` on `FIX 5` and a symbol, proceeding with a
  fixnum; compare the result and the saved `SG-AC-1`. Default: the
  runtime saves the value as 13.5 says.
* **AU5. `SETE-1+` into a local.** Section 5 stores the whole word `t`
  into a LOCAL or ARG slot, so the slot's CDR code becomes 0 (13.6). The
  lockstep compares the slot after the S0.11 run's `SETE-1+` and
  `SETE-1-` instructions (5089 and 26287 decimal executions); if the
  reference keeps the CDR code, section 5's LOCAL store changes, not
  this section.
* **AU6. Traps and stops not exercised.** The S0.11 trace has no
  argument-type trap, a division by zero, an overflow or a character
  operand of these rows; these paths rest on the microcode. The boundary
  fixtures of S3.11 cover the overflows; a fixture with one wrong-type
  operand per row in 13.5 covers the traps.

### 13.12 Catalog rows

`profiles/100/catalog/contracts.json` gives the 23 rows of 13.1 with
this section as their contract. The misc rows of the same family that
are not among them are section 16 (`*MAX`, `*MIN`, `ABS`, `MINUS`) or
section 18 part A (`\`, `ASH`, `LSH`, `%LOGLDB`, `%LOGDPB`, `*BOOLE`
and the misc `*LOGAND` to `*LOGIOR`); `*PLUS` to `*QUO` and `%DIV` are
`docs/microcode-notes/numbers-contract.md`.

## 14. Calls and returns (S2.7)

This section gives the call protocol of design.md section 5.3 for a FEF
callee: how CALL and CALL0 open a call block, how the last argument
activates it, how a FEF is entered through its fast argument option or
its argument descriptor list (ADL), and how a frame returns and delivers
its value. It defines the three operations of design 5.3:

```c
bool lm_call_open(lm_t *vm, lm_q_t fn, uint32_t dest);  /* 14.2 */
bool lm_call_activate(lm_t *vm);                         /* 14.4 */
bool lm_return(lm_t *vm);                                /* 14.8 */
```

Each returns false after a trap or stop; design 7 gives the
interpreter's spelling. `lm_return` returns the value in `t`; the
contracts write `lm_return(vm, x)` for "`t` := `x`, then return".

Other callee types, catch and unwind, multiple values, stack-group
returns and special-variable binding belong to other packages; this
section names the exact point where each is detected and what the
runtime does there until its package defines it (14.11).

The four words of a call block, relative to the frame pointer `f` (the
address of the function word), with the fields this section uses
(`frame.json` `call_block` and `state_fields`; bit position and size in
decimal):

| Address | Word | Fields |
|---|---|---|
| `f - 3` | `%LP-CALL-STATE` | `%%LP-CLS-DELTA-TO-ACTIVE-BLOCK` (0, 8), `%%LP-CLS-DELTA-TO-OPEN-BLOCK` (8, 8), `%%LP-CLS-DESTINATION` (16, 4), `%%LP-CLS-ADI-PRESENT` (20, 1), `%%LP-CLS-TRAP-ON-EXIT` (22, 1), `%%LP-CLS-SELF-MAP-PROVIDED` (23, 1) |
| `f - 2` | `%LP-EXIT-STATE` | `%%LP-EXS-EXIT-PC` (0, 15), `%%LP-EXS-BINDING-BLOCK-PUSHED`, also named `%%LP-EXS-PC-STATUS` (16, 1), `%%LP-EXS-MICRO-STACK-SAVED` (17, 1) |
| `f - 1` | `%LP-ENTRY-STATE` | `%%LP-ENS-MACRO-LOCAL-BLOCK-ORIGIN` (0, 8), `%%LP-ENS-NUM-ARGS-SUPPLIED` (8, 6), `%%LP-ENS-NUM-ARGS-AND-UNSAFE-FLAG` (8, 8), `%%LP-ENS-ENVIRONMENT-POINTER-POINTS-HERE` (14, 1), `%%LP-ENS-UNSAFE-REST-ARG` (15, 1), `%%LP-ENS-LCTYP` (16, 1) |
| `f` | `%LP-FEF` | the function, a whole word |

The arguments are at `f + 1` on. FEF words and fields are `strata/fef.dl`
`fef_code` of section `fef_header_words` and `fef_constant` of lists
`fef_header_fields`, `fef_header_word_fields`, `fef_argument_descriptor`
and `fef_adl_fields`. `M-FLAGS` is the Lisp-visible word `%MODE-FLAGS`
(`strata/ucode.dl` `m_memory_variables`; fields
`frame.json` `m_flags_fields`): bit 0 is `M-QBBFL`, the current frame's
binding-block-open bit, and bit 20 is `M-TRAP-ON-CALLS`. A word written
"`FIX n`" is data type `DTP-FIX`, pointer `n`, CDR code 0. `NIL` is the
word `A-V-NIL` (section 12.2). Error-table entries are `strata/ucode.dl`
`error_table` entries, by address in octal.

### 14.1 Rows

| Row | Executed (S0.11, boot and Listener, decimal) | Operation |
|---|---|---|
| `QICALL CALL` | 1785301 | fetch the function, open a call block (14.2) |
| `QICAL0 CALL0` | 2795842 | fetch the function, open a call block, activate it with no arguments (14.2, 14.4) |

With the D-LAST and D-RETURN deliveries of every row (sections 6.4 to
6.6) these are the entry points of this section. No misc row is
specified here: `%RETURN-2`, `%RETURN-3`, `%RETURN-N`, `RETURN-LIST`
and `RETURN-NEXT-VALUE` return multiple values, and the `%CATCH-OPEN`
and `%CALL-MULT-VALUE` families open blocks with ADI
(`docs/microcode-notes/nonlocal-contract.md`); `%OPEN-CALL-BLOCK`,
`%ACTIVATE-OPEN-CALL-BLOCK` and the `%FEXPR-CALL` family open blocks
with a call type that this section stops on (14.11, CQ2; section 21.3
gives the first two). Each reaches
`lm_call_activate` and `lm_return` as given here.

### 14.2 CALL and CALL0: opening a call block

`QICAL0`, `QICALL`, `CBM` (uc-macrocode 459-484).

1. **Fetch.** The function is fetched by section 4 (`QADCM1` for CALL,
   `QADCM5` for CALL0; the same routines): `t` := its typed pointer,
   after any pop of a PDL-POP operand. A trap here leaves the state as
   section 4 says; no block is opened.
2. **Open:** `lm_call_open(vm, t, dest)`, with `dest` the instruction's
   destination field, 0 to 3. Let `z` = `sp + 4`, the address the
   function word will occupy.
   * `do` := `z - ipmark` and `da` := `z - ap`. Each must be below 400,
     since it is stored in an 8-bit field; otherwise the runtime stops
     with a report (14.13, CU3).
   * Push four words with section 6.3's raw push and its PDL bound
     (the function word whole as given: CALL and CALL0 give the
     fetched typed pointer, CDR code 0; the multiple-value openers of
     `docs/microcode-notes/nonlocal-contract.md` 4.3 and 4.4 give the popped word with
     its CDR code): the call state, `FIX` with `dest` in `%%LP-CLS-DESTINATION`, `do` in
     `%%LP-CLS-DELTA-TO-OPEN-BLOCK`, `da` in
     `%%LP-CLS-DELTA-TO-ACTIVE-BLOCK` and every other bit 0; the exit
     state `FIX 0`; the entry state `FIX 0`; the function word.
   * `ipmark` := `z`, which is now `sp`.
3. CALL ends here; `t` keeps the function. CALL0 then activates the
   block with no arguments (14.4): `QICAL0` opens the block and goes
   straight to the activation `QMRCL` (uc-macrocode 460-462).

`dest` is where the call's value goes when the callee returns (14.8
step 10); it is not delivered at the instruction (section 2, `form`).
The CADR keeps `ipmark` as a 10-bit PDL-buffer index and computes the
deltas from it (uc-macrocode 467-474, 484); the runtime keeps virtual
addresses, which give the same deltas while they fit the field.

### 14.3 Arguments

Each argument but the last is pushed with D-NEXT (code 1, section 6.3):
its typed pointer with `CDR-NEXT`. The last is pushed with D-LAST (code
3, section 6.5) with `CDR-NIL`, which then calls `lm_call_activate`. The
words from `ipmark + 1` to `sp` are the arguments; their CDR codes make
them a list, into which a rest argument points (14.5, 14.6). An argument
may itself contain complete calls: each opens its own block, recording
the enclosing open block in its `do`, and its return restores `ipmark`
to that block (14.8 step 7).

### 14.4 Activation

`lm_call_activate(vm)`: `QMRCL` (uc-macrocode 803-809) and the dispatch
`D-QMRCL` (uc-parameters 1477-1509).

1. `r` := `sp - ipmark`, the number of arguments; `s` := `ipmark`, the
   new frame; `fn` := the word at `s`, read raw, a whole word.
2. Dispatch on the data type of `fn`:
   * `DTP-FEF-POINTER`: go on with step 3.
   * `DTP-SYMBOL`, `DTP-U-ENTRY`, `DTP-LIST`, `DTP-LOCATIVE`,
     `DTP-ARRAY-POINTER`, `DTP-STACK-GROUP`, `DTP-CLOSURE`,
     `DTP-STACK-CLOSURE`, `DTP-SELECT-METHOD`, `DTP-INSTANCE`,
     `DTP-ENTITY`, `DTP-FIX`, `DTP-EXTENDED-NUMBER`,
     `DTP-SMALL-FLONUM`, `DTP-CHARACTER`: the target of
     docs/microcode-notes/callee-contract.md section 1.1, which runs this step 3 where
     its table says and reaches step 4 when the function word becomes a
     FEF. (The microcode's targets: the function cell
     of a symbol `QMRCL1`, a microcode entry `QME1`, the interpreter
     `INTP1`, `QARYR`, `SG-CALL`, `QCLS`, `CALL-SELECT-METHOD`,
     `CALL-INSTANCE`, `CALL-ENTITY`, `NUMBER-CALLED-AS-FUNCTION`.)
   * Every other data type, and the unused codes: the microcode halts
     (`ILLOP`); the runtime stops with a report.

   The halting stop is taken before step 3 changes anything, so the
   state is as the D-LAST push or CALL0's open left it. On the CADR the
   dispatch runs the leave of step 3 for every type whose entry does not
   inhibit it (all but `DTP-SYMBOL`, `DTP-ARRAY-POINTER` and the forward
   types; the other halting types run it too, without effect, since
   they halt); the callee contract's table follows the same rule.
3. **Leave the caller** (`QLLV`, uc-call-return 582-602).
   * `TAIL-RECURSION-FLAG` (`A-TAIL-RECURSION`, A 107,
     `A-MEMORY-LOCATION-NAMES`, `sys/cold/qcom.lisp` 1019) must be `NIL`. Otherwise the CADR may reuse
     the caller's frame (`QLLV-TAIL-REC`, 603-673); the runtime stops
     `UNIMPLEMENTED` with a report (14.13, CU4).
   * The caller's exit state at `ap - 2`: bits 0-14 := `x`, the return
     PC counted from the word at `ap` (`%LP-FEF`), not from `fef`: `x` =
     `pc + 2 * (pointer(fef) - pointer(word at ap))`, with `pc` the
     halfword index of the instruction after the one that activates the
     call. The two FEF words are equal unless the guest stored into its
     own `%LP-FEF` slot (`docs/state-contract.md` section 2), and then
     the return rebuilds the same byte address from the word at `ap`.
     Bit 16 := `M-QBBFL`; bits 15 and 17-31 unchanged. `x` must lie in 0
     to 2^15 - 1 to fit the field; the runtime stops with a report
     otherwise.
   * `M-QBBFL` := 0; the other bits of `M-FLAGS` are unchanged.
4. **Enter the FEF** (`QLENTR`, uc-call-return 2143-2170).
   * If bit 2 (`%%METER-FUNCTION-ENTRY-EXIT-ENABLE`, `sys/cold/qcom.lisp`
     1395) of `%METER-MICRO-ENABLES` is set, the CADR records a meter
     event; the runtime stops as open decision D3 of the state contract
     says.
   * `ap` := `s`.
   * Open the FEF with the FEF decoder (`lm_fef_open`, design 5.2) at
     `pointer(fn)`; a refusal stops with its report. `h` := the header
     word, read raw (the microcode reads it without a transport
     dispatch); `j` := `%%FEFH-PC` of `h`, the start PC.
   * If `%%FEFH-GET-SELF-MAPPING-TABLE` is set in `h` and
     `%%LP-CLS-SELF-MAP-PROVIDED` is clear in the call state at `ap - 3`,
     the CADR binds `SELF-MAPPING-TABLE` for a method
     (`QLENTR-GET-SELF-MAPPING-TABLE`); the runtime stops
     `UNIMPLEMENTED` naming S3.5 (instances) and S2.8.
   * The error flags `e` := 0 (`M-ERROR-SUBSTATUS`: bit 0 too few
     arguments, bit 1 too many; `frame.json` `error_substatus_fields`).
   * If `%%FEFH-FAST-ARG` is set in `h`, enter by 14.5, otherwise by the
     ADL, 14.6. Both end in 14.7.

### 14.5 Entry by the fast argument option

`QLENTR-NOT-METHOD` to `QFL1A`, `QLFOA1` to `QLFSA2` (uc-call-return
2164-2197, 2224-2261). `w` := the word `%FEFHI-FAST-ARG-OPT` of the FEF,
read raw (`strata/fef.dl` `fef_fast_option`); `max` :=
`%%FEFHI-FSO-MAX-ARGS` and `min` := `%%FEFHI-FSO-MIN-ARGS` of `w`;
`nloc` := `%%FEFHI-MS-LOCAL-BLOCK-LENGTH` of the word `%FEFHI-MISC`,
read raw. `count` is `r mod 100`: the microcode deposits `r` into the
6-bit `%%LP-ENS-NUM-ARGS-SUPPLIED`.

**No rest argument** (`%%ARG-DESC-QUOTED-REST` and
`%%ARG-DESC-EVALED-REST` both clear in `w`):

1. The entry state at `ap - 1` := `FIX` with local block origin `max +
   1` and `count` arguments, every other bit 0. `%%LP-ENS-LCTYP` is not
   consulted on this path.
2. If `r` differs from `max`: `min > r` sets the too-few flag and `max <
   r` the too-many flag; when `max > r`, push `max - r` NILs (the
   missing optional arguments, and before the trap of 14.7 any missing
   required ones).
3. Push `nloc` NILs: the local block.
4. If `%%FEFH-SV-BIND` is set in `h`, S2.8 binds the frame's special
   arguments and locals (`FRMBN1`, 2704; 14.10).

With too many arguments the local block origin `max + 1` lies among the
supplied arguments, as on the CADR; the trap of 14.7 follows.

**Rest argument** (either rest bit set in `w`):

1. If `%%LP-ENS-LCTYP` of the entry state at `ap - 1` is set (a lexpr
   or fexpr call, `QLFRA1`), stop `UNIMPLEMENTED` (14.11).
2. `min > r` sets the too-few flag. Then:
   * `r <= max`: push `max - r + 1` NILs (the missing optional arguments
     and an empty rest argument); the local block offset `o` := `max +
     1`; the unsafe bit is 0.
   * `r > max` (`QLFSA2`): push the word `DTP-LIST`, pointer `ap + max +
     1`, CDR code 0: the list of the arguments past `max`, ended by the
     last argument's `CDR-NIL`. `o` := `r + 1`; the unsafe bit
     (`%%LP-ENS-UNSAFE-REST-ARG`) is 1.
3. The entry state at `ap - 1` := `FIX` with local block origin `o &
   377` (the field's 8 bits; 14.13, CU5), `count` arguments and the
   unsafe bit, every other bit 0.
4. Push `nloc - 1` NILs: the rest argument is the first local and is
   already pushed, so a FEF with a rest argument is expected to count
   it in `nloc` (14.13, CU7). For `nloc` = 0 the microcode's count loop
   would push one NIL and leave `M-T` at -2; the runtime stops with a
   report instead.
5. As step 4 of the first case.

After either case `t` is the word 0, all 32 bits zero: the microcode
counts the local pushes down in `M-T`, and the count ends at zero
(14.13, CU1).

### 14.6 Entry by the ADL

`QRENT` to `QBD2` (uc-call-return 2387-2626); the dispatch tables are
`strata/fef.dl` `fef_adl_dispatch`. The walk keeps these cursors:

* `d` := `ap + 1`, the next argument or local slot;
* `i` := `pointer(fn)` plus `%%FEFHI-MS-ARG-DESC-ORG` of the word
  `%FEFHI-MISC` (read raw), the next ADL word;
* `n` := `%%FEFHI-MS-BIND-DESC-LENGTH` of the same word, the entries
  left;
* `left` := `r`, the arguments not yet matched;
* `v` := `fn` with `%FEFHI-SPECIAL-VALUE-CELL-PNTRS` (6) added to its
  pointer field, the next special value cell slot (`M-T`);
* `l` := unset, the local block;
* `j` from 14.4, the start PC; `unsafe` := 0.

If `%%LP-ENS-LCTYP` of the entry state at `ap - 1` is set, stop
`UNIMPLEMENTED` (14.11). Every ADL word is read raw (the microcode
reads it with no transport dispatch) unless a step says otherwise. For
an entry word `q`: `syntax` is its `%%FEF-ARG-SYNTAX`, `init` its
`%%FEF-INIT-OPTION`, `special` its `%%FEF-SPECIAL-BIT`.

* **Read an entry:** `q` := the word at `i`; `n` := `n - 1`; if
  `%%FEF-NAME-PRESENT` is set in `q`, `i` := `i + 1`. The step that
  handles the entry then advances `i` past the entry's last word.
* **Locate the local block:** if `l` is unset, `l` := `d` and `sp` :=
  `d - 1` (`QLLOCB`, 2502-2505). The `sp` assignment never changes
  `sp`: on every path below `sp` already equals `d - 1` there.
  Afterwards `d` may lag one slot behind `sp + 1` (after a rest
  argument in phase A); nothing reads `d` once `l` is set.
* **Push** `x`: a raw push of the whole word `x` with section 6.3's
  bound.
* **Typed reads** (the init options below that say so) can meet a
  `TRANS-TRAP` in the middle of the walk, after `ap` has moved and
  slots have been pushed, with the cursors held only in microcode
  registers. The runtime stops `UNIMPLEMENTED` with a report there
  instead of trapping (14.13, CU8).
* ***Binds*** marks where the microcode binds a `special` entry to the
  slot just matched or pushed (`QBSPCL`, `QBLSPCL`): S2.8's (14.10).
  When `special` is clear it does nothing.

**Phase A, while `left > 0`** (`QBINDL`, `QBNDL1`, 2405-2415):

* If `n` = 0 (`QBTMA1`): too many arguments. Set the too-many flag; `d`
  := `d + left`; go to the end.
* Read an entry and dispatch on `syntax` (table `QREDT1`):
  * `FEF-ARG-REQ` (`QBRQA`): *binds*; then `d` := `d + 1`, `i` := `i +
    1`, `left` := `left - 1`.
  * `FEF-ARG-OPT` (`QBROP1`, table `QBOPNP`), by `init`:
    `FEF-INI-NONE`, `FEF-INI-NIL`, `FEF-INI-COMP-C`, `FEF-INI-SELF`: as
    `FEF-ARG-REQ`. `FEF-INI-PNTR`, `FEF-INI-C-PNTR`, `FEF-INI-EFF-ADR`
    (`QBOSP`): `i` := `i + 1`, past the init word, then as
    `FEF-ARG-REQ`. `FEF-INI-OPT-SA` (`QBOASA`): `i` := `i + 1`; `j` :=
    the pointer field of the word at `i`, the argument's alternate start;
    then as `FEF-ARG-REQ`. `init` 10 to 17: stop with a report
    (`adl_dispatch` marks it unverified).
  * `FEF-ARG-REST` (`QBRA`): `x` := the word `DTP-LIST`, pointer `d`,
    CDR code 0; `d` := `d + left`; locate the local block, which is the
    slot after the last argument; push `x`; `unsafe` := 1; *binds*; `i`
    := `i + 1`; go to phase B. (`left` is not changed; phase B does not
    read it.)
  * `FEF-ARG-AUX`, `FEF-ARG-FREE`, `FEF-ARG-INTERNAL`,
    `FEF-ARG-INTERNAL-AUX` (`QBTMA2`): too many arguments. Set the
    too-many flag; `d` := `d + left`; handle this entry as phase B does,
    without reading it again; continue with phase B.
  * Syntax 7: the microcode halts; stop with a report.

**Phase B, while `n > 0`** (`QBD1`, `QBD2A`, table `QBDT2`): read an
entry; by `syntax`:

* `FEF-ARG-REQ` (`QBTFA1`): set the too-few flag; push `NIL`; *binds*;
  `d` := `d + 1`; `i` := `i + 1`.
* `FEF-ARG-OPT` (`QBOPT1`): if `l` is set, the microcode halts (an
  optional argument after the local block): stop with a report.
  Otherwise initialize by `init` (below).
* `FEF-ARG-REST` (`QBRA1`): locate the local block; push `NIL`, an
  empty rest argument; *binds*; `d` := `d + 1`; `i` := `i + 1`.
* `FEF-ARG-AUX` (`QBDAUX`): locate the local block; initialize by
  `init` (below).
* `FEF-ARG-FREE` (`QBDFRE`): if `special`, `v` := `v + 1`; `i` := `i +
  1`. Nothing is pushed.
* `FEF-ARG-INTERNAL`, `FEF-ARG-INTERNAL-AUX` (`QBDINT`): if `special`,
  `v` := `v + 1` and `i` := `i + 1`, nothing pushed. Otherwise locate
  the local block, push `NIL`, `d` := `d + 1`, `i` := `i + 1`.
* Syntax 7: stop with a report (halt).

**Initialize without an argument** (`QBOPT4`, table `QBOPTT`), for an
optional argument not supplied and an auxiliary variable. Push the value
the table gives, then *binds*, `d` := `d + 1`, `i` := `i + 1`:

| `init` | Handler | Value pushed |
|---|---|---|
| `FEF-INI-NONE`, `FEF-INI-COMP-C`, `FEF-INI-SELF` | `QBOPT3` | `NIL` when `special` is clear (compiled code sets the value). When set, the special's current value is read from its value cell without trapping on `DTP-NULL` and pushed, the special is bound to it (S2.8, 14.10), and the slot is then overwritten with `NIL` (uc-call-return 2546-2564): the slot ends as `NIL` |
| `FEF-INI-NIL` | `QBOPT2` | `NIL` |
| `FEF-INI-PNTR` | `QBOPNR` | `i` := `i + 1`; the word at `i` by a typed read (`TRANSPORT`, section 1) |
| `FEF-INI-C-PNTR` | `QBOCPT` | `i` := `i + 1`; `p` := the word at `i` by a typed read; then the word at `pointer(p)` by a typed read |
| `FEF-INI-OPT-SA` | `QBOPT5` | `i` := `i + 1`, past the alternate start, which is not taken; then as `FEF-INI-NONE` |
| `FEF-INI-EFF-ADR` | `QBOEFF` | `i` := `i + 1`; `a` := the word at `i`, read raw; by bits 6-8 of `a` (table `QBOFDT`, uc-parameters 1749-1757): 0-3, the word at `pointer(fn) + (a & 377)` by a typed read (`QBFE` takes 8 bits, not an operand's 9); 4, the word at the constants origin (section 4.2) plus `a & 77`, typed read; 5, the word at `l + (a & 77)`, raw (the microcode halts if `l` is unset: stop with a report); 6, the word at `ap + 1 + (a & 77)`, raw; registers 5 and 6 are LOCAL and ARG reads under section 1's bound, so an address above `sp` stops with a report (14.9); 7, the microcode halts: stop with a report |
| 10 to 17 | | stop with a report (`adl_dispatch`, unverified) |

**The end** (`QBD2`, 2616-2626): locate the local block. The entry state
at `ap - 1` := `FIX` with local block origin `(l - ap) & 377` and
`%%LP-ENS-NUM-ARGS-AND-UNSAFE-FLAG` := `(r | 200 * unsafe) & 377`, every
other bit 0. (A count above 77 spills into bits 6 and 7, as on the CADR,
whose comment at `QBD2` assumes it does not; 14.13, CU5.) `t` := `v`:
the function word with its pointer advanced past the special value cell
slots the walk consumed (14.13, CU1). The ADL path does not read
`%%FEFHI-MS-LOCAL-BLOCK-LENGTH`: its locals are the entries that push.

### 14.7 Finishing the entry

`QLENX`, `QLEERR` (uc-call-return 2198-2207).

1. `fef` := `fn`, the whole word at `s`, CDR code included (a function
   cell's word keeps its own, callee contract section 2), so `fef` is
   the word at `ap` (state contract section 2 at tag macro-interpreter); `pc` := `j`. The
   callee's entry points are therefore the header's start PC and the
   alternate start of each `FEF-INI-OPT-SA` optional argument; when
   several such arguments are supplied, the last one's start wins.
2. If `M-TRAP-ON-CALLS` is set: trap `CALL-TRAP` (error table 676,
   `QMRCL-TRAP`, uc-macrocode 811-819) with the frame entered; the
   proceed continues at step 3. The error flags `e` survive the trap:
   the microcode saves and restores them around it (815-819), and the
   continuation carries them, since `e` is not machine state.
3. `ipmark` := `ap`: no call block is open in the new frame.
4. If `e` = 0 the activation is complete. Otherwise push `FIX e` and
   trap `FUNCTION-ENTRY` (error table 3213), from which the error
   handler reads the flags (`QLEERR`; the microcode notes that the
   handler knows this entry specially). The microcode has no restart
   after it.

After a complete entry `sp` is the last local, `ap` and `ipmark` are the
new frame, and `t` is as 14.5 or 14.6 left it.

### 14.8 Return

`lm_return(vm, t)`: `QMDDR`, `QMEX1A`, `QIMOVE-EXIT` (uc-call-return
756-806). It is reached from D-RETURN (sections 6.4 and 6.6) and from a
return whose own destination is D-RETURN (step 10).

1. If `ap` differs from `ipmark`, call blocks are still open in the
   frame (a `*CATCH` block among them), and the CADR unwinds them
   (`QMDDR-THROW`, 1482): `lm_return_open(vm, t)`
   (`docs/microcode-notes/nonlocal-contract.md` 8.1), which runs any unwind-protect
   cleanups open in the frame and continues this return at step 2.
2. `c` := the call state at `ap - 3`, read raw.
3. If `%%LP-CLS-TRAP-ON-EXIT` is set in `c`: trap `EXIT-TRAP` (error
   table 1616, `QMEX1-TRAP`, 842-847) with nothing changed since step 1
   (step 1 has already unwound the open blocks); the proceed continues
   at step 4.
4. If `M-QBBFL` is set, `lm_unbind_block(vm)` pops the frame's binding
   block (`BBLKP`, 2721; 14.10, section 15.9); `t` is preserved.
5. If the data type of `t` is `DTP-STACK-CLOSURE`, the CADR copies the
   closure out of the frame (`STACK-CLOSURE-RETURN-TRAP`, 827), which
   allocates; if `%%LP-ENS-ENVIRONMENT-POINTER-POINTS-HERE` is set in
   the entry state at `ap - 1`, it copies the frame's closure vector
   (`QMEX1-COPY`). Either stops `UNIMPLEMENTED` naming the stack-closure
   copy (callee contract 4.2, TODO.md).
6. If `%%LP-CLS-ADI-PRESENT` is set in `c`, the CADR stores the value
   into the multiple-value ADI and flushes the ADI (`QRAD1`, 938):
   `lm_return_adi(vm)` (`docs/microcode-notes/nonlocal-contract.md` 8.2), which leaves
   `sp` below the ADI. Otherwise `sp` := `ap - 4`.
7. `do` := `%%LP-CLS-DELTA-TO-OPEN-BLOCK` and `da` :=
   `%%LP-CLS-DELTA-TO-ACTIVE-BLOCK` of `c`. If `do` = 0 the frame is the
   stack group's first (`QMXSG`, 921): stop `UNIMPLEMENTED` naming S3.7.
   Otherwise `ipmark` := `ap - do` and `ap` := `ap - da`, both from the
   old `ap`. The call state is guest-writable, so the runtime checks
   the result: the new `ap` at or above the regular PDL's origin plus 3
   and below the old `ap`, and the new `ipmark` between the new `ap` and
   `sp` inclusive; otherwise it stops with a report. (The CADR would
   follow any delta around its PDL buffer.)
8. If function metering is enabled (14.4 step 4), stop as D3 says.
9. Restore the caller. `M-QBBFL` := bit 16 of the exit state at `ap -
   2`; the other `M-FLAGS` bits are unchanged. If
   `%%LP-EXS-MICRO-STACK-SAVED` is set there, the caller waits in a
   microcode continuation (`QMMPOP`, 907; design 5.4, evidence E7): stop
   `UNIMPLEMENTED` naming S3.5 and S3.7. The word at `ap` must be a
   `DTP-FEF-POINTER` that the FEF decoder accepts (`lm_fef_open`, as in
   14.4 step 4); the slot is guest-writable, and the runtime stops with
   a report otherwise. Then `fef` := the word at `ap` and `pc` :=
   `%%LP-EXS-EXIT-PC` of the exit state.
10. Deliver `t` by `%%LP-CLS-DESTINATION` of `c` (`QMDTBD`,
    uc-parameters 1340-1349):

| Code | Name | Delivery |
|---|---|---|
| 0 | `D-IGNORE` | none; the value stays in `t` |
| 1 | `D-PDL` | push the typed pointer of `t` with `CDR-NEXT` (section 6.3) |
| 2 | `D-RETURN` | return again, from the caller's frame: `lm_return(vm, t)` from step 1 |
| 3 | `D-LAST` | push with `CDR-NIL` and activate the block at the restored `ipmark` (section 6.5, 14.4) |
| 4 | `D-MICRO` | the value goes back to the microcode that called the frame: stop `UNIMPLEMENTED` naming S3.5. (Every caller with a saved micro-stack has already stopped at step 9; on the CADR code 4 without one acts as code 0, so this stop is a deliberate divergence on a corrupted call state) |
| 5-7 | | the microcode halts (`ILLOP`): stop with a report |
| 10-17 | | the 4-bit field indexes past the 8-entry table: stop with a report |

A return to code 2 repeats the sequence for the caller, and so on up the
chain, all within the one instruction. The return leaves `t` unchanged,
except through a code-3 activation, which sets it as 14.5 or 14.6 says.

**The CDR code bits of `t`.** `lm_return` takes `t` as it is and does
not mask it. The microcode's comment at `QMDDR` asks for the bits above
the typed pointer to be zero (756), but no step of a return reads them
as data. Step 5 reads only the data type. The offer to a multiple-value
receiver in step 6 stores the typed pointer (`docs/microcode-notes/nonlocal-contract.md`
6.3 step 4, 6.4). The unwind of step 1 carries `t` unchanged to step 2
when no unwind-protect is open in the frame (8.1, 9.4 step 1); through a
cleanup the value comes back as its typed pointer (9.5 step 8, 10.3 step
1). Codes 1 and 3 replace the CDR code when they push, and after code 0
`t` keeps them, as the CADR's `M-T` does, where the branches ignore them
(section 7). A value with `CDR-NEXT` bits, as POPPDL-n leaves after
PUSH-NUMBER and the multiple-value returns pass on whole (nonlocal
contract 7.1, 7.2, 7.5), therefore returns like any other.

### 14.9 PDL bounds

* Every push of this section (the call block, missing arguments, the
  rest argument, locals, `FIX e`, the D-PDL and D-LAST deliveries) is a
  raw write at `sp + 1` bounded as section 6.3 says: by open decision D6
  of the state contract, the runtime stops where a push's address would
  not be below `A-QLPDLH` (exclusive, state contract section 3).
* Every frame word read or written (`ap - 3` to `ap`, the word at
  `ipmark`, the arguments, and the `FEF-INI-EFF-ADR` reads of registers
  5 and 6 in 14.6) lies between the regular PDL's origin and
  `sp`, section 1's bound. Activation sets `ap` to `ipmark`, which is at
  or below `sp`, and the return's checks (14.8 step 7) keep the
  restored frame inside it.
* The deltas of 14.2 fit eight bits or the runtime stops.

### 14.10 The binding package's interface (S2.8)

The call package keeps `M-QBBFL` (`qbbfl` in section 15); the binding
package binds and unbinds through the operations of section 15.9, which
complete, trap with a continuation or stop as the interpreter's other
steps do. The four points:

1. **Leave** (14.4 step 3): the caller's `M-QBBFL` is saved in bit 16 of
   its exit state and cleared, so a callee starts with no binding block
   (15.3).
2. **Fast entry** (14.5): after the locals are pushed, if
   `%%FEFH-SV-BIND` is set, the walk of 15.9 over `%FEFHI-SV-BITMAP`
   calls `lm_bind_entry(vm, s, word at the slot)` for each special
   argument or local (`FRMBN1`), `s` starting at `pointer(fn) + 6`.
3. **ADL entry** (14.6, *binds*): for an entry with `special` set,
   `lm_bind_entry(vm, pointer(v), word in the slot just filled)`, then
   `v` := `v + 1` (`QBSPCL`, `QBLSPCL`, 2627-2703). For `FEF-ARG-FREE`
   and the special `FEF-ARG-INTERNAL` forms, `v` advances without a call
   (14.6 phase B). The `v` left at the end is the `t` of 14.6's end.
4. **Return** (14.8 step 4): if `M-QBBFL` is set, `lm_unbind_block(vm)`,
   before the frame is popped, preserving `t`; step 9 then restores the
   caller's `M-QBBFL` from bit 16 of its exit state.

Every frame pop goes through 14.8, so no return leaves a frame's
bindings behind; the frames a throw unwinds are S3.6's, which uses
`lm_unbind_block` and `lm_unbind_to` the same way (15.9). The tail call
that `QLLV-TAIL-REC` would make is refused while `M-QBBFL` is set; this
section stops on every tail call (14.4 step 3).

### 14.11 Where other packages begin

| Detected at | Condition | Package |
|---|---|---|
| 14.4 step 2 | the callee is not a FEF | S3.5 (a halt for the `ILLOP` types); an array called with ADI stops, `docs/microcode-notes/callee-contract.md` 8 step 6 |
| 14.4 step 3 | `TAIL-RECURSION-FLAG` not `NIL` | stop; 14.13, CU4 |
| 14.4 step 4 | a method FEF needs `SELF-MAPPING-TABLE` | S3.5, S2.8 |
| 14.4 step 4, 14.8 step 8 | function metering enabled | D3 |
| 14.5, 14.6 | `%%LP-ENS-LCTYP` set (a lexpr or fexpr call, opened by `%OPEN-CALL-BLOCK` or the `%FEXPR-CALL` family) | 14.13, CQ2 |
| 14.5, 14.6 | a special argument or local | `lm_bind_entry`, section 15.9 (14.10) |
| 14.8 step 1 | call blocks open at the return | S3.6, `docs/microcode-notes/nonlocal-contract.md` 8.1 |
| 14.8 step 4 | a binding block to pop | `lm_unbind_block`, section 15.9 (14.10) |
| 14.8 step 5 | a stack closure returned, or the frame's environment copied | S3.5 |
| 14.8 step 6 | ADI present | S3.6, `docs/microcode-notes/nonlocal-contract.md` 8.2 |
| 14.8 step 7 | `do` = 0 | S3.7 |
| 14.8 step 9 | the caller's micro-stack saved | S3.5, S3.7 |
| 14.8 step 10 | destination 4 | S3.5 |

docs/microcode-notes/callee-contract.md specifies the activation (14.4 step 2), the
SELF-MAPPING-TABLE (14.4 step 4) and the fast-option lexpr (14.5) rows
of this table; the stack-closure copies, the saved micro-stack and
destination 4 remain stops.

No call or return reads `trap_ap_level`; the debug dispatch that does
(uc-macrocode 29-35) is outside this contract.

### 14.12 Worked examples

The caller in every example: `fef` = `FEF-POINTER 600000`, `ap` = 5000,
`ipmark` = 5000, `sp` = 5004; the entry state at 4777 has local block
origin 3 (locals at 5003 and 5004); the exit state at 4776 is `FIX 0`;
`M-QBBFL` = 0; the word at 5000 is `FEF-POINTER 600000`. The word at 5001 is `FIX 3`, at 5003 `FIX 7`. The
instruction shown runs at `pc` 40, so `pc` is 41 while it executes,
unless the example says otherwise. Values are invented.

**C1. CALL0, no arguments, one local.** `CALL0 D-PDL FEF|6`; the slot
reaches `G` = `FEF-POINTER 610000`, whose header has `%%FEFH-FAST-ARG`,
start PC 30, `min` = `max` = 0 and `nloc` = 1. Fetch: `t` = `G`. Open:
`z` = 5010, `do` = `da` = 10; 5005 = `FIX 204010` (destination 1, both
deltas 10), 5006 = `FIX 0`, 5007 = `FIX 0`, 5010 = `G`; `ipmark` = `sp`
= 5010. Activate: `r` = 0; 4776 = `FIX 41`; `ap` = 5010; 5007 = `FIX 1`
(origin 1, no arguments); push `NIL` at 5011. After: `sp` = 5011,
`ipmark` = 5010, `fef` = `G`, `pc` = 30, `t` = 0.

**C2. Return to D-PDL.** From C1, `G` runs `MOVE D-RETURN LOCAL|0`: `t`
= `NIL`. `ap` equals `ipmark`; `c` = `FIX 204010`; `sp` = 5004;
`ipmark` = 5010 - 10 = 5000; `ap` = 5000; `M-QBBFL` := bit 16 of `FIX
41`, 0; `fef` = `FEF-POINTER 600000`, `pc` = 41. Destination 1: 5005 =
`NIL/NEXT`, `sp` = 5005, `t` = `NIL`.

**C3. One argument, return to D-IGNORE.** `CALL D-IGNORE FEF|7` with
`H` = `FEF-POINTER 620000` (fast, `min` = `max` = 1, `nloc` = 0, start
PC 24): 5005 = `FIX 4010`, 5006 = 5007 = `FIX 0`, 5010 = `H`, `ipmark`
= 5010. `MOVE D-LAST ARG|0` at halfword 42 (so `pc` = 43): 5011 = `FIX 3/NIL`, `sp` =
5011, `r` = 1; 4776 = `FIX 43`; `ap` = 5010; 5007 = `FIX 402` (origin
2, one argument); `pc` = 24, `t` = 0. `H` runs `MOVE D-RETURN ARG|0`:
`t` = `FIX 3`; `sp` = 5004, `ipmark` = `ap` = 5000, `pc` = 43;
destination 0 pushes nothing; `t` = `FIX 3`.

**C4. An optional argument with an alternate start (ADL).** `K` =
`FEF-POINTER 630000`, no fast option, start PC 32; three ADL entries
without names: `FEF-ARG-REQ`; `FEF-ARG-OPT` with `FEF-INI-OPT-SA` and
the init word `FIX 36`; `FEF-ARG-AUX` with `FEF-INI-NIL`. Called with
two arguments at 5011 and 5012 (`r` = 2): phase A matches the required
one (`d` = 5012) and the optional one (`j` = 36, `d` = 5013, `i` past
the init word); phase B, the auxiliary: `l` = 5013, push `NIL` at 5013.
Entry state `FIX 1003` (origin 3, two arguments), `pc` = 36, `t` =
`FEF-POINTER 630006`. Called with one argument (`r` = 1): phase B meets
the optional entry with `l` unset, skips the alternate start and pushes
`NIL` at 5012; the auxiliary entry sets `l` = 5013 and pushes `NIL`
there. Entry state `FIX 403`, `pc` = 32: the code at the header's start
PC computes the optional argument's default.

**C5. A rest argument (fast option).** `L` = `FEF-POINTER 640000`,
fast, `min` = `max` = 1, `%%ARG-DESC-EVALED-REST`, `nloc` = 1, start PC
20. Called with three arguments, 5011 = `FIX 1/NEXT`, 5012 = `FIX
2/NEXT`, 5013 = `FIX 4/NIL`: `r` = 3 is above `max`, so push `LIST
5012` at 5014; entry state `FIX 101404` (unsafe, three arguments,
origin 4); no further locals; `sp` = 5014. `LOCAL|0` is the stack list
`(2 4)`. Called with one argument: push one `NIL` at 5012; entry state
`FIX 402`.

**C6. A nested call, `(F (G x))`, to D-PDL.** `CALL D-PDL FEF|10` with
`F` = `FEF-POINTER 650000` (fast, one argument, no locals): 5005 = `FIX
204010`, `F` at 5010, `ipmark` = 5010. `CALL D-LAST FEF|11` with `G` =
`FEF-POINTER 660000` (fast, one argument, no locals): `z` = 5014, `do`
= 4, `da` = 14; 5011 = `FIX 602014`, `G` at 5014, `ipmark` = 5014.
`MOVE D-LAST LOCAL|0`: 5015 = `FIX 7/NIL`; `G` is activated with `r` =
1, `ap` = 5014. `G` returns `FIX 7` by D-RETURN: `sp` = 5010, `ipmark`
= 5014 - 4 = 5010 (the block of `F`, still open), `ap` = 5014 - 14 =
5000, `fef` and `pc` the caller's; destination 3: 5011 = `FIX 7/NIL`,
`sp` = 5011, and `F` is activated with `r` = 1, `ap` = 5010. Its return
restores `ipmark` = `ap` = 5000 and pushes its value at 5005.

**C7. A recursive call to D-RETURN.** A frame of `R` = `FEF-POINTER
670000` (fast, one argument, one local) at `ap` = 5010, called from the
caller with destination 1; its argument is at 5011, its local at 5012,
`ipmark` = 5010. `R` calls itself with `CALL D-RETURN FEF|6`: `z` =
5016, `do` = `da` = 6, 5013 = `FIX 403006`, `ipmark` = 5016. The
argument's D-LAST push activates the inner frame at `ap` = 5016 and
saves `R`'s return PC in the exit state at 5006. The inner frame returns
`FIX 1`: `sp` = 5012, `ipmark` = `ap` = 5010, and destination 2 returns
again from the outer frame, whose call state at 5005 has destination 1:
`sp` = 5004, `ap` = `ipmark` = 5000, and 5005 = `FIX 1/NEXT`. Both
returns belong to the inner frame's D-RETURN instruction.
`TAIL-RECURSION-FLAG` is `NIL`, so the CADR keeps both frames, as here.

**C8. Wrong argument counts.** CALL0 of `H` (C3; one required
argument): `r` = 0 is below `min`, the too-few flag; push `NIL` at 5011;
entry state `FIX 2`; `pc` = 24; `ipmark` = 5010; push `FIX 1` at 5012
and trap `FUNCTION-ENTRY` with `sp` = 5012. `H` with two arguments at
5011 and 5012: the too-many flag; nothing pushed for arguments; entry
state `FIX 1002`; push `FIX 2` at 5013 and trap.

**C9. Destinations 4 to 7.** A returning frame whose call state holds
destination 4 stops `UNIMPLEMENTED` (S3.5) after step 9 has restored the
caller; 5, 6 or 7 stops there with a halt report.

### 14.13 Unverified points and open questions

* **CU1. `t` after an entry.** 14.5 and 14.6 give `t` as the microcode
  leaves `M-T`: 0 after the fast option, the special value cell cursor
  after the ADL. Compiled code does not test `t` before setting it, but
  the lockstep compares it. Experiment: the lockstep's first boundary
  after a fast entry and after an ADL entry. If the reference differs,
  `t` takes the reference's value; the default is as given.
* **CU2. `fef` and `pc` at a `FUNCTION-ENTRY` or `CALL-TRAP` trap.**
  14.7 sets them before either trap, since `QLENX` sets the location
  counter first. Experiment: a fixture calling a one-argument FEF with
  none, run in the reference and compared at the trap. Default as given.
* **CU3. Deltas above 377.** The CADR truncates a delta to its 8-bit
  field, which would misplace the return; the runtime stops. Experiment:
  the adapter's largest `do` and `da` over a boot and Listener session.
  If System 100 never reaches 400 the stop is never taken; default:
  stop.
* **CU4. Tail recursion.** The microcode assembles `A-TAIL-RECURSION` as
  a symbol pointer (uc-parameters 726), and the release only reads
  `TAIL-RECURSION-FLAG` (`sys/patch/system-98-16.lisp` 472). Experiment:
  read the word in the booted world and watch it over the S0.11 run.
  Default: stop when it is not `NIL`.
* **CU5. More than 77 arguments.** The entry state has six bits of
  count; 14.5 and 14.6 store what the microcode deposits. Experiment: a
  fixture passing 100 arguments to a FEF with a rest argument, in the
  reference. Default as given.
* **CU6. A FEF the decoder refuses.** The microcode enters any word a
  `DTP-FEF-POINTER` addresses; the runtime refuses a header that fails
  design 5.2's validation, and at a return a `%LP-FEF` word that is not
  one (14.8 step 9). Compiled calls are expected never to reach such a
  word. Experiment: the S1.6/E2 FEF corpus run through the decoder, and
  the lockstep over boot and Listener showing no such stop. Default:
  stop with the decoder's report.
* **CU7. A fast-option FEF with a rest argument and `nloc` = 0.** The
  fast rest path assumes the rest argument is counted among the locals.
  Experiment: the S1.8 census of FEF headers, counting fast-option FEFs
  with a rest bit and `%%FEFHI-MS-LOCAL-BLOCK-LENGTH` 0. Default: stop
  with a report (14.5).
* **CU8. Transport traps inside an ADL walk.** A `TRANS-TRAP` from an
  init option's typed read leaves the CADR in the middle of the walk.
  Experiment: a fixture FEF whose `FEF-INI-PNTR` init word is an
  unbound-marker forward, run in the reference to see the trap and its
  proceed. Default: stop `UNIMPLEMENTED` (14.6).
* **CQ1. `CALL-TRAP` and `EXIT-TRAP` proceeds.** These debugger traps
  (`M-TRAP-ON-CALLS`, `%%LP-CLS-TRAP-ON-EXIT`) continue at the step
  named; the trap package (design 8.3) supplies the continuation.
* **CQ2. Lexpr and fexpr calls.** `%%LP-ENS-LCTYP` is set by
  `%OPEN-CALL-BLOCK` with a call type, by the `%FEXPR-CALL` family
  and by `INTERNAL-APPLY` for a callee with a rest argument
  (uc-call-return 1680, 1914-1926, 2079-2080).
  docs/microcode-notes/callee-contract.md section 11 owns lexpr and fexpr entry and
  replaces 14.5's stop for the fast option; the ADL path of 14.6 stops
  there too. `INTERNAL-APPLY` is callee contract 12.4.

### 14.14 Catalog rows

`profiles/100/catalog/contracts.json` gives `QICALL CALL` and `QICAL0
CALL0` with this section as their contract.

## 15. Special binding (S2.8)

This section gives what binding a special variable and undoing the
binding read and write: the special PDL record, the binding-block bit,
the instructions that bind and unbind, the binding a function's entry
makes for its special arguments and locals, and the unbinding at
function exit. The call and return package (S2.7) calls the
interface of 15.9 at entry, at exit and on activation; this section
states what those calls do and where S2.7 makes them.

### 15.1 Rows

Counts are executions in the boot and Listener reference runs
(`catalog/frequency.txt`). Misc numbers are decimal, as in the catalog
ids.

| Catalog id | Name | Routine | Boot | Listener |
|---|---|---|---|---|
| `QIND3 BIND-OBSOLETE?` | `BIND-OBSOLETE?` (sub-opcode 0) | `QIBND`, `QBND1` to `QBND3` (uc-macrocode 685-723) | 0 | 0 |
| `QIND3 BIND-NIL` | `BIND-NIL` (sub-opcode 1) | `QIBNDN`, `QIBDN1` (645-651) | 281 | 537 |
| `QIND3 BIND-POP` | `BIND-POP` (sub-opcode 2) | `QIBNDP` (653-655) | 4877314 | 1510229 |
| `MISC 128` to `MISC 143` | `UNBIND-0` to `UNBIND-17` | `XUB`, `XUB1` (uc-call-return 2772-2793) | 3656308 for `UNBIND-0` | 1185384 for `UNBIND-0` |
| `MISC 262` | `%BIND` | `XBIND`, `XBIND1` (uc-macrocode 661-669) | 17 | 62 |
| `MISC 420` | `SPECIAL-PDL-INDEX` | `XSPECIAL-PDL-INDEX` (uc-call-return 2835-2838) | 187 | 3 |
| `MISC 421` | `UNBIND-TO-INDEX` | `XUNBIND-TO-INDEX` (2843-2850) | 27 | 1 |
| `MISC 422` | `UNBIND-TO-INDEX-MOVE` | `XUNBIND-TO-INDEX-MOVE` (2841-2842) | 0 | 1 |
| `MISC 261` | `UNBIND-TO-INDEX-UNDER-N` | `XUNBIND-TO-INDEX-UNDER-N` (2852-2869) | 0 | 0 |

The other `UNBIND-n` counts: `UNBIND-1` 74 and 9, `UNBIND-2` 25 and 1,
`UNBIND-3` 0 and 3, `UNBIND-10` 0 and 1; the rest 0. The disassembler
prints `UNBIND-n` as `UNBIND` with the count of bindings it undoes, the
misc number minus 177 octal (`strata/isa.dl`, `sys/sys2/disass.lisp` 105):
`UNBIND-0` undoes one binding (15.7).

### 15.2 The special PDL

**Records.** The special PDL grows upward and `sb` is the address of its
highest valid word (`docs/state-contract.md` section 3). A binding is
two words (`frame.json` `special_pdl_records`; `QBND3`, uc-macrocode
714-723):

| Word | Address after the bind | Contents |
|---|---|---|
| lower | `sb - 1` | bits 0-29: the typed pointer of the word the cell held before the bind (its old value). Bit 30, `%%SPECPDL-BLOCK-START-FLAG`: set on the first binding of a block. Bit 31, `%%SPECPDL-CLOSURE-BINDING`: set on a binding made for a closure or instance call rather than by the function's code (15.10); clear on every binding of this section |
| upper | `sb` | CDR code 0, data type `DTP-LOCATIVE`, pointer the bound cell's address |

The flag bits are the CDR-code bits of the lower word (`frame.json`
`specpdl_fields`: positions 30 and 31). The cell itself keeps its own CDR
code throughout: neither binding nor unbinding changes bits 30-31 of the
cell (15.3, 15.6).

**Bounds.** Two addresses bound the special PDL:

* The **origin** `o`: the data origin of the current stack group's
  special PDL array (`A-QLBNDO`, set by `SG-LOAD-STATIC-STATE`,
  `sys/ucadr/uc-stack-groups.lisp` 190-198; `sg.json`
  `special_pdl_structure`). An empty special PDL has `sb = o - 1`
  (`XTHRW6`, uc-call-return 1544-1546, treats level -1 as empty).
* The **limit** `h`: `A-QLBNDH`, which the same routine derives from the
  array and the stack group's `SG-SPECIAL-PDL-LIMIT` (uc-stack-groups
  198-203). The state contract keeps it derived, not held (section 1.1,
  A 457-463); its derivation belongs to the stack-group package (S3.7)
  and is provisional here (15.12, U1).

**Overflow check.** Before it writes a binding, a bind computes
`sb + 24 - h` (24 decimal, `Q-POINTER-WIDTH` minus 1 used as a margin)
and traps when bit 24 of the result is clear (`BOXED-SIGN-BIT`,
uc-parameters 106, 125; uc-macrocode 701-705). For addresses below
2^24 apart this is: **trap when `sb + 24 >= h`**, and the runtime
uses that comparison, not the bit test. The trap is
`PDL-OVERFLOW SPECIAL` (15.8) and nothing of the binding has been
written. The margin leaves room for the trap path, which raises the
limit to the array's end before it saves state (`uc-interrupt.lisp` 21).

**Underflow.** The CADR has no check: an unbind reads below the origin if
the bits that end a block are missing. The runtime stops with a report
when an unbind would read a word below `o` (that is, when `sb - 1 < o`
at the start of 15.6), so every unbinding loop is bounded by
construction: each step lowers `sb` by 2 and stops at the origin. No
compiled code reaches the stop; a guest that has overwritten its special
PDL can.

**Writes to the special PDL** are raw writes (`lm_mem_write`) of the
words above. The CADR runs the GC write test after each (`GC-WRITE-TEST`,
uc-macrocode 717, 722); its outcomes that copy an object out first (a
`DTP-STACK-CLOSURE`, or a `DTP-EXTENDED-NUMBER`, `DTP-LOCATIVE` or
`DTP-ARRAY-POINTER` into the extra-PDL area, `D-GC-WRITE-TEST` and `GC-WRITE-TEST`, uc-parameters 2073 and 369) allocate. The runtime runs it as section 5 does
for a FEF store: `lm_alloc_write_test` copies an extra-PDL object out
(allocator contract 7), and a stack closure stops `UNIMPLEMENTED`. The
test applies to both
words: the upper word is a locative, and `%BIND` can bind a cell in the
extra-PDL area.

### 15.3 The binding-block bit

Bit 0 of `M-FLAGS`, `%%M-FLAGS-QBBFL` (`M-QBBFL`; `frame.json`
`m_flags_fields`), is set while the current frame has bindings on the
special PDL. `M-FLAGS` is the Lisp-visible word `%MODE-FLAGS`
(`docs/state-contract.md` section 1.1, M 26); the runtime reads and
writes the bit there. Call it `qbbfl`.

* A bind with `qbbfl` clear sets bit 30 of its lower word and sets
  `qbbfl` (uc-macrocode 706, 712-713; uc-call-return 2660-2663 for
  entry). A bind with `qbbfl` set leaves bit 30 clear. So the bindings
  of one frame form one block whose lowest record carries the flag.
* An unbind that pops a lower word with bit 30 set clears `qbbfl`
  (`BBLKP2`, uc-call-return 2750-2752).
* A frame records the bit across a call: when a call is activated, the
  caller's `qbbfl` is saved into bit 16 of the caller's exit-state word
  (`%%LP-EXS-BINDING-BLOCK-PUSHED`, the same bit the microcode names
  `%%LP-EXS-PC-STATUS`; `frame.json` `state_fields`) and `qbbfl` is
  cleared for the callee (`QLLV-NOT-TAIL-REC`, uc-call-return 590-601).
  A return restores `qbbfl` from that bit of the frame returned to
  (uc-call-return 796-797). These are S2.7's steps (15.9).

### 15.4 Binding a cell

Every bind of this section runs the same two steps on a **cell
address** `c` and a **new value** `v` (absent for `BIND-OBSOLETE?`):

**Step A, read the cell.** Typed read with location (12.2) of `c` by
`TRANSPORT-NO-EVCP-READ-WRITE` (`LM_KIND_TRANSPORT_NO_EVCP_READ_WRITE`;
`QBND2` and `QBND4`, uc-macrocode 690-700): the old word `w` and its
location `L`. By section 1's sources (here `D-TRANSPORT-NO-EVCP`, uc-parameters 1936) for that access, it follows
one-Q, header and body forwards (so a symbol whose value cell is
forwarded into the A-memory window binds the A-memory word), returns an
external-value-cell pointer without following it, returns `DTP-NULL`,
`DTP-TRAP` and `DTP-FREE` without trapping (an unbound variable binds
like any other), and halts on `DTP-GC-FORWARD`. `L` is the cell bound
(uc-macrocode 707-711).

**Step B, push and store.**

1. Overflow check (15.2). Trap `PDL-OVERFLOW SPECIAL` at I-memory 600
   octal (384 decimal in `strata/ucode.dl` `error_table`).
2. Lower word: bits 0-29 of `w`, bit 31 clear; if `qbbfl` is clear, set
   bit 30 and set `qbbfl`.
3. Raw write the lower word at `sb + 1`, then the upper word
   (`DTP-LOCATIVE`, pointer `L`, CDR code 0) at `sb + 2`; `sb` := `sb + 2`.
4. If there is a new value: raw write at `L` the word made of bits 30-31
   of `w` and bits 0-29 of `v`, with the GC write test of section 5 on
   it (`QIBDN1`, uc-macrocode 647-651). `t` := that word, CDR-code bits
   included: the microcode writes the word through `M-T`.

The order of the writes matters only at a stop between them; the runtime
keeps it.

### 15.5 The BIND forms and %BIND

**Locating the cell (`QADCM6`).** The ND3 BIND forms take a cell
address from the instruction's address field without fetching the
operand, by the dispatch `QADCM6` (uc-macrocode 194-206):

* Register 0-3 (FEF): **one indirection through the FEF** (`QBAFE`,
  727-737). Typed read by `TRANSPORT-NO-EVCP` (`LM_KIND_TRANSPORT_NO_EVCP`)
  at section 4.1's address, `pointer(word at ap) + index`. The word
  returned must have data type `DTP-EXTERNAL-VALUE-CELL-POINTER`; any
  other word halts the CADR (`ILLOP`) and the runtime stops with a
  report. `c` := its pointer, the symbol's value cell.
* Register 5 (LOCAL) and 6 (ARG): `c` := the slot's address by section
  4.3 or 4.4, and bit 15 of the entry-state word at `ap - 1` is set,
  exactly as PUSH-E does (12.9; the same `QVMALCL` and `QVMAARG`). The
  locative those routines push is popped again at once (`QBND2`), so the
  stack is unchanged.
* Register 4 and 7: trap `ILLEGAL-INSTRUCTION` at I-memory 570 octal
  (376 decimal), no restart, nothing changed.

**`BIND-OBSOLETE?`** (sub-opcode 0, `QIBND`). Locate `c`, step A, step B
without a new value. The cell and `t` are unchanged; the binding saves
the current value so a later unbind restores it.

**`BIND-NIL`** (sub-opcode 1, `QIBNDN`). Locate `c`, step A, step B with
`v` = `NIL` (12.2).

**`BIND-POP`** (sub-opcode 2, `QIBNDP`). Locate `c`, step A, steps B1-B3,
then pop `v` (the whole word at `sp`; `sp` := `sp - 1`), then B4. The
value is popped after the record is written, so at an overflow trap it
is still at `sp`. Stack effect: pops 1.

None of the three has a destination; `pc` advances by one halfword.

**`%BIND`, MISC 262** (`XBIND`, uc-macrocode 661-669). Arguments
`(POINTER VALUE)`.

1. Pop `v` into `t` (the whole word).
2. If the data type of the word at `sp` is not `DTP-LOCATIVE`, trap
   `ARGTYP LOCATIVE PP 0 XBIND` at I-memory 557 octal (367 decimal). The
   restart, `RESTART XBIND` (`strata/ucode.dl`, restart address 556 octal),
   resumes at this check with `t` still holding `v`; the error handler
   replaces the word at `sp`.
3. Pop it; `c` := its pointer. No external-value-cell check: `%BIND`
   binds whatever cell the locative names.
4. Step A, step B with `v` = `t`.

Deliver `t` (section 6.6): the stored word, with the cell's CDR-code
bits. With D-RETURN `lm_return` takes that `t` as it is (section 14.8).
Stack effect: pops 2, then the delivery. `%BIND` binds any cell a
locative names, such as `(%BIND (LOCF *PACKAGE*) ...)`
(`sys/sys/ltop.lisp` 421).

### 15.6 Unbinding

**Unbind one binding** (`QUNBND`, uc-call-return 2724-2748). With `sb`
at an upper word:

1. If `sb - 1 < o`, stop with a report (15.2).
2. Typed read by `TRANSPORT-NO-EVCP` at `sb`: the upper word `u`.
3. `sb` := `sb - 2`.
4. Typed read by `TRANSPORT-NO-EVCP` at `sb + 1`: the lower word `w`,
   flag bits included.
5. If the data type of `u` is not `DTP-LOCATIVE`, the CADR halts
   (`ILLOP`, 2735); the runtime stops with a report. `sb` is already
   lowered.
6. Restore: let `a` = pointer of `u`.
   * Normally: raw read at `a` (no transport dispatch: the read is there
     only to keep the cell's CDR code), then raw write at `a` of bits
     30-31 of the word read and bits 0-29 of `w`. No GC write test
     (2738-2743).
   * When `a` is in the A-memory window, the 2000 octal words from
     `strata/ucode.dl` `a_memory_virtual_address` (`LOWEST-A-MEM-VIRTUAL-ADDRESS`):
     no read; write bits 0-29 of `w` with CDR code 0 (`BBLKP-PG-FAULT`,
     2761-2770: the A-memory word's CDR code is not kept).
   Both writes go through the funnel, which stops on a window word
   outside the window set (`docs/state-contract.md` D4).
7. If bit 30 of `w` is set, `qbbfl` := 0.

**Unbind a block** (`BBLKP`, 2721-2722). Repeat "unbind one" until it
pops a lower word with bit 30 set. Its precondition is `qbbfl` set; S2.7
calls it only then.

**Sequence-break reinstatement.** After "unbind one" when called alone,
and once after "unbind a block" (the loop skips it between bindings,
2745), the CADR tests `M-DEFERRED-SEQUENCE-BREAK-FLAG`, bit 18 of
`M-FLAGS` (`frame.json` `m_flags_fields`; uc-parameters 479). If it is
set and the typed pointer of `INHIBIT-SCHEDULING-FLAG` (A 63,
`A-MEMORY-LOCATION-NAMES`, `sys/cold/qcom.lisp` 992) is `NIL`, set `sb_request`
(interrupt-control bit 26) and clear bit 18 (`SB-REINSTATE`, 2753-2759).
Otherwise nothing changes. So unbinding `INHIBIT-SCHEDULING-FLAG` back
to `NIL` requests a sequence break that was deferred while it was set
(the deferral, `SBSER` and `SB-DEFER`, `uc-page-fault.lisp` 104-124); where the runtime takes
`sb_request` is the state contract's open decision D8.

### 15.7 The UNBIND rows and SPECIAL-PDL-INDEX

**`UNBIND-0` to `UNBIND-17`, MISC 128 to 143** (`XUB`, `XUB1`). Let `k`
be the low four bits of the misc number (the name's octal suffix). Do
`k + 1` times: if `qbbfl` is clear, the CADR halts (an
unbind past the frame's block, `ILLOP`, 2789) and the runtime stops with a report; otherwise
unbind one binding (15.6, with its reinstatement test). An instruction
cannot unbind past its frame's block: popping the block's first binding
clears `qbbfl`, and a further iteration stops. `t` is unchanged and is
delivered by section 6.6, as POPPDL's is (12.12, including its D-RETURN
note). Stack effect: 0 before the delivery.

**`SPECIAL-PDL-INDEX`, MISC 420** (2835-2838). `t` := CDR code 0,
`DTP-LOCATIVE`, pointer `sb`. Deliver. Stack effect: 0 before the
delivery.

**`UNBIND-TO-INDEX`, MISC 421** (2843-2850). Pop `i` (whole word, no type
check); `d` := pointer of `i`. While `d < sb`: the `qbbfl` check above,
then unbind one binding. `t` unchanged; deliver. Stack effect: pops 1.
For a `d` that an earlier `SPECIAL-PDL-INDEX` in the same frame
returned, the loop ends with `sb = d`; a `d` below the frame's block
start stops at the `qbbfl` check.

**`UNBIND-TO-INDEX-MOVE`, MISC 422** (2841-2842). Arguments
`(SPECIAL-PDL-INDEX VALUE-TO-MOVE)`. Pop `v`; `t` := its typed pointer.
Then as `UNBIND-TO-INDEX`. Deliver `t`. Stack effect: pops 2.

**`UNBIND-TO-INDEX-UNDER-N`, MISC 261** (2852-2869). Pop `n`; `m` :=
pointer of `n`. The index is the word at `sp - m`; `d` := its pointer.
Remove that word: copy the `m` words at `sp - m + 1` to `sp` down by
one, then `sp` := `sp - 1`. Then as `UNBIND-TO-INDEX` from the loop.
`t` unchanged; deliver. Stack effect: pops 2 (the count and the index).
When `sp - m` is below the regular PDL origin (section 1) the runtime
stops with a report. With `m = 0` the CADR
copies the word above `sp` into the index's place (the copy loop runs
once), which is not machine state (exclusion X8): the runtime stops with
a report. No compiled code executes this row in the reference runs.

### 15.8 Traps and stops

| Row | Trap or stop | State at it | Restart |
|---|---|---|---|
| BIND forms | `ILLEGAL-INSTRUCTION` (register 4 or 7), 570 octal | nothing changed | none |
| BIND forms | stop: FEF slot not an external-value-cell pointer | nothing changed | - |
| all binds | transport stops of step A (old space, `DTP-GC-FORWARD`) | as the funnel reports | - |
| all binds | `PDL-OVERFLOW SPECIAL`, 600 octal (entry: 3620 octal, 15.9) | nothing of the binding written; `BIND-POP`'s value still at `sp`; `%BIND`'s value in `t` | proceeds after the check |
| all binds | stop: GC write test of a stack closure (15.2, 15.4) | as written so far | - |
| `%BIND` | `ARGTYP LOCATIVE PP 0 XBIND`, 557 octal | value popped into `t`; locative at `sp` | `XBIND`, the type check |
| unbinds | stop: below the origin; upper word not a locative; `qbbfl` clear before an unbind | as left so far | - |
| `UNBIND-TO-INDEX-UNDER-N` | stop: `m = 0`, or `sp - m` below the regular PDL origin | count popped | - |

**Proceeding from `PDL-OVERFLOW SPECIAL`.** The error handler grows the
special PDL and proceeds with `:GROW-PDL`, which continues the microcode
after its room check (`sys/eh/ehf.lisp` 2373-2381,
`SG-PROCEED-MICRO-PC` with no tag; `sys/eh/eh.lisp` 2512-2516 grows the
PDL before signalling). The runtime's continuation (12.2) is the row,
step B2 onward (for entry, 15.9 step 3 onward), and the live values: `L`
(the CADR's `VMA`), the old word `w` (the CADR's `MD`), the new value,
and for entry the S-V pointer and slot. The limit `h` is recomputed from
the grown stack group on resume.

### 15.9 Entry, exit and the interface for S2.7

S2.7 uses these operations; each returns as the
interpreter's other operation steps do (completed, trapped with a
continuation, or stopped with a report).
The interpreter names them `lm_t0_bind_entry`, `lm_t0_unbind_block` and `lm_t0_unbind_to` (`src/core/interp_internal.h`), each also taking the instruction its reports name, beside `lm_t0_qbbfl` and `lm_t0_set_qbbfl` for `qbbfl`.

**`lm_bind_entry(vm, s, v)`**: bind a special argument or local on
entry (`QBSPCL`, uc-call-return 2636-2670). `s` is the address of an S-V
slot in the callee's FEF, `v` the word in the argument or local slot.

1. Raw read at `s`: the slot word `e`.
2. Overflow check (15.2); the trap is `PDL-OVERFLOW SPECIAL` at
   I-memory 3620 octal (1936 decimal).
3. `e` := the outcome of `TRANSPORT-NO-EVCP-READ-WRITE` on `e` at `s`
   (a typed read of `s` by that kind). Its data type is not checked;
   `c` := its pointer.
4. Typed read with location of `c` by `TRANSPORT-NO-EVCP`: old word `w`,
   location `L`.
5. Raw write at `L`: bits 30-31 of `w`, bits 0-29 of `v`; GC write test
   on it (2649-2658).
6. Steps B2-B3 of 15.4 with `w` and `L` (lower word bits 0-29 of `w`,
   block start when `qbbfl` is clear).

Unlike step B, the cell is written before the record, and `t` is not
changed.

**Where entry binds.** S2.7 calls `lm_bind_entry` before the first
instruction, once the slot to bind holds its value (after the whole
frame is set up on fast entry, as each descriptor is processed on
descriptor entry), in the
order of the slots, each special taking the next S-V slot: `s` starts at
`FEF + 6` (`%FEFHI-SPECIAL-VALUE-CELL-PNTRS`, `strata/fef.dl`) and advances
by one per S-V slot consumed.

* Fast entry, when the FEF header has `%%FEFH-SV-BIND` (bit 16) set
  (`QFL1A`, uc-call-return 2195-2196; `FRMBN1`, 2704-2719): read the
  word at `FEF + 4` (`%FEFHI-SV-BITMAP`); if `%%FEFHI-SVM-ACTIVE` (bit
  22) is clear the CADR halts and the runtime stops. Bits 0-21
  (`%%FEFHI-SVM-BITS`) map the frame's slots from `ap + 1` upward, bit
  21 for `ap + 1`, bit 20 for `ap + 2`, and so on: for each set bit,
  `lm_bind_entry(vm, s, word at the slot)` and `s` := `s + 1`. The walk
  ends when no set bits remain.
* Descriptor entry (`QRENT`, 2387 onward): each argument descriptor with
  `%%FEF-SPECIAL-BIT` (bit 14) set binds its slot as it is processed
  (`QBRQA` 2463, `QBLSPCL` 2427, 2485, 2513, 2560); `INTERNAL` and `FREE`
  special descriptors consume an S-V slot without binding (`QBDINT`,
  `QBDFRE`, 2519-2530). An absent special optional or aux binds to the
  variable's current value, read by `TRANSPORT-NO-TRAP` through its S-V
  slot (`QBOPT3`, 2546-2563). The descriptor walk is S2.7's.

**`lm_unbind_block(vm)`**: "unbind a block" with its reinstatement test
(15.6). S2.7 calls it at function exit (`QMDDR0`, uc-call-return 757-760):
after the trap-on-exit check and before the caller's state is restored,
if `qbbfl` is set. Then S2.7 restores `qbbfl` from bit 16 of the exit
state of the frame returned to (796-797).

The property S2.7 keeps is that **every frame pop runs one routine,
which calls `lm_unbind_block` when `qbbfl` is set**, so no exit path can
leave a frame's bindings behind. The paths that pop a frame are the
return (`QMDDR0`), each frame a throw unwinds (`XTHRW1B`, uc-call-return
1621), and the catch frame a throw ends at, which leaves through
`QMEX1` without a block pop because `XTHRW6` has already unbound to the
catch level (808-810). A tail call is refused while `qbbfl` is set
(`QLLV-TAIL-REC`, 604): the frame it would replace still owns a block.

**`lm_unbind_to(vm, d)`**: the loop of `UNBIND-TO-INDEX` (15.7): while
`d < sb`, the `qbbfl` check, then unbind one. The rows of 15.7 use it;
the throw and unwind package uses it with the catch frame's saved level
(`XTHRW6`, 1537-1555, which unbinds until `sb` equals the level and
halts if the level is above `sb`), then stores `qbbfl` back into the
catch frame's exit state. The two loops differ only for a level that
is not a record boundary, which a corrupted catch frame alone produces:
`lm_unbind_to` stops one word below it, the CADR's loop runs on to the
origin stop. The runtime uses `lm_unbind_to` for both.

**On activation** S2.7 saves `qbbfl` into bit 16 of the caller's exit
state and clears it (15.3).

### 15.10 Out of scope

* Bindings made for a call rather than by the function's code, which
  set `%%SPECPDL-CLOSURE-BINDING`: closures (`QBND4-CLOSURE`,
  uc-macrocode 674-682), `SELF` and `SELF-MAPPING-TABLE` for instance
  calls (`BIND-SELF`, `BIND-SELF-MAP`, uc-call-return 129-170), the
  lexical environment (430-450), and `%USING-BINDING-INSTANCES` and
  `%BINDING-INSTANCES`. They use this section's record and block bit;
  their rows belong to the closure and instance work.
* Saved micro-stack blocks on the special PDL (`MLLV`, `QMMPOP`) and the
  micro-stack return bit that pops a block (`%%-PPBSPC`, uc-parameters
  146, 159): the runtime has no micro-stack (design 5.4).
* Stack groups: swapping a group's bindings out and in on a switch
  (`%%SG-ST-IN-SWAPPED-STATE`, `frame.json` `special_pdl_records`
  `swapped`), the limits' derivation and the special PDL's growth by the
  error handler belong to S3.7.

### 15.11 Worked examples

Values are invented; addresses are octal.

**`BIND-POP` of a special through the FEF.** `ap` = 40100, the word at
`ap` is `DTP-FEF-POINTER` 3000000, `qbbfl` = 0, `sb` = 5000177 with
`o` = 5000000 and `h` = 5001000, and the word at `sp` is `T` with
`CDR-NEXT`. The instruction's address is register 0, offset 12. The
typed read at 3000012 returns `DTP-EXTERNAL-VALUE-CELL-POINTER` 2000501,
so `c` = 2000501. Step A reads `DTP-FIX` 7 with `CDR-NIL` there, `L` =
2000501. Overflow: 5000177 + 30 (24 decimal) = 5000227 < 5001000, no
trap. The lower word, written at 5000200, is `DTP-FIX` 7 with bit 30 set
and bit 31 clear; the upper word, at 5000201, is `DTP-LOCATIVE` 2000501
with CDR code 0; `sb` = 5000201, `qbbfl` = 1. Pop `T`. The cell becomes
`T` with `CDR-NIL` (its own CDR code), and so does `t`.

**A second bind into the A-memory window.** In the same frame,
`BIND-POP` of `INHIBIT-SCHEDULING-FLAG` with `T` at `sp`. Its FEF slot
leads to the value cell 2000600, which holds a `DTP-ONE-Q-FORWARD` to the
A-memory window word for A 63. Step A follows the forward: `w` = `NIL`,
`L` = the window address. `qbbfl` is set, so the lower word at 5000202
is `NIL` with bits 30-31 clear; the upper word at 5000203 is
`DTP-LOCATIVE` to the window address; `sb` = 5000203. The window word
becomes `T`.

**`UNBIND-1` (MISC 129), two bindings.** Bit 18 of `M-FLAGS` is set: a
sequence break arrived while scheduling was inhibited. First iteration:
`qbbfl` = 1; `u` at 5000203 is the locative to the window, `sb` =
5000201, `w` at 5000202 is `NIL`. The window word becomes `NIL`, CDR
code 0. Bit 30 of `w` is clear, `qbbfl` stays 1. The reinstatement test
finds bit 18 set and `INHIBIT-SCHEDULING-FLAG` `NIL`: `sb_request` := 1,
bit 18 := 0. Second iteration: `qbbfl` = 1; `u` at 5000201 locates
2000501, `sb` = 5000177, `w` at 5000200 is `DTP-FIX` 7 with bit 30 set.
The raw read at 2000501 gives `T` with `CDR-NIL`; the write stores
`DTP-FIX` 7 with `CDR-NIL`. Bit 30 is set: `qbbfl` := 0. The test finds
bit 18 clear. `t` is unchanged and delivered. A third iteration
(`UNBIND-2`) would stop: `qbbfl` is clear.

**Exit with a block open.** A function bound two specials on entry and
returns with `qbbfl` = 1. S2.7 calls `lm_unbind_block`, which pops both
records, the second carrying bit 30, and clears `qbbfl`; S2.7 then sets
`qbbfl` from bit 16 of the caller's exit state, which the activation
saved.

### 15.12 Unverified points

* **U1. The limit `h`.** `SG-LOAD-STATIC-STATE` sets `A-QLBNDH` from the
  array length and `SG-SPECIAL-PDL-LIMIT` (uc-stack-groups 196-203) with a
  conditional return whose exact effect this contract does not settle.
  Experiment: in the reference, read `A-QLBNDH` together with the current
  stack group's special PDL array and limit (E7's read of a stack
  group). Default until then: `h` = the array's data origin plus the
  smaller of the array's length and the pointer of
  `SG-SPECIAL-PDL-LIMIT`. A wrong `h` moves only where the overflow trap
  is taken; the funnel still bounds every write. `h` is exclusive (state contract section 3). The
  interpreter's entry check bounds `sb` by the special PDL array's end,
  `A-QLBNDRH`, not by `h`, since a trap leaves `sb` above the soft limit
  (`docs/microcode-notes/stack-group-contract.md` section 11); the experiment also looks
  for a loaded image whose `A-QLBNDH` disagrees with its stack group.
* **U2. The record layout** is `frame.json`'s, status unverified (E7
  reads a special PDL holding a binding). The microcode routines above
  agree with it word for word.
* **U3. The A-memory window on unbind** writes CDR code 0, on bind the
  window keeps whatever the write stores. Experiment: a lockstep slice
  across `WITHOUT-INTERRUPTS` comparing A 63 bit for bit after the bind
  and after the unbind. Default: as 15.4 and 15.6 state.
* **U4. The old word across a `PDL-OVERFLOW SPECIAL` proceed.** The
  CADR holds it in `MD`, which is not among a stack group's saved
  registers (`sys/sys2/sgdefs.lisp` 96-117). Whether its resume
  recovers it is not settled. Experiment: force the trap in the
  reference (bind in a loop under a small limit), proceed, and read the
  record written. Default: the runtime's continuation keeps `w`, which
  is the binding the instruction intended.
* **U5. GC write test on special PDL words** (15.2): no reference run is
  known to bind an extra-PDL number, so the copy out of the extra PDL on
  a binding rests on the microcode and allocator contract 7.
  Experiment: a lockstep fixture that binds a special to a flonum just
  consed in the extra PDL. Default: as specified.

### 15.13 Catalog rows

`profiles/100/catalog/contracts.json` gives the 24 rows of 15.1 with this
section as their contract.

## 16. Misc primitives (S3.10, first group)

This section gives the first group of primitives the lockstep boot
stopped on after S2.8: the three-step list rows, `SYMBOLP`,
`%DATA-TYPE`, `LENGTH`, four one- and two-operand fixnum rows, the
one-dimensional array reads `AR-1` and `COMMON-LISP-AR-1`, the array
leader and the instance slot accessors, each in its MISC form and, where
one exists, its AREFI-NEW form. What the group leaves to later packages,
and where the runtime stops meanwhile, is 16.13.

Citations add `uc-fctns` (`sys/ucadr/uc-fctns.lisp`), `uc-arith`
(`sys/ucadr/uc-arith.lisp`), `uc-array` (`sys/ucadr/uc-array.lisp`) and
`qcom` (`sys/cold/qcom.lisp`). Misc numbers are the catalog's (decimal),
with the octal `DEFMIC` number after them; data-type codes, array-type
codes, bit positions, field sizes and the worked examples' numbers are
decimal unless written `0x` (hexadecimal) or said to be octal;
error-table entries are named by their I-memory address in octal, their
name and their arguments as `strata/ucode.dl` `error_table` gives them. A
restart is given by its target, the address it resumes at (the
`ucode_restart` address of the `RESTART` entry, one past the entry itself),
as "restart `XMINUS` (13616)".
"`FIX n`" is the word of data type `DTP-FIX` and pointer `n`, CDR code
0; `T` and `NIL` are as in 12.2.

### 16.1 Rows

| Row | Routine | Arguments (last at `sp`) | Result |
|---|---|---|---|
| `MISC 168` (250) `CAAAR` | `XCAAAR`, `QMAAA` (uc-fctns 462-465, 297-300) | x | `(car (car (car x)))` |
| `MISC 169` (251) `CAADR` | `XCAADR`, `QMAAD` (469-472, 345) | x | `(car (car (cdr x)))` |
| `MISC 170` (252) `CADAR` | `XCADAR`, `QMADA` (476-479, 387-389) | x | `(car (cdr (car x)))` |
| `MISC 172` (254) `CDAAR` | `XCDAAR`, `QMDAA` (490-493, 442) | x | `(cdr (car (car x)))` |
| `MISC 173` (255) `CDADR` | `XCDADR`, `QMDAD` (497-500, 420) | x | `(cdr (car (cdr x)))` |
| `MISC 174` (256) `CDDAR` | `XCDDAR`, `QMDDA` (504-507, 366) | x | `(cdr (cdr (car x)))` |
| `MISC 175` (257) `CDDDR` | `XCDDDR`, `QMDDD` (511-514, 308) | x | `(cdr (cdr (cdr x)))` |
| `MISC 377` (571) `SYMBOLP` | `XSYMBOLP` (uc-fctns 2259-2262) | x | `T` if x is a symbol |
| `MISC 195` (303) `%DATA-TYPE` | `XDATTP` (uc-fctns 1161-1165) | x | `FIX` of x's data type |
| `MISC 212` (324) `LENGTH` | `XLENGT` (uc-fctns 1944-1966), `XAAIXL` (uc-array 835-844) | list or array | the length (16.5) |
| `MISC 239` (357) `MINUS` | `XMINUS` (uc-arith 896-901) | a | `-a` |
| `MISC 407` (627) `ABS` | `XABS` (uc-arith 887-894) | a | the magnitude of a |
| `MISC 370` (562) `*MAX` | `XMAX` (uc-arith 1402-1415) | a, b | the larger |
| `MISC 371` (563) `*MIN` | `XMIN` (uc-arith 1417-1430) | a, b | the smaller |
| `MISC 330` (512) `AR-1` | `XAR-1` (uc-array 42-59) | array, index | element (16.8) |
| `MISC 528` (1020) `COMMON-LISP-AR-1` | `XCOMMON-LISP-AR-1` (61-77) | array, index | element, strings as characters |
| `MISC 280` (430) `ARRAY-LEADER` | `XFALDR` (uc-array 1701-1707), `XFLAD1` | array, index | leader element (16.10) |
| `MISC 485` (745) `SET-ARRAY-LEADER` | `XSET-ARRAY-LEADER` (1688-1699), `XFLAD1` | array, index, value | value, stored |
| `MISC 281` (431) `STORE-ARRAY-LEADER` | `XSALDR`, `XSALDR-AREFI` (1677-1686), `XFLAD1` | value, array, index | value, stored |
| `MISC STORE-ARRAY-LEADER` (old AREFI form, misc 80-95) | `AREFI`, `AREFI-ARRAY-LEADER` (131-152), `XSALDR-AREFI` | value, array | value, stored at leader element `k` |
| `MISC 336` (520) `%INSTANCE-REF` | `XINSTANCE-REF` (uc-call-return 2957-2959), `XINSTANCE-LOC` | instance, index | slot contents (16.11) |
| `MISC 486` (746) `SET-%INSTANCE-REF` | `XSET-INSTANCE-REF` (2961-2967), `XINSTANCE-LOC` | instance, index, value | value, stored |
| `AREFI-NEW AR-1` | `AREFI-ARRAY-NEW` (uc-array 243-251) | array | element `k` |
| `AREFI-NEW COMMON-LISP-AR-1` | `AREFI-ARRAY-NEW-COMMON-LISP` (253-258) | array | element `k`, strings as characters |
| `AREFI-NEW ARRAY-LEADER` | `AREFI-ARRAY-LEADER-NEW` (212-218) | array | leader element `k` |
| `AREFI-NEW SET-ARRAY-LEADER` | `AREFI-SET-ARRAY-LEADER-NEW` (210-218) | array, value | value, stored |
| `AREFI-NEW %INSTANCE-REF` | `AREFI-INSTANCE-NEW` (222-241) | instance | slot `k + 1` |
| `AREFI-NEW SET-%INSTANCE-REF` | `AREFI-SET-INSTANCE-NEW` (220-241) | instance, value | value, stored |

`CADDR` (`MISC 171`) and `CADDDR` (`MISC 183`) are 12.7. The argument
lists are `defmic` 34-41, 62, 80, 110, 153, 211, 217, 253-254, 259, 290,
375-376 and 431.

**AREFI-NEW** (main opcode 16 decimal, 20 octal; `AREFI-NEW`, uc-array
190-207; `disass` 144-150). Bits 6-8 of the instruction (`reg`) select
the row: 0 `AR-1`, 1 `ARRAY-LEADER`, 2 `%INSTANCE-REF`, 3
`COMMON-LISP-AR-1`, 4 `SET-AR-1`, 5 `SET-ARRAY-LEADER`, 6
`SET-%INSTANCE-REF`, 7 unused (`TRAP` with no entry; it stays
`unverified` and stops `UNIMPLEMENTED` as an operation with no handler
does). Bits 0-5 (`offset`) are the immediate index `k`, 0 to 63;
there is no operand fetch. Bit 8 marks the SET forms. The disassembler
prints `k` for the array rows and `k + 1` for the instance rows, both in
octal, in parentheses after the name: `020602` is `SET-%INSTANCE-REF
(3) D-IGNORE`, with `k` = 2. The examples of 16.14 write the name, the
destination and that number as `lm` prints them.

### 16.2 Shared definitions

**Delivery.** A MISC row delivers `t` by section 6.6. An AREFI-NEW row
runs its operation and then delivers `t` through `QMDTBD` on its
destination bits (`AREFI-RETURN`, uc-array 181-184), with the four
outcomes of 6.2-6.5. Either way the operation itself changes only `t`
and what each subsection lists.

**Pops.** "Pop" is a raw pop within section 1's bound, giving the word's
typed pointer unless the step says otherwise. The arguments are popped
in the order each subsection gives; that order fixes the state at a
trap.

**Typed reads.** A read named `TRANSPORT`, `TRANSPORT-HEADER` or
`TRANSPORT-WRITE` is the funnel's typed read (or, for
`TRANSPORT-WRITE`, typed write) of that access kind (section 1's sources);
its forwards, halts and stops are section 1's. A `TRANS-TRAP` outcome of
a `TRANSPORT` read of a value (a Q-array element, a leader slot, an
instance slot, a list cell) runs the protocol of section 4.1 with the
continuation 16.12 names. A `TRANS-TRAP` outcome of a `TRANSPORT-HEADER`
read or of a displaced array's descriptor read runs the same protocol
with the continuation of 18.B5. A "raw read" is the funnel's raw read; the microcode makes it
with `CHECK-PAGE-READ` and no transport dispatch.

**Addresses.** An address formed by adding to or subtracting from a
pointer is a 25-bit pointer; a result outside 0 to 2^25 - 1 follows
section 1's rule for an address that does not fit.

**Continuations.** As in 12.2: a trap site hands the trap package the
row, the next step and the live values under the names of the CADR
registers that hold them (16.12).

### 16.3 SYMBOLP and %DATA-TYPE

**SYMBOLP.** Pop x. `t` := `T` if x's data type is `DTP-SYMBOL` (3),
else `NIL`. No trap; every data type, the halt types of 13.3 included,
gives a result. Stack effect: pops 1.

**%DATA-TYPE.** Pop x. `t` := `FIX d`, `d` the data type of x, 0 to 31
(bits 25-29 of the word). No trap. Stack effect: pops 1.

### 16.4 CAAAR to CDDDR (MISC 168-175)

Pop the argument; `t` := its typed pointer, and the argument is kept as
`M-A` for the continuation (uc-fctns 460-514, `DEFAULT-ARG-LOCATIONS`).
Run the steps of 12.3 and 12.4 on `t`, innermost first: `CAAAR` CAR, CAR,
CAR; `CAADR` CDR, CAR, CAR; `CADAR` CAR, CDR, CAR; `CDAAR` CAR, CAR,
CDR; `CDADR` CDR, CAR, CDR; `CDDAR` CAR, CDR, CDR; `CDDDR` CDR, CDR, CDR.
Deliver `t`. Traps, continuations and out-of-scope cases are those of
12.7 and 12.13. Stack effect: pops 1, then the delivery's.

### 16.5 LENGTH

`XLENGT` (uc-fctns 1944-1966):

1. Pop x; `t` := x, and x is kept as `M-A` for the continuation.
2. Dispatch on x's data type by `SKIP-IF-LIST` (12.5): the halt types
   of 12.5 halt (`ILLOP`; the runtime stops with a report). Otherwise,
   if x is not `DTP-LIST` and is not `NIL`, go to step 5.
3. Push `FIX 0` (raw push, CDR code 0): the count.
4. While `t` is `DTP-LIST`, by the same `SKIP-IF-LIST` dispatch as step
   2 (so a tail of a halt type halts): run the CDR step of 12.4 on `t`, then add 1
   to the word at `sp` (a 32-bit add on the whole word: the count's
   pointer grows, its data type and CDR code stay). When `t` is no longer
   a list (`NIL`, or the atom ending a dotted list), pop the count into
   `t` (`POPTJ`, uc-fctns 1926-1928) and end. Each CDR step's read is a
   point where the CADR takes a pending sequence break (`QCDR-SB`,
   `CHECK-PAGE-READ-SEQUENCE-BREAK`, uc-fctns 53-59); the runtime takes
   sequence breaks at instruction boundaries only, as 12.15 U8 says.
   The work budget of 3.2 bounds the walk, as it bounds MEMQ's (12.11):
   a walk that reaches the limit is circular or too long (12.11), and the stop
   leaves 3.2's state, `pc` past the instruction.
5. If x's data type is `DTP-ARRAY-POINTER` (17): push x back (raw, CDR
   code 0), pop it again as the array (`GAHDRA`) and read its header by
   `GAHDR` (16.7). If the array has a leader (bit 17 of the header) and
   the word at `L - 2` (a raw read; `L` the header's location, so this is
   leader element 0) has data type `DTP-FIX`, `t` := `FIX` of that
   word's pointer, the fill pointer. Otherwise, if the array is not
   displaced (bit 16 clear), `t` := `FIX S` with `S` the index length of
   16.7; if it is displaced, `t` := `FIX` of the pointer of the word at
   `E + 1` (a raw read; `E` as `GAHDR` leaves it) (`XAAIXL`, `XAIXL1`,
   `XAIXL2`, uc-array 823-844).
6. Any other x: push x back (raw, CDR code 0) and trap 7644 `ARGTYP LIST
   PP T LENGTH`. The restart `LENGTH` (7627) re-enters at step 1's pop
   and pops the replacement.

Stack effect: pops 1 in every completed case (the count is pushed and
popped again), then the delivery's. `t` is a `DTP-FIX` word with CDR
code 0.

### 16.6 MINUS, ABS, *MAX and *MIN

The operands are classified as in 13.3 (`D-NUMARG`, `D-NUMARG1`,
`D-FIXNUM-NUMARG2`) and their values are those of 13.2; the number class
takes the paths of `docs/microcode-notes/numbers-contract.md` (bignums 5.5 and 5.6,
floats 3.3, 4.4 and 6.3, dispatch 6)
or, without them, stops `UNIMPLEMENTED` naming S3.11, and the halt class
halts, as 13.9 says.

* **MINUS.** Classify the word at `sp`; a wrong type traps 13616
  `ARGTYP NUMBER PP T XMINUS`, nothing popped, restart `XMINUS` (13616).
  Pop it; `r = -x`, packed by `FIXPACK-T` (13.2). `r` overflows only for
  `x = -2^24`, to the bignum 2^24 of `docs/microcode-notes/numbers-contract.md` 5.7;
  without that path the runtime stops as 13.9 says for an overflow.
* **ABS.** As MINUS with entry 13611 `ARGTYP NUMBER PP T XABS`, restart
  `XABS` (13611); `r = x` when `x >= 0`, else `-x`; overflow only for
  `x = -2^24`, as for MINUS.
* **\*MAX, \*MIN.** `b` is the word at `sp`, `a` the word below it. Pop
  `b` into `t` (typed pointer). Classify `a` (the word now at `sp`); a
  wrong type traps 14221 (`*MAX`) or 14230 (`*MIN`) `ARGTYP NUMBER PP 0`,
  restart `XMAX` (14221) or `XMIN` (14230), after `b`'s pop, with `b`
  popped and in `t`.
  Pop `a`; its value goes to `M-1`. Classify `t`; a wrong type traps
  14223 or 14232 `ARGTYP NUMBER M-T 1`, restart `XMAX0` (14223) or
  `XMIN0` (14232), with `a`'s value in `M-1` (13.5's "`b` wrong" state).
  `*MAX`: `r = a` when `a >= b`, else `b`; `*MIN`: `r = a` when `a <= b`,
  else `b`. `r` is packed by `FIXPACK-T` and always fits, so the result
  is `DTP-FIX` even when the chosen operand was a character.

Stack effect: pops 1 (MINUS, ABS) or 2 (*MAX, *MIN), then the
delivery's. A restart continues as 13.5 says for a misc row.

### 16.7 The array header

An array object is reached through a `DTP-ARRAY-POINTER` (17) or a
`DTP-STACK-GROUP` (19) word, whose pointer addresses the array's header
word, of data type `DTP-ARRAY-HEADER` (18). Its fields (`word.dl`
`word_array_fields`; position and size):

| Field | Bits | Meaning here |
|---|---|---|
| `%%ARRAY-TYPE-FIELD` | 19, 5 | the array type, `word.dl` `word_array_types` (16.8) |
| `%%ARRAY-LEADER-BIT` | 17, 1 | the array has a leader |
| `%%ARRAY-DISPLACED-BIT` | 16, 1 | the data is elsewhere (below) |
| `%%ARRAY-FLAG-BIT` | 15, 1 | not read by these rows |
| `%%ARRAY-NUMBER-DIMENSIONS` | 12, 3 | the rank |
| `%%ARRAY-LONG-LENGTH-FLAG` | 11, 1 | the index length is in the next word |
| `%%ARRAY-NAMED-STRUCTURE-FLAG` | 10, 1 | not read by these rows |
| `%%ARRAY-INDEX-LENGTH-IF-SHORT` | 0, 10 | the index length when not long |

The words around a header at location `L`: the leader's length word at
`L - 1`, whose bits 0-17 (`%%ARRAY-LEADER-LENGTH`, `word.dl`
`word_array_leader_fields`) are the number of leader elements, and leader
element `i` at `L - 2 - i`; after the header, the long index length (if
the flag is set) and, for rank `n` above 1, the dimension words, then
the data (or, for a displaced array, the displacement words).

**The one-dimensional decode** (`ARRAY-DECODE-1-A`, uc-array 270-333),
used by AR-1 and COMMON-LISP-AR-1 with the array `A` and the index `q`
(a pointer field, 0 to 2^25 - 1, so a negative fixnum index is a large
`q`):

1. If `A`'s data type is neither `DTP-ARRAY-POINTER` nor
   `DTP-STACK-GROUP`, trap 10456 `ARGTYP ARRAY M-A 0 FALL-THROUGH AREF`
   with `A` in `M-A`. The restart falls through: the check runs again on
   the replacement in `M-A`, trapping again until it passes
   (`ARRAY-DECODE-WTA`, uc-array 296-303).
2. `TRANSPORT-HEADER` read at `pointer(A)`: the header `h` and its
   location `L` (12.2). `E` := `L + 1`.
3. Let `m` be `h` with only bits 11, 12-14, 16 and 25-29 kept (the long
   flag, the rank, the displaced bit and the data type; the CDR code is
   not in the mask: uc-array 282-288, where the assembler clips each
   `BYTE-VALUE` to its field's width, `sys/sys/cadrlp.lisp` 1669-1699).
   * `m` = rank 1 and `DTP-ARRAY-HEADER` (the usual short array): `S` :=
     bits 0-9 of `h`.
   * `m` = rank 1, `DTP-ARRAY-HEADER` and the long flag: raw read at
     `L + 1`; `S` := its pointer; `E` := `L + 2`.
   * Otherwise (`ARRAY-DECODE-1-WEIRD`, 322-333): if `h`'s data type is
     not `DTP-ARRAY-HEADER`, trap 10471 `DATA-TYPE-SCREWUP ARRAY` (no
     restart). If the rank is not 1, trap 10473 `ARRAY-NUMBER-DIMENSIONS
     M-S 1 M-A ARRAY-DECODE-1-A` with the rank in `M-S`; the restart
     reruns this decode from step 1 on `M-A`. Otherwise the array is
     displaced: run the displaced setup below with `E` = `L + 1` (the
     long flag is not consulted on this path).
4. If `q >= S`, the subscript trap of 16.9.

`h` is kept as `M-B`, `A` (after step 1) as `M-A`, and `E`, `S`, `q` as
`M-E`, `M-S`, `M-Q`: the element read (16.8) uses `M-B` and `M-E`, and
the continuations of 16.12 name them.

**The displaced setup** (`DSP-ARRAY-SETUP`, uc-array 1069-1084):
`TRANSPORT` read at `E + 1`; `S` := its pointer, the displaced length.
`TRANSPORT` read at `E`: the displacement word `w`. If `w`'s data type is
not `DTP-ARRAY-POINTER`, `E` := pointer(`w`): the data begins at that
address, whatever `w`'s data type (a fixnum or a locative, an A-memory
or video-buffer address included). If `w` is an array pointer, the
array is **indirect**: the walk of 18.B4 gives `E`, `S` and `q`.

**The general header read** (`GAHDR`, uc-array 794-821), used by the
leader rows and LENGTH, with the array in `A`:

1. If `A`'s data type is `DTP-STACK-GROUP` go on; if it is not
   `DTP-ARRAY-POINTER`, trap 10767 `ARGTYP ARRAY M-A NIL GAHDR`, restart
   `GAHDR` (10771), which reruns this read on the replacement in `M-A`.
2. `TRANSPORT-HEADER` read at `pointer(A)`: `h` and its location `L`.
   `A` := `A` with pointer `L` (the microcode copies the read's `VMA`,
   which keeps `A`'s data type). If `h`'s data type is not
   `DTP-ARRAY-HEADER`, the CADR halts (`ILLOP`); the runtime stops with
   a report.
3. `M-B` := bits 0-24 of `h`; `D` := the rank; `E` := `L + D`, plus 1 if
   `D` is 0 (`GAHD-RANK-0`); `S` := bits 0-9 of `h`. If the long flag is
   set: raw read at `L + 1`, `S` := its pointer, `E` := `E + 1`
   (`GAHD3`). The long read is made whether or not the caller uses `S`.

### 16.8 Element read by array type

With `E` and `q` from 16.7 and the type `y` = bits 19-23 of `h`
(`ARRAY-TYPE-REF-DISPATCH`, uc-parameters 1547-1568, and
`COMMON-LISP-ARRAY-TYPE-REF-DISPATCH`, 1573-1594; routines uc-array
1150-1300). For the byte types the element is in the word `w` read raw
at `E + floor(q / n)`, `n` elements per word, at bit `(q mod n) * b`,
`b` bits wide; the first element of a word is in its low bits:

| `y` | Type | Read | `t` |
|---|---|---|---|
| 1 | `ART-1B` | raw, `n` 32, `b` 1 (`QB1RY`) | `FIX` of the byte |
| 2 | `ART-2B` | raw, `n` 16, `b` 2 (`QB2RY`) | `FIX` of the byte |
| 3 | `ART-4B` | raw, `n` 8, `b` 4 (`QB4RY`) | `FIX` of the byte |
| 4 | `ART-8B` | raw, `n` 4, `b` 8 (`QBARY`) | `FIX` of the byte |
| 9 | `ART-STRING` | raw, `n` 4, `b` 8 (`QBARY`; `QBARY-COMMON-LISP` for COMMON-LISP-AR-1) | `FIX` of the byte; for COMMON-LISP-AR-1 the word of data type `DTP-CHARACTER` (28) with the byte as pointer |
| 5 | `ART-16B` | raw, `n` 2, `b` 16 (`QB16RY`) | `FIX` of the byte |
| 16 | `ART-FAT-STRING` | as `ART-16B` (`QB16RY`), in both rows | `FIX` of the byte |
| 12 | `ART-HALF-FIX` | as `ART-16B` (`QB16SRY`) | the byte as a signed 16-bit value: `FIX` of the byte when its bit 15 is clear, else `FIX` with pointer `0x1FF0000` OR the byte |
| 6 | `ART-32B` | raw read at `E + q` (`QB32RY`) | `FIX` of the word's bits 0-24 |
| 7, 8, 10, 11, 13 | `ART-Q`, `ART-Q-LIST`, `ART-STACK-GROUP-HEAD`, `ART-SPECIAL-PDL`, `ART-REG-PDL` | `TRANSPORT` read at `E + q` (`QQARY`) | the typed pointer of the word returned |
| 14, 15, 17, 18, 19 | `ART-FLOAT`, `ART-FPS-FLOAT`, `ART-COMPLEX-FLOAT`, `ART-COMPLEX`, `ART-COMPLEX-FPS-FLOAT` | none | the microcode conses a number; the runtime stops `UNIMPLEMENTED` naming S3.11 |
| 0, 20-31 | `ART-ERROR` and the unused codes | none | trap `BAD-ARRAY-TYPE M-B` (16.9) |

For example element `q` of an `ART-8B` array is bits `8 * (q mod 4)` to
`8 * (q mod 4) + 7` of the word at `E + floor(q / 4)`. The `word.dl`
lists `word_array_elements_per_q` and `word_array_bits_per_element` agree with
`n` and `b`, except that an `ART-32B` element is the word's 25-bit
pointer field read as a fixnum (`QB32RY`, uc-array 1245-1249). The
element read is the instruction's last memory access before the
delivery.

### 16.9 AR-1 and COMMON-LISP-AR-1

**MISC forms** (`XAR-1`, `XCOMMON-LISP-AR-1`). The index is at `sp`, the
array below it.

1. The index must pass `TRAP-UNLESS-FIXNUM` (13.3), else trap 10275
   (`AR-1`) or 10303 (`COMMON-LISP-AR-1`) `ARGTYP FIXNUM PP 1`, restart
   the routine's entry, nothing popped.
2. Pop the index; `q` := its pointer. Pop the array `A`.
3. The one-dimensional decode (16.7) on `A` and `q`.
4. The element read of 16.8 (the COMMON-LISP column for
   COMMON-LISP-AR-1) leaves the element in `t`. Deliver by 6.6.

**AREFI-NEW forms.** Pop the array `A`; `q` := `k`. Steps 3 and 4, then
deliver through `QMDTBD` (16.2). There is no index check: `k` is an
immediate.

**The subscript trap.** When `q >= S` the decode traps `SUBSCRIPT-OOB M-Q
M-S (NIL XAREF-RECHECK-INDEX) M-A` at 10277 (`MISC AR-1`), 10305 (`MISC
COMMON-LISP-AR-1`), 10431 (`AREFI-NEW AR-1`) or 10436 (`AREFI-NEW
COMMON-LISP-AR-1`). The operands are popped; `M-A`, `M-B`, `M-E`, `M-Q`
and `M-S` hold the values of 16.7. The restart `XAREF-RECHECK-INDEX`
(10311) checks `M-Q` against `M-S` again (trapping again if it is still
out of bounds) and returns into the row, which goes on with step 4.
**The bad-type trap** `BAD-ARRAY-TYPE M-B` (10300 for AR-1, 10306 for
COMMON-LISP-AR-1, both forms) names no restart.

Stack effect: MISC pops 2, AREFI-NEW pops 1; then the delivery's.

### 16.10 ARRAY-LEADER and SET-ARRAY-LEADER

**The leader address** (`XFLAD1-RESTART-1`, uc-array 1723-1733), for the
array `A` as `GAHDR` (16.7) leaves it, its header location `L` and the
index `q`:

1. If bit 17 of `M-B` (the leader bit) is clear, trap 12121
   `ARRAY-HAS-NO-LEADER M-A XFLAD1-RESTART`; the restart (12113) reruns
   `GAHDR` on `M-A` and this step.
2. Raw read at `L - 1`, the leader length word; `n` := its bits 0-17.
   If `q >= n`, trap 12125 `SUBSCRIPT-OOB M-Q RMD XFLAD1-A` (the length
   word as `RMD`); the restart `XFLAD1-A` (12122) reruns this step.
3. The slot is at `L - (q + 2)`.

**MISC ARRAY-LEADER** (index at `sp`, array below; `XFLAD1`, 1715-1722).
The index must pass `TRAP-UNLESS-FIXNUM`, else trap 12115 `ARGTYP FIXNUM
PP 1`, nothing popped; the entry names no restart. Pop the index (`q` its
pointer), pop the array, `GAHDR`, the leader address. `TRANSPORT` read
at the slot; `t` := the typed pointer returned (`XFALDR-AREFI`). Deliver
by 6.6. Pops 2.

**MISC SET-ARRAY-LEADER** (value at `sp`, index, array). Pop the value
into `t` (typed pointer). Then as ARRAY-LEADER up to the leader address;
at its trap 12115 the value is popped already and is in `t`.
Write `t` (CDR code 0, the whole word) at the slot by the funnel's raw
write after the write test (`lm_write_tested`; the microcode's
`WRITE-MEMORY-DATA-START-WRITE` then `GC-WRITE-TEST`,
`XSET-ARRAY-LEADER-AREFI`, uc-array 1694-1699): the slot's old word is
not read and its CDR code is not kept. `t` stays the value. Deliver by
6.6. Pops 3.

**AREFI-NEW ARRAY-LEADER and SET-ARRAY-LEADER** (uc-array 210-218).
`q` := `k`. The SET form first pops the value into `t`. Pop the array,
`GAHDR`, the leader address (no fixnum check of `k`; step 2's bound
check applies), then the read or the
write as above, and deliver through `QMDTBD`. Pops 1 (read) or 2 (SET).

**MISC STORE-ARRAY-LEADER** (`(STORE-ARRAY-LEADER value array index)`,
index at `sp`; `XSALDR`, `XSALDR-AREFI`). As MISC ARRAY-LEADER up to the
leader address, with the value below the array: the index must pass
`TRAP-UNLESS-FIXNUM` (trap 12115, nothing popped); pop the index, pop
the array, `GAHDR`, the leader address (the `CALLS-SUB
STORE-ARRAY-LEADER` entry at 12073 names the row for the traps under
it). Then pop the value into `t` (typed pointer) and write it at the
slot as SET-ARRAY-LEADER does (CDR code 0, `lm_write_tested`; the slot's
old word is not read). At each trap the value is still on the stack, at
`sp` once the index and array are popped. `t` stays the value. Deliver
by 6.6. Pops 3.

**MISC STORE-ARRAY-LEADER, old AREFI form** (misc numbers 80-95, 120 to
137 octal: bits 4-5 = 1 select the leader, bit 6 the store; `AREFI`,
`AREFI-ARRAY-LEADER`, uc-array 131-152). Pop the array (typed pointer,
`M-A`); `GAHDR`; `q` := `k`, bits 0-3 of the misc number (0 to 15); the
leader address (no fixnum check; its traps 12121 and 12125); then
`XSALDR-AREFI` as above: pop the value into `t`, write it at the slot.
Deliver through `QMDTBD` (`AREFI-RETURN`, uc-array 181-184). Pops 2.
The value is on the stack at each trap. The read form (bit 6 clear,
`MISC ARRAY-LEADER`) never ran in the traced sessions and stays
`unverified` (16.13).

### 16.11 %INSTANCE-REF and SET-%INSTANCE-REF

An instance is a `DTP-INSTANCE` (23) word whose pointer addresses its
header, of data type `DTP-INSTANCE-HEADER` (24); the header's pointer
addresses the instance descriptor, whose word 2
(`%INSTANCE-DESCRIPTOR-SIZE`, the `size_word` of the `instance` size
entry in `strata/objects.dl`; qcom 1357) holds the instance's size in words,
header included. Slot `i`, 1 to size - 1,
is the word at the header's location plus `i`.

**The slot locative** (`XINSTANCE-LOC-1`, uc-call-return 2984-3001), for
the instance word `I` and the slot number `i`:

1. `TRANSPORT-HEADER` read at `pointer(I)`: the header `h` and its
   location `L`. If `h`'s data type is not `DTP-INSTANCE-HEADER`, trap
   4101 `DATA-TYPE-SCREWUP DTP-INSTANCE-HEADER` (no restart). `M-T` :=
   `I` with pointer `L` (the copied `VMA`).
2. Raw read at `pointer(h) + 2`; `z` := its pointer, the size.
3. If `i` is 0 (MISC forms only), trap 4105 `ARGTYP PLUSP M-1 1 NIL
   %INSTANCE-LOC` (no restart).
4. If `i >= z`, trap 4107 `SUBSCRIPT-OOB M-1 M-2 XINSTANCE-LOC-RESTART
   M-T` with `i` in `M-1` and `z` in `M-2`; the restart
   `XINSTANCE-LOC-RESTART` (4107) repeats this check.
5. The slot locative is the word of data type `DTP-LOCATIVE` (13) with
   pointer `L + i`.

**MISC %INSTANCE-REF** (index at `sp`, instance below; `XINSTANCE-LOC`,
2977-2983). Pop the index; `i` := its pointer, whatever its data type
(there is no type check). If the word now at `sp` is not `DTP-INSTANCE`,
trap 4074 `ARGTYP INSTANCE PP 0 XINSTANCE-LOC %INSTANCE-LOC`, restart
`XINSTANCE-LOC` (4073), after the index's pop: it checks the replacement
at `sp` and goes on, the index popped and kept in `M-1`. Pop the
instance; the slot locative. `TRANSPORT` read at it; `t` := the typed
pointer returned (`QCAR3`, the CAR step's list read). Deliver by 6.6.
Pops 2.

**MISC SET-%INSTANCE-REF** (value at `sp`, index, instance). Pop the
value (kept as `M-A`); then as %INSTANCE-REF up to the slot locative,
with the same trap entries (at them the value is popped too). Store the
value's typed pointer into the slot by the funnel's typed write of kind
`TRANSPORT-WRITE`, which keeps the slot's CDR code (`QRAR4`, uc-fctns
706-713). `t` := the value. Deliver by 6.6. Pops 3.

**AREFI-NEW %INSTANCE-REF and SET-%INSTANCE-REF** (uc-array 220-241).
`i` := `k + 1`, so step 3 cannot trap. The SET form first pops the value
(kept as `M-J`). If the word at `sp` is not `DTP-INSTANCE`, trap 10410
`ARGTYP INSTANCE PP 0 XINSTANCE-LOC %INSTANCE-LOC`, the instance not
popped. Its restart is the MISC routine's (4073), which in the CADR runs
the locative with `M-1` not yet set to `k + 1` and returns without the
delivery or the SET form's store; the runtime does not follow it: a
proceed of this trap stops `UNIMPLEMENTED` with a report (16.15 AQ4). Pop the instance; the slot locative. The read form: `TRANSPORT`
read at the slot, `t` := the typed pointer returned. The SET form: write
the value (CDR code 0, the whole word) at the slot by the raw write
after the write test, as SET-ARRAY-LEADER does; the slot is not read
first, so its CDR code is not kept and a forward in it is overwritten,
unlike the MISC form. `t` := the value. Deliver through `QMDTBD`. Pops 1
(read) or 2 (SET).

### 16.12 Traps and continuations

Every trap is the microcode's `TRAP` with the entry named above; the
trap package (design 8.3) takes it as 12.2 and 13.5 describe. `pc` is
past the instruction, and `sp` and memory are as the steps so far have
left them. The live values each site hands over:

| Row | Trap site | Resumes with | Live values |
|---|---|---|---|
| `CAAAR` to `CDDDR` | any step | the trapped step, the rest, the delivery | `t`; `M-A` the argument |
| `LENGTH` | a CDR step | that step, the loop, the delivery | `t`; `M-A` the argument; the count at `sp` |
| `LENGTH` | 7644 | `LENGTH`, from step 1 | the argument pushed back at `sp` |
| `MINUS`, `ABS`, `*MAX`, `*MIN` | as 16.6 | as 13.5 | `t`; `M-1` at a second-operand trap |
| AR-1 rows | 10275, 10303 | the routine's entry | none beyond the stack |
| AR-1 rows | 10456 | the decode, the read, the delivery | `M-A`, `M-Q` |
| AR-1 rows | 10473 | the decode from step 1 | `M-A`, `M-Q`, `M-S` (the rank) |
| AR-1 rows | `SUBSCRIPT-OOB` | the recheck, the read, the delivery | `M-A`, `M-B`, `M-E`, `M-Q`, `M-S` |
| AR-1 rows | `TRANS-TRAP` of a Q-array element | the read, the delivery (section 4.1) | as at the subscript trap |
| leader rows | 10767, 12121, 12125 | the restart's step (16.7, 16.10), the read or write, the delivery | `M-A`, `M-Q`; `t` the value (SET); the value at `sp` (STORE-ARRAY-LEADER forms); `M-B` (12121, 12125) |
| `MISC STORE-ARRAY-LEADER` | 12115 | none (the entry names no restart) | the index, array and value on the stack |
| leader rows | `TRANS-TRAP` of the slot read | the read, the delivery | `M-A`, `M-Q` and the slot address (`VMA`) |
| instance rows | 4074 | the restart 4073 | `M-1` the index (MISC); the value as `M-A` (MISC SET) or `M-J` (AREFI-NEW SET) |
| instance rows | 4107 | the check, the read or store, the delivery | `M-1`, `M-2`, `M-T`; the value as above |
| instance rows | `TRANS-TRAP` of the slot read (MISC and AREFI-NEW %INSTANCE-REF) | the read, the delivery | `M-T` the slot locative |
| AR-1, leader and instance rows | `TRANS-TRAP` of a header or descriptor read | 18.B5 | as 18.B6 |

`M-T` at the instance rows' reads and stores is the CADR's, so the
continuation and a stop report carry the same value:

* **The slot read.** `XINSTANCE-LOC` returns the slot locative in
  `M-T` (`POPJ-AFTER-NEXT` at `XINSTANCE-LOC-RESTART`, uc-call-return
  2999-3001), and the read is made from it (`QCAR3`, uc-fctns 28-31, for
  the MISC form; `AREFI-INSTANCE-NEW-1`, uc-array 237-240, for the
  AREFI-NEW form). `M-T` is set from the word read only by the
  instruction after the transport dispatch, which a trapping dispatch
  does not reach, as in the CAR step (12.2: `t` is the step's input at
  the trap); so at a `TRANS-TRAP` there `t` is the locative, and after
  the restart the replacement word becomes `t` (4.1 step 3).
* **MISC SET-%INSTANCE-REF's destination read.** The routine moves the
  locative to `M-S` and the value to `M-T` before `QRAR4` reads the slot
  (uc-call-return 2961-2967: `M-T` := `M-A` in the delay slot of the
  jump), so throughout the read and the store `M-T` is the value and
  `M-S` the locative. The read's dispatch is `TRANSPORT-WRITE` (uc-fctns
  706-708), which never traps `TRANS-TRAP`: `TRANS-TRAP` drops through
  for a write dispatch (uc-transporter 128-136; section 1's sources give `TRANSPORT-WRITE` no trapping outcome), so a
  `DTP-NULL`, `DTP-TRAP` or `DTP-FREE` slot is overwritten as section 5
  says. The read's other outcomes (a halt on `DTP-GC-FORWARD`, a stop on
  `DTP-SELF-REF-POINTER` or old space) report `t` as the value.
  `%INSTANCE-SET` (`XINSTANCE-SET`, 2969-2974) is out of these rows'
  scope.
* **AREFI-NEW SET-%INSTANCE-REF** reads nothing at the slot (16.11), so
  it has no transport outcome there.

A proceed of 10410 stops (16.11). The trap package also receives the
entries that annotate the same addresses or the calls around them, which
the error handler records to find and name the arguments, as 13.5 says
for `ARG-POPPED`: `ARG-POPPED` 12115 (`0 PP PP`), 12120 (`0 M-A M-Q`),
12121 (`0 M-Q`) and 12125 (`0 M-A M-Q`) in the leader address, and the
`ARG-POPPED` entries at each `ARGTYP` entry of 16.6; `CALLS-SUB` 12106
(`ARRAY-LEADER`), 12101 (`STORE-ARRAY-LEADER`, after SET-ARRAY-LEADER's
call of `XFLAD1`) and 4061 (`SET-%INSTANCE-REF`), which attribute a
trap inside the called routine to the row. All are in `strata/ucode.dl`.

The AREFI-NEW forms also carry their instruction's destination bits for
the delivery (the CADR keeps the instruction in `M-C` and the
instruction register). The entries that name no restart (10471, 4101,
4105, 10300, 10306, 12115) are reported by the error handler and cannot
be proceeded.

### 16.13 Stops, and what later packages give

Neither a stop nor a halt is guest-visible; the runtime reports the
row, the instruction's `pc` and the reason, with the state as at the
instruction's start (`pc` past it), as 13.9 says.

* **The indirect walk's own stops** (18.B4): an index or length of
  2^25 or more, a trap inside the walk.
* **Float and complex array elements** (16.8): stop `UNIMPLEMENTED`,
  S3.11.
* **The number class and the overflows of 16.6**: stop `UNIMPLEMENTED`,
  S3.11.
* **A write test that would copy a stack closure** (SET-ARRAY-LEADER,
  STORE-ARRAY-LEADER, SET-%INSTANCE-REF and their AREFI forms): stops
  as the typed write's does (allocator contract 7); an extra-PDL object is copied
  out.
* **Halts**: the halt types of `SKIP-IF-LIST` in LENGTH, a non-header
  word under `GAHDR`, and the halt class of 16.6.

Rows of the same fixtures left to later packages, which stay
`unverified` and stop `UNIMPLEMENTED` as an operation with no handler
does:

* **`QIND4 MAKE-STACK-CLOSURE`** and the other stack-closure rows of ND4
  make a stack closure in the frame: S3.5 (the closure callee type),
  with the extra-PDL and stack-closure write tests of S3.3a.
* **The old AREFI misc forms** (misc numbers below 128 decimal,
  `AREFI`, uc-array 131-188): the read forms (`MISC AR-1`, `MISC
  ARRAY-LEADER`, `MISC %INSTANCE-REF`) never ran in the traced sessions;
  `MISC AS-1` (12 boot executions) is 18.B3 and `MISC STORE-ARRAY-LEADER`
  (11) is 16.10; the rest stay `unverified`.

`LSH`, `ASH`, `*BOOLE`, `\`, `%LOGLDB`, `%LOGDPB` and the misc logical
rows are section 18 part A; the array stores, the multi-dimensional
rows and indirect arrays are part B; `*PLUS` to `*QUO` and `%DIV` are
`docs/microcode-notes/numbers-contract.md`.

### 16.14 Worked examples

Each starts with the instruction's operands on the stack, the last at
`sp`.

**AREFI-NEW AR-1 on an `ART-Q` array.** `060011 AR-1 D-PDL 11` (the
disassembler's `AR-1 (11) D-PDL`): `reg` 0,
`k` = 11 octal = 9, destination `D-PDL`. The word at `sp` is an array
pointer (data type 17) with pointer `P`. At `P` is the header `h` =
`(18 << 25) | (7 << 19) | (1 << 12) | 12` (`ART-Q`, rank 1, short
length 12, no leader). Pop the array. `m` is rank 1 and
`DTP-ARRAY-HEADER`, so `S` = 12 and `E` = `P + 1`; `q` = 9 < 12. Type 7:
`TRANSPORT` read at `P + 10`; suppose it holds a symbol pointer `X`
with CDR code 3. `t` := `X` (CDR code 0). `D-PDL` pushes `X` with CDR
code 3. Net stack effect 0.

**MISC COMMON-LISP-AR-1 on a string.** Stack: the array (`ART-STRING`,
rank 1, short length 5), then `FIX 2`. The index passes, `q` = 2; pop
both. `E + floor(2 / 4)` = `E`: the raw read gives `w` = `0x00636261`
(the bytes of `abc`). Bits 16-23 are `0x63`: `t` := the `DTP-CHARACTER`
word with pointer `0x63`. MISC `AR-1` on the same operands gives `FIX
0x63`.

**SET-%INSTANCE-REF by AREFI-NEW.** `020602 SET-%INSTANCE-REF D-IGNORE
3`: `reg` 6, `k` = 2, `i` = 3. Stack: the instance `I`, then the value
`v`. Pop `v` (`M-J`); the word at `sp` is `DTP-INSTANCE`; pop it.
`TRANSPORT-HEADER` read at `pointer(I)` gives the header at `L`; the
descriptor's word 2 gives the size, say 6; 3 < 6. Write `v` with CDR
code 0 at `L + 3` after the write test. `t` := `v`; `D-IGNORE` leaves
it. Pops 2.

**LENGTH of `(a b . c)`.** The cells are CDR-coded: `a` with CDR code
`CDR-NEXT`, then `b` with `CDR-NORMAL` and `c` in the word after it. Pop
x (a list); push `FIX 0`. CDR step on x: `CDR-NEXT`, `t` := the list at
the next word; count 1. CDR step on it: `CDR-NORMAL`, `t` := `c`, a
symbol; count 2. `c` is not a list: pop the count; `t` = `FIX 2`. Net
pops 1.

**ARRAY-LEADER without a leader.** `055430 ARRAY-LEADER D-PDL` (MISC
280) with the array and `FIX 0` on the stack, the array's header having
bit 17 clear: the index passes and both are popped, `GAHDR` reads the
header, and the leader address traps 12121 `ARRAY-HAS-NO-LEADER M-A
XFLAD1-RESTART`, with `sp` two lower than at the start and `t`
unchanged.

### 16.15 Unverified points

* **AQ1. The element types the boot and Listener read.** The S0.11
  trace records macroinstructions, not which array types AR-1 met, so
  16.8 specifies every type the dispatch names. Experiment: count, in
  the lockstep, the array types the AR-1, COMMON-LISP-AR-1 and leader
  rows meet over a boot. Default: as specified; the float types stop.
* **AQ2. Displaced arrays in these rows.** The displaced (not indirect)
  case of 16.7 rests on reading `DSP-ARRAY-SETUP`; no fixture has
  exercised it, and the world holds arrays displaced into A-memory and
  the video buffer (`docs/state-contract.md`). Experiment: a fixture
  over a displaced `ART-1B` or `ART-32B` array compares the element
  read; a fixture over an indirect array checks 18.B4. Default: as
  specified.
* **AQ3. The addresses of the subscript traps.** The entries 10277,
  10305, 10431 and 10436 are those placed after the call that checks the
  bound, which the trap finds by that call's return address. Experiment:
  a fixture with an out-of-bounds AR-1 in each form, run in the
  reference, comparing the error handler's message. Default: as given.
* **AQ4. The instance-type restart of the AREFI-NEW forms.** 10410
  names the restart of the MISC routine (4073, after its index pop).
  Reached from AREFI-NEW, it runs `XINSTANCE-LOC-1` with `M-1` not set
  (the AREFI-NEW routine sets it after the check) and without the return
  into the delivery, so the CADR's result depends on a stale register;
  the runtime stops instead (16.11). Experiment: a fixture whose
  AREFI-NEW `%INSTANCE-REF` meets a non-instance, proceeded in the
  reference, to see whether the error handler offers the proceed and
  what it leaves. Default: the stop.
* **AQ5. The SET forms' stores.** The AREFI-NEW and leader stores write
  the whole word with CDR code 0 and no destination read, and MISC
  SET-%INSTANCE-REF keeps the slot's CDR code (16.10, 16.11). The
  lockstep compares the slots after the fixtures' SET forms
  (`s011/body-4987`, `s011/body-11518`, `s011/body-160044678`).
* **AQ6. Traps not exercised.** No fixture has an argument-type,
  subscript, no-leader or bad-type trap in these rows; they rest on the
  microcode, as 13.11 AU6 says for section 13.

### 16.16 Catalog rows

`profiles/100/catalog/contracts.json` gives the 28 rows of 16.1 with
this section as their contract and status `specified`.

## 17. EQUAL and EQUALP (S3.10)

This section gives the structural comparisons: `EQUAL`, `EQUALP` and
`PUSH-CDR-IF-CAR-EQUAL`, which call one microcode routine, and the two
comparison primitives that routine uses and that are also misc rows of
their own, `%STRING-EQUAL` and `INTERNAL-CHAR-EQUAL`. No other row calls
the routine: in microcode 323 `XEQUAL` is entered only from its two misc
entries and from `PUSH-CDR-IF-CAR-EQUAL` (uc-macrocode 753).

The routine recurses on the CADR's micro-stack and, when that stack is
deep, finishes the comparison by calling a Lisp function through the
support vector. The call leaves the micro-stack on the special PDL as a
saved block (design 5.4), so the depth at which it happens, and what the
block holds, are guest-visible. 17.3 defines the depth without a
micro-stack; 17.7 defines the call.

Citations are as in section 16, with `uc-string`
(`sys/ucadr/uc-string.lisp`) and `uc-call-return`
(`sys/ucadr/uc-call-return.lisp`). Microcode addresses (continuation
tokens, error-table entries and restarts) are I-memory addresses in
octal, from `sys/ubin/ucadr.sym`, `strata/ucode.dl` `continuation_tokens`
(every token this section names, with its label and offset) and
`strata/ucode.dl` `error_table`; misc
numbers, data types and bit positions are decimal; character codes are
octal, as the microcode writes them.

### 17.1 Rows

| Row | Routine | Arguments (last at `sp`) | Result |
|---|---|---|---|
| `MISC 221` (335) `EQUAL` | `XEQUAL`, `X-EQUAL-EQUALP` (uc-fctns 911-1059) | first, second | `T` or `NIL` (17.4), or what a guest call returns (17.7) |
| `MISC 466` (722) `EQUALP` | `XEQUALP` (uc-fctns 907-909), the same routine, `XEQUALP-0`, `XEQUALP-1` (1064-1081) | first, second | as EQUAL |
| `QIND4 PUSH-CDR-IF-CAR-EQUAL` | `PUSH-CDR-IF-CAR-EQUAL` (uc-macrocode 742-760) | a list at `sp`; the operand by the address mode | 17.9 |
| `MISC 270` (416) `%STRING-EQUAL` | `XSTRING-EQUAL` (uc-string 248-311) | string1, index1, string2, index2, count | `T` or `NIL` (17.6) |
| `MISC 268` (414) `INTERNAL-CHAR-EQUAL` | `XCHAR-EQUAL` (uc-string 6-31), `FXGTPP`, `FIXGET` (uc-arith 8-24) | ch1, ch2 | `T` or `NIL` (17.5) |

The argument lists are `defmic` 90, 141, 143 and 354. In 17.4 `x` is the
second argument (the word at `sp`) and `y` the first. The routine's
mode, `EQUAL` or `EQUALP`, is the CADR's `M-C` (`T` for EQUAL, `NIL` for
EQUALP, uc-fctns 909-915). It is live across a trap. It does not survive a guest call: after one
it holds a call-state word and the comparison goes on in mode EQUAL
(17.8).

### 17.2 Shared definitions

**Delivery, pops, typed reads.** As 16.2. The two operands of a
comparison are named `x` and `y` after the registers that hold them,
`M-T` and `M-B`; which object is in which register changes at each list
level (17.4, C7), and it fixes the order of the reads, of the halt
checks, of the arguments of `%STRING-EQUAL` and of the guest call.

**Number types.** `DTP-FIX` (5), `DTP-EXTENDED-NUMBER` (6) and
`DTP-SMALL-FLONUM` (21) (`POPJ-IF-NOT-NUMBER`, uc-parameters
1795-1828). The **number-halt types** of that dispatch are `DTP-TRAP`
(0), the forwards `DTP-GC-FORWARD` to `DTP-BODY-FORWARD` (8-12),
`DTP-SELF-REF-POINTER` (27) and the unused codes 29-31; every other type
is not a number.

**Atom-halt types.** The dispatch `SKIP-IF-NO-ATOM` (uc-parameters
1388-1421) halts on `DTP-TRAP` (0), `DTP-NULL` (1), `DTP-FREE` (2),
`DTP-SYMBOL-HEADER` (4), `DTP-HEADER` (7), the forwards (8-12),
`DTP-ARRAY-HEADER` (18), `DTP-INSTANCE-HEADER` (24),
`DTP-SELF-REF-POINTER` (27) and the unused codes 29-31; it selects the
list path for `DTP-LIST` (14) and `NIL` for every other type.

**The case variable.** `ALPHABETIC-CASE-AFFECTS-STRING-COMPARISON`, the
forwarded A-memory word 69 (`state.json`; uc-parameters 721). "Case
matters" means its typed pointer is not `NIL`. The idle Listener image
holds `NIL` there.

**The support vector.** The word at `A-V-SUPPORT-ENTRY-VECTOR` (an
A-memory constant, `state.json`; 131400 octal in the band) plus `i` is
entry `i` (`REF-SUPPORT-VECTOR`, uc-call-return 86-89; the list is
`SUPPORT-VECTOR-CONTENTS`, `sys/cold/qdefs.lisp` 292-306). The entries
used here (`SVC-...`, uc-parameters 186, 193-194):

| `i` | Name | Entry in the System 100 band | Its function cell |
|---|---|---|---|
| 4 | `SVC-EQUAL` | the symbol `EQUAL` | `DTP-U-ENTRY` 450 octal (the misc row itself) |
| 12 | `SVC-EQUALP` | the symbol `EQUALP` | `DTP-U-ENTRY` 131 octal |
| 13 | `SVC-EQUALP-ARRAY` | the symbol `EQUALP-ARRAY` | a FEF (`sys/sys/qfctns.lisp` 628-638) |

`i` is decimal (the source assigns 4, 14 and 15 octal). The entries and
cells were read from the S0.7 v2 Listener image
(`/Volumes/Optaine/lispm/traces/s07v2-listener/listener.lmstate`) by
reading the words at 131400 octal plus `i` and each symbol's word 2. The runtime reads the entry each
time; it does not assume these contents.

**Character comparison** (`XCHAR-EQUAL-IGNORE-CASE`, uc-string 24-31).
For two 8-bit codes `c1` and `c2` (`%%CH-CHAR`, bits 0-7, `word.dl`):
they **match ignoring case** when `c1 XOR c2` is 40 and `c1` is a letter,
101 to 132 or 141 to 172 (`A`-`Z`, `a`-`z`). Only `c1` is tested; with the
XOR of 40 that makes `c2` the same letter in the other case.

### 17.3 Depth and the entry continuation

The CADR keeps the comparison's recursion on its micro-stack and tests
the stack pointer before each nested comparison of two cars
(`MICRO-STACK-PNTR-AND-DATA`, uc-fctns 943): the routine calls Lisp
instead of recursing when the value is greater than 10 shifted left
24. The functional source holds the stack pointer in bits 24-28 and the
top entry's return address in the low bits (uc-cold-disk 754 compares
it with `37_24. + 1 + BEG06`), and the top entry is never 0 there, so
the test is "pointer at least 10" (17.13 EQ1). The pointer counts the
entries above the base entry that the instruction loop pushes
(`QMLP`, uc-macrocode 9-13; `MLLV` treats pointer 1 as "nothing to
save", uc-call-return 556-557).

The runtime has no micro-stack. It keeps two numbers for a comparison
in progress:

* `d0`, the **entry depth**: the entries above the base when the routine
  is entered, fixed by how it was entered (the table below);
* `n`, the **level**: how many comparisons of two cars are pending, each
  of which is a CADR `CALL XEQUAL-0` whose return address, `XEQUAL-CDR`
  (6466), is on the micro-stack.

The CADR's pointer at the test is `d0 + n`. The pending pairs live on
the guest's regular PDL, two words a level (17.4, C7), as on the CADR;
the runtime runs the recursion as a loop over `n` with no host
recursion, so nothing of it is in host state across a guest call or a
trap. Since a nested comparison starts only when `d0 + n < 10`, `n` never
exceeds `10 - d0`.

**Entry continuations** (the micro-stack entries below the routine, a
closed set; each address is the return address of the call that
entered the routine):

| Entered by | `d0` | Token (octal) | What follows the result `r` |
|---|---|---|---|
| a MISC row with `D-IGNORE` | 0 | none (`D-MISC-DEST` code 0 falls through with no return address, uc-macrocode 489-491, 509) | `t` := `r`; the instruction ends |
| a MISC row with `D-PDL` | 1 | 444 `M-T-TO-STACK` (`MISC-TO-STACK`, 516-520) | push `r` with `CDR-NEXT` (6.6) |
| a MISC row with `D-RETURN` | 1 | 1530 `QMDDR` (`MISC-TO-RETURN`, uc-call-return 752-756) | return from the frame with `r` (14.8) |
| a MISC row with `D-LAST` | 1 | 665 `QMDDL` (`MISC-TO-LAST`, uc-macrocode 797-799) | push `r` with `CDR-NIL` and activate (6.5) |
| a call of the `DTP-U-ENTRY` of EQUAL or EQUALP (17.7) | 1 | 1530 `QMDDR` (`QME1` drops into `MISC-TO-RETURN`, uc-call-return 716-753) | return from the U-entry's frame with `r` |
| `PUSH-CDR-IF-CAR-EQUAL` | 1 | 641 (its `CALL XEQUAL`, uc-macrocode 753) | 17.9 step 5 |

The **result** of the routine is `r` when the level-0 comparison ends.
A comparison at level `n > 0` that ends with `r` hands `r` to the pending
comparison at level `n - 1` (17.4, C9).

### 17.4 The comparison

`XEQUAL-0` (uc-fctns 920-976), comparing `x` and `y` at level `n` in mode
`m`. The first step that decides ends the comparison with its result.

* **C1. Same object.** If `x` is `y` (12.2): `T`.
* **C2. EQUALP numbers and characters** (`XEQUALP-0`, `XEQUALP-1`). Mode
  EQUALP only.
  1. If `x`'s data type is a number-halt type, halt. If `x` is a number:
     if `y`'s type is a number-halt type, halt; if `y` is a number too,
     then if both are `DTP-FIX` the result is `NIL` (they differ, by C1),
     and otherwise (an extended number or a small flonum on either side)
     the comparison is the generic `=` (`QMEQL`, uc-arith 1353-1366),
     entered as "Numbers in C2 and C5" below says. If either is not a
     number, go on.
  2. If the data types differ: `NIL`.
  3. If both are `DTP-CHARACTER` (28): `T` if bits 0-7 of `x` and `y` are
     equal or the two codes match ignoring case (17.2), else `NIL`. (The
     routine pushes `y` and `x` and runs `INTERNAL-CHAR-EQUAL`, 17.5, on
     them; both pass its type checks, and its pops leave `sp` as it was.)
  4. Otherwise go to C4.
* **C3. EQUAL types.** Mode EQUAL only. If the data types differ: `NIL`.
  If both are `DTP-EXTENDED-NUMBER`, go to C5.
* **C4. Arrays and lists** (`XEQUALP-COMMON`). If the type is
  `DTP-ARRAY-POINTER` (17), go to C6. Otherwise dispatch on `x`'s type by
  `SKIP-IF-NO-ATOM`: an atom-halt type halts; `DTP-LIST` goes to C7;
  any other type gives `NIL`. So two distinct fixnums, characters (in
  EQUAL), symbols, small flonums, locatives, stack groups, instances or
  closures are not equal, whatever their contents.
* **C5. Extended numbers** (`XEQUAL-XNUM`, uc-fctns 993-1002). Read the
  headers (below). If their `%%HEADER-TYPE-FIELD` (bits 19-23) differ:
  `NIL`. Otherwise the comparison is the generic `=` of two extended
  numbers, entered as below. So EQUAL of a bignum and a flonum is `NIL`
  here, without reaching `=`.

**Numbers in C2 and C5.** Both hand the comparison to the generic `=`
of `docs/microcode-notes/numbers-contract.md` (6.1, 6.2, 6.4, 6.5) with one state:
`y` (the word in `M-B`) pushed at `sp + 1` as the operand `a`, `x` as
`t` (the operand `b`), and `M-A` = 4 (`ARITH-2ARG-EQUAL`, uc-arith 536).
C2 enters at `QMEQL` after dropping its own return into `XEQUALP-0`
(`XEQUALP-1`, uc-fctns 1074-1081); C5 pushes `y` and enters `QMEQL`'s
`D-NUMARG1` dispatch directly (uc-fctns 993-1002). Neither leaves a
token of its own on the micro-stack, so `=`'s result is the
comparison's result, and `=` pops `a` again (the word stays above `sp`).
The operands are reversed against `=`'s usual reading; the result does
not depend on the order. Outcomes:

* `T` or `NIL` in `t`: the comparison's result (numbers contract 6.2,
  5.5, 4.4).
* `=` reads each extended number it classifies again with its own
  transporting header read (`ARITH-XNM-ANY`, uc-arith 1949-1957, for
  `y`; for `x` the `b` paths of numbers contract 6.4, which an out-kind
  `y` skips, so `x` is then not read at all) and reads digits,
  a flonum's second word and a rational's parts at the address that read
  ended at (numbers contract 9.1). C5's own header reads serve only its
  type comparison; nothing is carried from them into `=`. The runtime
  passes the two words, not addresses, to the numbers code.
* A `TRANS-TRAP` outcome of one of `=`'s header reads: stop, as C5's and
  C6's header reads do (17.11). The CADR takes the trap with `y` popped
  and the routine's tokens on the micro-stack; the runtime keeps no
  continuation for it, as for C5's reads (17.13 EQ9).
* A halt-kind extended number that `=` classifies (numbers contract
  6.1, 6.4): halt (17.11).
* A bignum of section 11's unsupported shapes: that section's stop.
* A rational or complex operand: the call-out of numbers contract 6.5
  with code 4, `a` = `y` and `b` = `x` (6.5 item 2). Its token list is
  `6466` `n` times, then the entry token if there is one (17.3): the
  comparison at level `n` was called from the call before `XEQUAL-CDR` at each
  enclosing level (uc-fctns 946-948), and the `=` code inhibits
  `M-T-TO-CPDL` (numbers contract 6.5 item 3). The callee's value
  resumes as 17.8 says for an innermost 6466; at level 0 it goes to the
  entry token, or ends the instruction, as the row's result. As after
  every `D-MICRO` return, the rest of the comparison runs in mode EQUAL
  (17.8). Provisional: EQ10.
* **C6. Arrays** (`XEQUAL-ARRAY`, uc-fctns 1006-1059). Read the headers.
  Let `rx`, `ry` be their bits 12-14 (the rank) and `tx`, `ty` their bits
  19-23 (the array type; `x`'s header gives `rx` and `tx`).
  1. If `rx` != `ry`: `NIL`.
  2. If `rx` = 1, `tx` is 9 or 16 (`ART-STRING`, `ART-FAT-STRING`) and
     `ty` is 9 or 16: the string comparison of 17.6 with string1 `x`,
     string2 `y`, both indices 0 and count `NIL`, with case mattering in
     mode EQUAL and the case variable deciding in mode EQUALP. Its result
     is the comparison's.
  3. If `rx` = 1 and `tx` = `ty` = 1 (`ART-1B`, two bit vectors): the guest
     call of 17.7 to `SVC-EQUALP-ARRAY`, in either mode.
  4. Otherwise (rank not 1, or one-dimensional arrays that are not two
     strings and not two bit vectors): mode EQUAL gives `NIL`; mode EQUALP
     makes the guest call of 17.7 to `SVC-EQUALP-ARRAY`.
* **C7. Lists.** Push `x`, then `y` (raw pushes of the typed pointers,
  CDR code 0). Run the CAR step's list row (12.3, `QCAR3`) on `x`, giving
  `a`; then on `y`, giving `b`. If `d0 + n >= 10`, compare the cars by the
  guest call of 17.7 to `SVC-EQUAL` (mode EQUAL) or `SVC-EQUALP` (mode
  EQUALP), with `x` := `b` and `y` := `a`. Otherwise compare them at level
  `n + 1` from C1, with `x` := `b` and `y` := `a` (the CADR's
  `CALL XEQUAL-0`). Either way the result `r` of the cars goes to C8 at
  level `n`.
* **C8. The cdrs** (`XEQUAL-CDR`, `XEQUAL-DIFFERENT-CARS`). If `r` is
  `NIL`: `sp` := `sp - 2` (the pair is dropped) and the comparison's
  result is `NIL`. Otherwise pop `p` (the pair's `y`) and run the CDR
  step (12.4, `QCDR-SB`) on it, giving `e`; pop `q` (the pair's `x`) and
  run the CDR step on it, giving `f`; continue at C1 at the same level
  with `x` := `f` and `y` := `e`. Any `r` other than `NIL` counts as equal
  cars.
* **C9. Ending a level.** When the comparison at level `n` ends with `r`:
  if `n` = 0, the routine's result is `r` (17.3); otherwise C8 runs at
  level `n - 1` with `r`.

**Reading the headers** (`XEQUAL-READ-HEADERS`, uc-fctns 981-989): a
`TRANSPORT-HEADER` read at `pointer(x)`, then one at `pointer(y)`.
Their data types are not checked: whatever word the read returns, its
bits supply the fields. A `TRANS-TRAP` outcome stops `UNIMPLEMENTED`: 18.B5 gives restarts
for the header reads of 16.7 and 16.11, not for this one.

**The order of the operands.** At the top `x` is the second argument
(the word at `sp`) and `y` the first. A car comparison takes `x` from the
car of the pair's `y` and `y` from the car of the pair's `x`; a cdr
comparison takes `x` from the cdr of the pair's `x`. The cars are read
`x`'s first; the cdrs `y`'s first.

**Bounds.** Each level holds two PDL words, so the routine uses at most
`2 (11 - d0)` words of regular PDL before a guest call; its pushes stop
as section 1's pushes do (D6). The CADR can spend unbounded time in one
instruction here: it loops on lists circular in their cdrs, and lists
whose cars nest ten levels deep cost the product of the levels' lengths
(N^10 steps for N cells a level), taking sequence breaks at the CDR
step's read (`QCDR-SB`) meanwhile. A guest call does not end that
instruction when its callee runs without one: the band's `EQUAL` and
`EQUALP` are `DTP-U-ENTRY` cells whose callee is this routine run inline
(17.7), and its `D-MICRO` return resumes 6511 directly, so a circular
list at the guest-call depth loops through guest calls with no
instruction boundary.

The runtime takes sequence breaks at instruction boundaries only (12.15
U8), so the work budget of 3.2 bounds the routine's work in each
**macroinstruction**: every comparison step reads its operands through
the funnel, and the one count is kept, not reset, across every guest
call, inline callee and resume from a token list (17.8) inside the same
instruction (it is reset only at the start of a unit of work, 3.2).
However the calls nest, the funnel's `LM_MEM_WORK_LIMIT` stops the
routine `UNIMPLEMENTED` with 3.2's report and state, the report naming
the innermost token of a resumed list as the row (17.13 EQ8); a
comparison that ends below
the limit gets the result the CADR gets. Circularity in the cars
reaches the guest call at depth 10 and recurses through the guest call,
as on the CADR, until the regular or special PDL overflows or the
budget is spent.

### 17.5 INTERNAL-CHAR-EQUAL

`XCHAR-EQUAL`, `FXGTPP`, `FIXGET` (uc-string 6-12; uc-arith 8-24):

1. Pop ch2 into `t` (the whole word).
2. ch1, the word at `sp`, must pass `TRAP-UNLESS-FIXNUM` (13.3: `DTP-FIX`
   or `DTP-CHARACTER`), else trap 12654 `ARGTYP FIXNUM PP 0 FIXGET`,
   restart `FIXGET` (12654), which checks the word at `sp` again, ch2
   popped and in `t`.
3. Pop ch1. `t` must pass `TRAP-UNLESS-FIXNUM`, else trap 12656 `ARGTYP
   FIXNUM M-T 1 FIXGET0`, restart `FIXGET0` (12656), which checks `t`
   (the replacement) again; ch1 is kept in `M-1` as the whole word.
4. `c1` := bits 0-7 of ch1, `c2` := bits 0-7 of ch2 (font and bucky bits
   dropped). `t` := `T` if `c1` = `c2` or they match ignoring case (17.2),
   else `NIL`. The case variable is not read: case never matters here.

Deliver by 6.6. Stack effect: pops 2, then the delivery's. The entries
12654 and 12656 also carry `ARG-POPPED 0 PP M-T` (`strata/ucode.dl`).

### 17.6 %STRING-EQUAL

`XSTRING-EQUAL` (uc-string 248-311). As a misc row the case variable
decides whether case matters; called from C6 the mode decides (17.4).
Arithmetic on the lengths is on whole 32-bit words, as the microcode's
ALU does, and a comparison of two words is a signed 32-bit comparison.

1. Pop count into `M-J` (its typed pointer).
2. index2, at `sp`, must pass `TRAP-UNLESS-FIXNUM`, else trap 17463
   `ARGTYP FIXNUM PP 3 XSTRING-EQUAL`, restart `XSTRING-EQUAL` (17463),
   which checks the word at `sp` again, count popped and in `M-J`.
3. Pop index2; `q2` := its pointer. Pop string2 and take its active
   length as `ARRAY-ACTIVE-LENGTH` does (`XAAIXL`, uc-array 835-844: the
   array read of 16.5 step 5 by `GAHDR`, 16.7, with its trap 10767 and
   restart; the fill pointer, else the index length or the displaced
   length): `L2`, a `DTP-FIX` word. If the rank `D` is not 1, trap 17466
   `ARRAY-NUMBER-DIMENSIONS M-D 1 M-A` (no restart).
4. `c2` := `L2 - q2` (the word minus the pointer). If the array is
   displaced (bit 16 of the header), the displaced setup of 16.7 sets its
   data origin `E2` (an indirect array by the walk of 18.B4);
   otherwise `E2` is `GAHDR`'s `E`. Keep `q2`, `E2` and the header `h2`.
5. index1, now at `sp`, must pass `TRAP-UNLESS-FIXNUM`, else trap 17474
   `ARGTYP FIXNUM PP 1` (no restart).
6. Pop index1 (`q1`), pop string1 and take its active length `L1` as in
   step 3 (rank trap 17477, no restart); `c1` := `L1 - q1`; `E1` and `h1` as
   in step 4.
7. If `M-J` is `NIL`: if `c1` != `c2`, `t` := `NIL` and end; otherwise `k`
   := bits 0-24 of `c2`. Otherwise `M-J` must pass `TRAP-UNLESS-FIXNUM`,
   else trap 17503 `ARGTYP FIXNUM M-J 4` (no restart); if `M-J > c2` or
   `M-J > c1`, `t` := `NIL` and end; otherwise `k` := bits 0-24 of `M-J`.
8. If `k` = 0, `t` := `T`. Otherwise, for `i` = 0 to `k - 1`: read element `q1 + i` of string1 and element `q2 + i` of string2 by
   16.8 (the `AR-1` column, by each header's own type, from `E1` and
   `E2`); `m1`, `m2` := their pointers. If `m1` = `m2` they are equal; else
   if case matters they differ; else they are equal when bits 0-7 of `m1`
   and `m2` are equal or match ignoring case (`XCHAR-EQUAL-1-2`, uc-string
   17-31). The indices `q1 + i` and `q2 + i` are not reduced to 25 bits; an
   address that does not fit follows section 1's rule. At the first pair that differs `t` := `NIL` and end. If none
   differs, `t` := `T`.

Deliver by 6.6. Stack effect: pops 5, then the delivery's.

Notes:

* With fat strings and case mattering (EQUAL), all 16 bits of each
  character are compared, font included; with case not mattering
  (EQUALP with the variable `NIL`), only bits 0-7, case folded.
* The reads are not checked against the arrays: a start index above the
  length makes `c` wrap below the `DTP-FIX` tag, and a fill pointer above
  the index length reads past the data, as on the CADR. Each read is the
  funnel's and is bounded by section 1; `k` is below 2^25, so the loop is
  finite.
* The element read for a Q-type array (the `TRANSPORT` read of 16.8) has
  no continuation in this loop: a `TRANS-TRAP` outcome there stops
  `UNIMPLEMENTED`. The float types stop naming S3.11, as 16.8 says. The
  bad and unused array types reach a trap with no error-table entry at
  this call site (uc-string 292, 297): the runtime stops with a report.
  None of these is reachable from C6, which passes only strings.
* From C6 the CADR saves `M-C` and the case variable on the regular PDL,
  sets the variable to `T` in mode EQUAL, pushes the five arguments, runs
  this routine and restores both (uc-fctns 1026-1041). Nothing can observe
  the variable meanwhile (no guest call or sequence break is reachable
  inside; every trap reachable inside from C6, in the displaced setup
  or the indirect walk, is a stop (17.10, 18.B4); and the pushed words are above `sp` afterwards, which
  is not state: `docs/state-contract.md` X8). The runtime therefore
  passes "case matters" to the comparison and does not write the
  variable or push the words.

### 17.7 The guest call

`XEQUAL-SLOW-RECURSE` and `XEQUAL-ARRAY-BOTH-BITVEC` (uc-fctns 962-976,
1051-1059). A comparison at level `n` that calls Lisp (C6 steps 3 and 4,
C7):

1. Open a call block with destination `D-MICRO` (4): `P3ZERO`
   (uc-call-return 11-28) pushes the call state (destination 4, the
   deltas to `ipmark` and `ap` as section 14.2 computes them for `CALL`),
   then `FIX 0` and `FIX 0`, and sets `ipmark` to the address of the next
   word. (`lm_ucall_open`, S3.5.)
2. `TRANSPORT` read of the support vector entry `i` (4 `SVC-EQUAL`, 12
   `SVC-EQUALP`, 13 `SVC-EQUALP-ARRAY`): the function word `f`. A
   `TRANS-TRAP` outcome (a damaged vector) stops `UNIMPLEMENTED` naming
   the entry, with the three words of step 1 pushed.
3. Push `f` as a whole word (its CDR code as read), then `x`, then `y`
   (typed pointers, CDR code 0). The Lisp function receives `x` as its
   first argument and `y` as its second.
4. Activate the block with 2 arguments, leaving the current frame with
   the micro-stack saved (`MMCALL`, `MLLV`; `lm_ucall`, S3.5). The block
   the CADR saves, innermost entry first (the word `MLLV` writes lowest,
   with `%%SPECPDL-BLOCK-START-FLAG`), is the **token list**:
   * `SVC-EQUAL` or `SVC-EQUALP`: 6511 (the return of the `MMCALL` call,
     the instruction `JUMP XEQUAL-CDR`), then 6466 `XEQUAL-CDR` `n` times,
     then the entry token if there is one (17.3). Since this call happens
     at `d0 + n = 10`, the list always has 11 tokens.
   * `SVC-EQUALP-ARRAY`: 6572 (the return of its `MMCALL`, a `POPJ`), then
     6466 `n` times, then the entry token: `1 + n + d0` tokens, at most
     11.
5. When the callee returns to `D-MICRO`, S3.5 restores the block and
   resumes its innermost token with `t` := the value returned (17.8).
   The call returns to the run loop's dispatch rather than nesting: an
   inline callee (the U-entry of the band's `EQUAL`) and the resume
   both run from that loop, never from inside the routine's host frame,
   so guest calls that nest do not nest host frames (17.3's "no host
   recursion"; S3.5, 17.14). That dispatch is inside the instruction and
   is not an instruction boundary: 3.2's work count is kept, and no slice-budget,
   event or sequence-break check runs there.

With the function cells of the System 100 band, the callee of
`SVC-EQUAL` and `SVC-EQUALP` is the misc routine itself, entered through
its `DTP-U-ENTRY` (`QME1`, uc-call-return 716-753): it runs as a MISC
row with `D-RETURN` in the new frame, so with `d0` = 1 and the entry
token 1530, pops its two arguments as `y` then `x` (so its `x` is the
caller's `y`, a swap that changes no result), and returns through
`QMDDR`. `SVC-EQUALP-ARRAY` is a FEF and runs as macrocode. A
function word that is a symbol is called through its function cell, and
that cell's read and its traps are S3.5's (`QMRCL1`, uc-call-return
116-125). A callee that is an ordinary array reference (`QARYR`, an
array whose `%%ARRAY-NAMED-STRUCTURE-FLAG` is clear) is entered without
leaving the frame (`D-QMRCL` inhibits the `MLLV` in `MMCALL`'s delay
slot, uc-parameters 1476-1493): no block is written, and the `D-MICRO`
delivery returns into the same token list directly; S3.5 resumes it
without a special-PDL round trip. A named-structure array is not a
reference: `MMCALL`'s dispatch has I-ARG 0 (uc-call-return 2128), so `QARYR` runs the leave
itself (uc-array 742) and writes the block like any other callee
(callee contract 8 step 2, saving the tokens as callee contract 12.3
step 2 says).
A guest that
redefines `EQUAL` (or `EQUALP`, or `EQUALP-ARRAY`) gets its own
function called, and its value used as described in 17.8.

What the call writes is guest state: the call block and arguments on
the regular PDL above the pending pairs, the saved block on the special
PDL, the exit state and `%%LP-EXS-MICRO-STACK-SAVED` of the frame left,
and whatever the callee does. `MLLV` checks the special PDL for 32 words
of room first and traps 1365 `PDL-OVERFLOW SPECIAL` (uc-call-return
559-562); that check, the frame leave and the activation are S3.5's.

### 17.8 Resuming from a token list

A token list whose innermost token is 6511, 6572 or 6466 belongs to
this routine. S3.5 (at a `D-MICRO` return) and the trap package (at a proceed,
17.10) hand it here with `t`. The trap package hands it the routine's part of a trap site's list
(17.10) the same way, once the trapped step has finished, with `t` its
result. The runtime checks the shape before using it, since the
special PDL is guest-writable: either the one-token list 635, or a
body followed by nothing or exactly one entry token from the table of
17.3. The body is an innermost token (6511, 6572, 6461, 6464, 6471 or
6474) then a run of 6466 whose length is `n`, or a run of 6466 alone
whose length is `n` >= 1 (the list of C2's or C5's call-out). The entry token
is from the table of 17.3, which gives `d0`; `n` is at most `10 - d0`, and for
6511 the list has 11 tokens. Any other shape stops with a report naming
the block. `lm_equal_resume` (17.14) takes every shape. Then:

* **6511** (after a car comparison by the guest): C8 at level `n` with `r`
  := `t` and the pair at the top of the regular PDL, in mode EQUAL
  (below).
* **6466 innermost** (after the call-out of C2 or C5 at level `n`, 17.4):
  C8 at level `n - 1` with `r` := `t` and that level's pair at the top
  of the regular PDL, in mode EQUAL, as for 6511 at level `n - 1`.
* **6572** (after `SVC-EQUALP-ARRAY`): the comparison at level `n` ends with
  `r` := `t` (C9). Its result is whatever the function returned, which
  for the band's `EQUALP-ARRAY` is `T` or `NIL`.

* **6461, 6464, 6471, 6474** (after a trap in a step, 17.10): the step's
  result is `t`, and the comparison goes on as that row of 17.10 says,
  with `M-B` and `M-C` as the trap package restores them.
* **635** (after a trap in 17.9's CAR-and-CDR step, a list of that one
  token): the step's results as the trap package restores them (17.10's
  row), then 17.9 step 4.

The value can be any object; only "is it `NIL`" is tested in C8, and a
6572 result or a level-0 result is delivered as it is.

**The mode after a guest call.** Every return to `D-MICRO` delivers
through `QIMOVE-EXIT`, which dispatches on the returned frame's call
state held in `M-C` (uc-call-return 757-758, 803-805), so when 6511, 6572 or
an innermost 6466 resumes, `M-C` holds that call-state word (`DTP-FIX`, destination
4 and the block's deltas), not `NIL`. The runtime keeps that word as
`M-C`, and a later trap in the comparison saves it as it is.
The rest of the comparison, at this level and every enclosing one, runs
in mode EQUAL even when it began as EQUALP: strings compare with case
mattering, characters and numbers by C3, arrays other than strings and
bit vectors give `NIL`. The runtime reproduces this (17.13 EQ7).

### 17.9 PUSH-CDR-IF-CAR-EQUAL

`PUSH-CDR-IF-CAR-EQUAL` (uc-macrocode 742-760), an ND4 instruction (no
destination):

1. Fetch the operand by section 4 (`QADCM4`) into `t`; it is kept as the
   comparison's first argument (`M-B`).
2. If the word at `sp` is not `DTP-LIST`: pop it (raw), `t` := `NIL`, and
   the instruction ends.
3. Pop it into `t`; run the CAR-and-CDR step (12.5) on `t`, giving the car
   and the cdr (the step's sequence-break point is the CADR's only; U8).
4. Push the cdr (raw, CDR code 0, the word as the step leaves it), then
   the car, then the operand, and run the routine as EQUAL with entry
   token 641 (`d0` = 1): it pops `x` := the operand and `y` := the car.
5. With the result `r`: if `r` is not `NIL`, `t` := `r` and the
   instruction ends, the cdr left at `sp`. Otherwise pop the cdr and `t`
   := `NIL`.

Stack effect: the fetch's (PDL-POP pops 1); then pops 1, and pushes the
cdr when the list's car is EQUAL to the operand. `t` is the result (the
compiler's "indicators").

### 17.10 Traps and continuations

The routine's own steps trap only through the CAR and CDR steps of C7 and
C8 and a guest call (17.7). The argument and `GAHDR` traps of 17.5 and
17.6 occur only in those misc rows: C2 passes two characters, and C6
two array pointers whose headers it has just read without a trap
(`GAHDR` reads the same word again), of rank 1, with indices `FIX 0`
and count `NIL`. The reads C6's own do not cover are those of the
displaced setup of 16.7 for a displaced string: its two `TRANSPORT`
reads at `E + 1` and `E` give a `TRANS-TRAP` outcome on a descriptor
word the guest damaged (18.B5). (The traps of an indirect string's walk
are stops for every caller, 18.B4.) The CADR takes that trap inside `XSTRING-EQUAL`
called from `XEQUAL-BOTH-STRINGSP-2` (uc-fctns 1026-1041), with the
saved `M-C`, the saved case variable and the arguments not yet popped
on the regular PDL and the case variable set to `T` in mode EQUAL.
The runtime keeps none of these (17.6 notes), so from C6 a `TRANS-TRAP`
outcome of the displaced setup's two reads stops `UNIMPLEMENTED` with a report naming the
string and the address read, as C5's and C6's header reads do (17.4,
17.13 EQ9). As a misc row, 17.6 takes the same traps by 18.B5 and
18.B6. A trap inside the routine switches stack groups with the
micro-stack deep, so the CADR saves a block on the special PDL as at a
guest call (design 5.4): the step's own continuation (12.2), then the
routine's tokens. The trap package receives the continuation and writes
that block; a proceed resumes through 17.8's shape check, with these
sites:

| Trap site | Routine's tokens, innermost first | Resumes with | Live values |
|---|---|---|---|
| C7, the CAR step on `x` | 6461, 6466 (`n` times), the entry token | `a` := the step's result, then the CAR step on `y` | `M-T` (the step's input), `M-B` = `y`, `M-C`; the pair at `sp - 1`, `sp` |
| C7, the CAR step on `y` | 6464, 6466 (`n` times), entry | `b`; the depth test; C1 or 17.7 | `M-T`, `M-B` = `a`, `M-C`; the pair |
| C8, the CDR step on `p` | 6471, 6466 (`n` times), entry | `e`; pop `q`, its CDR step | `M-T`, `M-C`; `q` at `sp` |
| C8, the CDR step on `q` | 6474, 6466 (`n` times), entry | `f`; C1 | `M-T`, `M-B` = `e`, `M-C` |
| 17.5 12654, 12656 | none (misc row) | the restart named | `t` = ch2; `M-1` = ch1, the whole word (12656) |
| 17.6 17463 | none (misc row) | the restart named | `M-J` the count |
| 17.6 10767 in string2's `XAAIXL` (returns to 17466) | none (misc row) | `GAHDR` (10771), then step 3 | `M-J`, `M-Q` = `q2`, `M-A` |
| 17.6 10767 in string1's `XAAIXL` (returns to 17477) | none (misc row) | `GAHDR` (10771), then step 6 | `M-J`, `M-Q` = `q1`, `M-A`; `M-C` = `c2`, `M-I` = `q2`, `M-K` = `E2`, `M-ZR` = `h2` |
| 17.6 17466, 17474, 17477, 17503 | none (misc row) | no restart | as at 10767 for the same step |
| 17.9, the CAR-and-CDR step | 635 (the return of its `CALL CARCDR`) | the step, then 17.9 step 4 | `t`, `M-B` = the operand |
| 17.7 1365 | as at the guest call | S3.5 | S3.5 |

The tokens 6461, 6464, 6471 and 6474 are the return addresses of the
four `CALL-XCT-NEXT`s of C7 and C8 (uc-fctns 937-955), each two past
the call, since the instruction after a call with `XCT-NEXT` runs before
the callee. The CDR step's `BAD-CDR-CODE` names no restart; the error
handler reports it and the block is discarded when the frame is thrown
through.

`CALLS-SUB ARRAY-ACTIVE-LENGTH` and `ARG-POPPED 0 M-A` annotate the
`XAAIXL` call (uc-array 837-838) and name `ARRAY-ACTIVE-LENGTH` for a
`GAHDR` trap in 17.6, as the CADR's error handler shows it.

### 17.11 Stops and halts

Neither is guest-visible; the runtime reports the row, the
instruction's `pc` and the reason (13.9). Unlike 13.9, the state is as
the steps so far have left it: the pending pairs, a call block of 17.7
step 1 and any earlier guest call are not undone, since the machine does
not continue. `%STRING-EQUAL` and `INTERNAL-CHAR-EQUAL` stop with the
state as at the instruction's start, as 13.9 says.

* **The numbers contract's stop reasons** inside `=` (C2, C5): those
  of `docs/microcode-notes/numbers-contract.md` section 11, with this section's state
  rule above rather than that section's instruction start.
* **Header transport traps** in C5's, C6's and `=`'s header reads (17.4); in
  17.6 the reads of 16.7, with an indirect array, follow 18.B4 and 18.B5,
  except that from C6 a `TRANS-TRAP` outcome of the displaced setup's
  reads stops (17.10).
* **17.6's element reads** of a Q-type array that transport-trap, and of
  a bad array type (17.6 notes).
* **A token list of the wrong shape** (17.8).
* **Halts**: the number-halt types in C2, the halt kind of numbers
  contract 6.1 inside `=` (C2, C5), and the atom-halt types in C4;
  from C6, `GAHDR`'s halt in 17.6 (16.7) and the walk's step 2 halt
  (18.B4) on a word that is not a header, since C6 does not check the
  header's type.
  The CAR and CDR steps' halts are section 12's.

### 17.12 Worked examples

Each starts with the operands on the stack, the last at `sp`. Lists are
built of `CDR-NORMAL` cells unless said otherwise.

**EQUAL of two fixnums.** `FIX 5`, `FIX 5` (`EQUAL D-PDL`): `x` = `y`, C1:
`t` := `T`; push `T`. `FIX 5`, `FIX 6`: same type, not an extended number
or array; `SKIP-IF-NO-ATOM` on `DTP-FIX` gives `NIL`. EQUALP of the same
pair: C2 step 1, both `DTP-FIX`: `NIL`. EQUAL of `FIX 65` and the
character `#\A` (pointer 101 octal): types differ, `NIL`.

**EQUAL of `(A B)` and a copy.** Stack: `X` = `(A B)`, then `Y` = its copy.
The instruction is `EQUAL D-PDL` (`d0` = 1, token 444). Pop `x` := `Y`, `y` := `X`. Level 0, C7: push `Y`, push `X`;
the cars are `A` (of `Y`) and `A` (of `X`); `d0 + n` = 1 < 10: level 1 with
`x` = `A` of `X`, `y` = `A` of `Y`: C1, `T`. C9 hands `T` to level 0: C8
pops `X`, its CDR step gives `(B)`; pops `Y`, `(B)` of the copy; C1 on the
two `(B)` cells fails, C7 again (push, cars `B` and `B`, level 1 gives
`T`), C8: the cdrs are `NIL` and `NIL`: C1, `T`. Level 0 ends with `T`;
push `T` with `CDR-NEXT`. Net stack effect: pops 2, pushes 1.

**The depth.** `X` and `Y` are distinct lists nested 12 deep in their
cars, `((((((((((((Z))))))))))))`, with the same atom `Z`. With `D-PDL`
(`d0` = 1) the routine nests while `1 + n < 10`: levels 0 to 9 push their
pairs (20 words), and at level 9 the cars, two lists nested 2 deep, go
to the guest: `P3ZERO` pushes 3 words, the support vector's entry 4 (the
symbol `EQUAL`) and the two cars are pushed, and the block saved is
6511, 6466 nine times, 444. In the U-entry frame the routine starts
again with `d0` = 1 and finishes the two levels left without a further
call; `QMDDR` returns `T` to `D-MICRO`; the block comes back and 6511
resumes C8 at level 9. With `D-IGNORE` (`d0` = 0) the routine nests one
level further: the call is made at level 10, its block 6511 and 6466 ten
times.

**Strings and case.** `"abc"` and `"ABC"`, two `ART-STRING` arrays of
length 3 with no leader. EQUAL: C6, rank 1 and both type 9: 17.6 with
case mattering. `c1` = `c2` = `FIX 3`, `k` = 3; the first characters 141
and 101 differ and case matters: `NIL`. EQUALP with the case variable
`NIL`: 141 XOR 101 = 40 and 141 is a letter: equal; likewise `b` and
`c`: `T`.

**EQUALP of characters.** `#\a` (pointer 141) and `#\A` (pointer 101):
not the same object, not numbers, same type `DTP-CHARACTER`: they match
ignoring case, `T`. With font bits set in one of them (pointer 1141),
bits 0-7 are still 141: `T`. EQUAL of the same pair: `NIL`.

**PUSH-CDR-IF-CAR-EQUAL.** The word at `sp` is `((1 2) . R)`, the
operand `(1 2)` (another list with equal elements). Pop the list; the
CAR-and-CDR step gives the car `(1 2)` and the cdr `R`; push `R`, the car
and the operand; EQUAL (token 641) gives `T`: `t` := `T`, `R` left at
`sp`. Had the car been `(1 3)`: the result is `NIL`, `R` is popped, `t` =
`NIL`. Had the word at `sp` been `NIL`: it is popped and `t` := `NIL`.

### 17.13 Unverified points

* **EQ1. The depth test.** That `MICRO-STACK-PNTR-AND-DATA` puts the
  pointer in bits 24-28 rests on `BEG06` (uc-cold-disk 754); that the
  pointer at a misc routine is 1 (0 for `D-IGNORE`) rests on the
  dispatch's push and fall-through bits and the comments of uc-macrocode
  485-491 and 509. Together they put the guest call at `d0 + n` = 10.
  Experiment: a fixture running EQUAL and EQUALP with `D-PDL` and
  `D-IGNORE` on lists nested 9 to 12 deep in their cars, compared in
  the lockstep at the first frame entered (its depth on the PDL and the
  saved block). Default: as specified.
* **EQ2. The block at a guest call.** The tokens 6511 and 6572 and the
  count of 6466 follow from the routine's calls and `MLLV`
  (uc-call-return 556-577); no export has caught one. Experiment: the
  same fixture, exporting the special PDL while the guest EQUAL runs (a
  breakpoint in the U-entry call is not available; stop the run at the
  first instruction of `EQUALP-ARRAY` on two bit vectors instead, whose
  frame is a FEF). Default: as specified.
* **EQ3. The trap-site tokens.** 6461, 6464, 6471 and 6474 assume the
  return address of a `CALL-XCT-NEXT` is two past the call, which the
  code needs to work (the instruction after the slot is the
  continuation). Experiment: a list whose cdr cell holds a `DTP-NULL`
  word, compared by EQUAL, the trap taken and the special PDL exported.
  Default: as specified.
* **EQ4. The U-entry callee.** That the guest call of the band's
  `EQUAL` re-enters the routine with `d0` = 1 and token 1530 rests on
  `QME1` (uc-call-return 716-753); S3.5 specifies the U-entry call.
* **EQ5. Coverage.** The traced sessions execute EQUAL 77 times,
  `%STRING-EQUAL` 57, `INTERNAL-CHAR-EQUAL` 150, EQUALP once and
  PUSH-CDR-IF-CAR-EQUAL once (`frequency.txt`); none is known to reach a
  guest call, an array other than a string, or a trap. The lockstep
  counts the C-steps taken. Default: as specified.
* **EQ6. 32-bit length arithmetic in 17.6.** The wrap of `c` below the
  tag for a start index past the length is read from the ALU
  operations; no fixture has one. Experiment: `%STRING-EQUAL` with
  index1 above the length and count `NIL`, in the reference. Default: as
  specified.
* **EQ7. EQUALP after a guest call runs as EQUAL.** Read from the
  return path (17.8); it looks like a CADR defect, and the runtime keeps
  it because the guest sees the result. Experiment: EQUALP with `D-PDL`
  of two lists nested 11 deep in their cars whose last cdrs hold `"abc"`
  and `"ABC"`, run in the reference: `NIL` confirms (the same lists nested
  3 deep give `T`). Default: as specified (mode EQUAL after the call).

* **EQ8. The work budget.** The budget of 3.2 (2^24 - 1 work units
  per instruction) is the runtime's; the CADR has none and finishes any
  comparison that ends, however long. A comparison reads each of its
  two operands' words at least once, so one that reaches the limit
  compares structures of about 2^23 words each, or circular ones; no
  System 100 comparison that large is known. Experiment: none against
  the reference, which loops where the budget stops; a runtime fixture
  comparing two circular lists, at depth 0 and at the guest-call depth,
  confirms the stop, and 3.2's experiment measures the largest count a
  traced comparison reaches. Default: as specified.
* **EQ9. A transport trap in C6's displaced setup.** What the CADR
  saves for it (the token block of `XSTRING-EQUAL`'s callers and the
  PDL words of 17.6's notes) is read from the source, not observed.
  Experiment: in the reference, EQUAL of two displaced strings, one
  whose displacement word was overwritten with a `DTP-NULL` word,
  exporting the stack group at the trap. Default: the stop of 17.10;
  should a band be found to reach it, the site gets a continuation that
  pushes those words and sets the variable when the trap is taken.
* **EQ10. The call-out of C2 and C5.** The token list (`6466` `n`
  times, then the entry token) and the resume at 17.8's innermost 6466
  are read from the source (uc-fctns 946-948, 1074-1081; uc-arith
  1981-1993, 1999-2012), not observed, and so is `M-C` at that resume:
  the call-state word of the call-out's frame (`DTP-FIX`, destination 4
  and the deltas of the block 6.5's `lm_ucall_open` makes, computed as
  17.7 step 1 does), which a later trap saves. Experiment: in the reference,
  EQUALP of `(LIST (LIST 1//2))` with a fresh copy, and EQUAL of `1//2`
  with `1//2` at level 0, exporting the stack group at the call-out's
  `D-MICRO` return and the result. Default: the runtime stops
  `UNIMPLEMENTED` naming numbers contract 6.5 before the call is opened,
  with the state as the steps have left it (17.11), which is what the
  runtime does wherever the micro-to-macro call of numbers contract 15
  is not available.

### 17.14 Dependencies

* **S3.5** (`docs/microcode-notes/callee-contract.md` 12.3):
  * `lm_ucall_open(vm)`: `P3ZERO`; push the call state with destination
    4 and the deltas of 14.2, then `FIX 0` twice, and set `ipmark`.
  * `lm_ucall(vm, nargs, tokens, ntokens)`: `MMJCALL`, as callee
    contract 12.3 states it: the `D-RETURN` form when the innermost
    token is 1530, then activation of the open block whatever the
    function word is, its leave the micro leave `MLLV` that saves the
    token list as a micro-stack block (its special-PDL check and trap
    1365).
  * The U-entry callee (callee-contract section 3 step 9) runs the
    routine with `d0` = 1 and token 1530, as a MISC with `D-RETURN`:
    `lm_misc_apply(vm, n, r, D-RETURN)`, whose delivery is the frame's
    return.
  * A `D-MICRO` return restores the block and calls
    `lm_equal_resume(vm, tokens, ntokens, t)` (17.8) when the innermost
    token is 6511 or 6572, from the run loop and not nested in the
    routine's host frame (17.7 step 5); the callee contract leaves this continuation
    to S3.7 (`docs/microcode-notes/stack-group-contract.md`).
* **The trap package** (design 8.3) and **S3.7** (stack-group switch):
  write a trap site's token list (17.10) as the saved block, and hand a
  proceed's block back through `lm_equal_resume`. Every token this
  section names is an entry of `strata/ucode.dl` `continuation_tokens`, the
  registry stack-group contract 7.4 runs tokens by.
* **Numbers contract**: the generic `=` of C2 and C5 (6.1-6.5, 9.1),
  taking the two words as 17.4 gives them and returning `T` or `NIL`,
  a halt, a stop, or its call-out (6.5, `lm_ucall` with the token list
  of 17.4).

### 17.15 Catalog rows

`profiles/100/catalog/contracts.json` gives the five rows of 17.1 with
this section as their contract and status `specified`.

## 18. Misc primitives (S3.10, second group)

This section gives the second group of misc primitives the lockstep
boot needs after section 16, in two parts. Part A is the second fixnum
group: the remainder `\`, the shifts `LSH` and `ASH`, `*BOOLE`, the raw
byte rows `%LOGLDB` and `%LOGDPB`, and the misc forms of the logical
rows. Part B is the second array group: the element stores (`SET-AR-1`
and its AREFI-NEW form, `AS-1`), the two- and three-dimensional reads
and stores, indirect arrays, and the restart of a `TRANS-TRAP` in an
array or instance header read, which section 16 left as stops. Part B
uses 16.7's header decode and 16.8's element read by reference and adds
the element store table.

Conventions are those of section 16: misc numbers are the catalog's
(decimal) with the octal `DEFMIC` number after them; error-table entries
are named by their I-memory address in octal, their name and their
arguments as `strata/ucode.dl` `error_table` gives them; restarts by their
target and address; citations as in sections 13 and 16, adding
`uc-transporter` (`sys/ucadr/uc-transporter.lisp`).

**Dependencies.** Part A's bignum and flonum paths belong to
`docs/microcode-notes/numbers-contract.md` (S3.11), which lists those of `\`, `ASH`, the
logical rows and `*BOOLE` among its open items; until they are specified
the runtime stops there (18.A2). Part B needs `lm_write_tested`
(allocator contract 12: the raw write followed by the GC write test,
which may copy an extra-PDL object) and `lm_mem_write` (the raw write with no
test), and the trap package (design 8.3) saving and restoring `VMA`
(`SG-SAVED-VMA`) across a `TRANS-TRAP`, so a header read resumes at the
address it read (`docs/state-contract.md` D1). Every trap of both parts
needs the trap package to keep the registers its continuation names
(18.A9, 18.B6) across the error handler.

### 18.A1 Rows

| Row | Routine | Arguments (last at `sp`) | Result |
|---|---|---|---|
| `MISC 238` (356) `\` | `XREM` (uc-arith 247-256), `GET-FIX-OR-BIGNUM` (328-379), `ASSURE-BIGNUM` (383-393), `DIV` (42-60) | a, b | the remainder of `a / b`, sign of `a` (18.A3) |
| `MISC 277` (425) `*LOGAND` | `XMAND` (uc-logical 118-132) | a, b | `a AND b` |
| `MISC 278` (426) `*LOGXOR` | `XMXOR` (156-170) | a, b | `a XOR b` |
| `MISC 279` (427) `*LOGIOR` | `XMIOR` (137-151) | a, b | `a OR b` |
| `MISC 232` (350) `LSH` | `XLSH` (uc-logical 36-63), `XLSH-ZERO` (uc-fctns 1329-1334) | n, nbits | logical shift of the 25-bit pointer (18.A5) |
| `MISC 446` (676) `ASH` | `XASH` (uc-logical 321-370), `ASHDPB` (uc-fctns 1449-1475) | n, nbits | arithmetic shift (18.A6) |
| `MISC 234` (352) `*BOOLE` | `XBOOLE` (uc-logical 174-195) | fn, a, b | the boolean function `fn` of a and b (18.A7) |
| `MISC 203` (313) `%LOGLDB` | `XLLDB`, `XLLDB1` (uc-fctns 1198-1221) | ppss, word | a byte of the word's pointer, up to 25 bits (18.A8) |
| `MISC 204` (314) `%LOGDPB` | `XLDPB` (uc-fctns 1391-1403), `I-DPB` (1364-1380) | value, ppss, word | the word with a byte of its pointer replaced (18.A8) |

The argument lists are `defmic` 70-71, 103, 105, 109, 150-152 and 330;
`*LOGAND` to `*LOGIOR` are the `DEFMIC` names `M-LOGAND`,
`M-LOGXOR`, `M-LOGIOR` (`defmic` 150-152), the two-argument forms the
compiler otherwise emits as ND1 (`defmic` 503-505). `*PLUS`, `*DIF`,
`*TIMES`, `*QUO` (`MISC 273` to `276`) and `%DIV` (`MISC 305`) are
specified with the other generic arithmetic in `docs/microcode-notes/numbers-contract.md`.
The catalog counts no execution of `MISC 277` to `279` in the traced
sessions; `\` ran 402773 times in the
boot, `ASH` 417, `LSH` 346, `%LOGDPB` 187, `%LOGLDB` 28 and `*BOOLE` 7.

### 18.A2 Shared definitions

Delivery, pops and continuations are as 16.2: every row is a MISC row
and delivers `t` by section 6.6. Values, packing (`FIXPACK-T`,
`FIXPACK-P`, `RETURN-M-1`), the operand classes (`D-NUMARG`,
`D-NUMARG1`, `D-FIXNUM-NUMARG2`, `TRAP-UNLESS-FIXNUM`), the `ARGTYP`
entries and their `ARG-POPPED` companions, `DIVIDE-BY-ZERO` (12732) and
the stops are 13.2, 13.3, 13.5 and 13.9; this section uses them by name.
"Pointer of" a word means its bits 0-24 as an unsigned number `u`, 0 to
2^25 - 1; "value of" means 13.2's sign-extended value `x`. Every result
here is a `DTP-FIX` word with CDR code 0 unless a step says otherwise.

**Run-time byte instructions.** LSH, ASH, `*BOOLE`, `%LOGLDB` and
`%LOGDPB` build part of their next microinstruction from data
(`OA-REG-LOW`, uc-logical 4-33): a byte length and rotation for LDB and
DPB, an ALU function for `*BOOLE`. The runtime builds no instruction; it
computes the closed forms given below, which are what those instructions
produce for every operand the steps let through. Where an operand would
put bits outside the fields the routine means to set, the result is not
defined by the sources and the runtime stops (18.A8, 18.A12 FQ2). The
closed forms are written for 32-bit two's-complement words; a C
implementation clamps every shift count below 32 as each subsection
says and makes right shifts of negative values explicit (a C right shift
of a negative signed value is implementation-defined, and a shift by 32
or more is undefined). Every closed form, and the products and sums of
18.B3, is computed in unsigned 32-bit arithmetic, which is exact modulo
2^25 because 2^25 divides 2^32 (`MPY` keeps the same low 32 bits for
signed and unsigned operands); a left shift of a negative value is
written as a multiplication.

**The S3.11 exits.** Each row below that reaches a bignum, a flonum, a
ratio or an overflow stops `UNIMPLEMENTED` naming S3.11, with the state
of 13.9 for a misc instruction: the state at the instruction's start,
`pc` past it, nothing popped, pushed or stored, nothing allocated.
The bignum paths of `\`, ASH, `*BOOLE` and the logical rows belong to
`docs/microcode-notes/numbers-contract.md` (S3.11), which lists them among its open
items.

### 18.A3 `\` (remainder)

`XREM` (`(\ a b)`; b at `sp`, a below it):

1. Pop b into `M-T` and a into `M-C`, each the whole word, CDR code kept
   (`GET-FIX-OR-BIGNUM`, uc-arith 328-333); both pops happen before any check. `sp` is two lower.
2. Classify b, then a, each by its data type alone, CDR code ignored:
   * `DTP-FIX` (5) or `DTP-CHARACTER` (28): the value of 13.2 (b's to
     `M-2`, a's to `M-1`; uc-arith 334-345).
   * `DTP-EXTENDED-NUMBER` (6): the microcode reads the object's header
     (`TRANSPORT-HEADER`) and takes the bignum remainder routines, or traps
     13301 for a non-bignum header (a flonum, a ratio). The runtime stops
     `UNIMPLEMENTED` naming S3.11, state as 18.A2 says.
   * Any other data type, the halt types of 13.3 and `DTP-SMALL-FLONUM`
     (21) included: trap 13273 `ARGTYP (FIXNUM BIGNUM) M-I NIL`
     (`ASSURE-BIGNUM`, uc-arith 383-386) with the offending argument in
     `M-I`. The entry names no restart; the error handler reports it and
     cannot proceed. Both arguments are popped; the `ARG-POPPED` entry of
     the call site (13257 for b, 13251 for a; both `0 M-C M-T`) tells the
     error handler where they are: a in `M-C`, b in `M-T`.
   b is checked first: a wrong a is reported only when b passed.
3. Both fixnum class: divide (`REMAINDER-FIX-FIX`, `DIV`, uc-arith
   42-60). A zero `y` (b's value) traps 12732 `DIVIDE-BY-ZERO` (13.5),
   both arguments popped, `t` = b. Otherwise the remainder `r` has the
   magnitude of `|x| mod |y|` and the sign of `x` (`DIV` 53-55: "negative
   dividend => negative remainder"): `r = x - y * trunc(x / y)`, which is
   C99's `x % y` on 32-bit integers. `|r| < |y|`, so `r` always fits.
4. `t` := `DTP-FIX` with pointer bits 0-24 of `r` (`XREM1`, 254-256), CDR
   code 0. No range check is made or needed.

Stack effect: pops 2 in every case that completes or traps, then the
delivery's. `-2^24 \ -1` is 0; the quotient's overflow (13.4) does not
arise because the quotient is discarded.

### 18.A4 *LOGAND, *LOGXOR and *LOGIOR

These are the misc forms of 13.4's logical ND1 rows. Each entry pops b
into `t` (its typed pointer, CDR code 0; uc-logical 119, 138, 157) and
falls into the same routine as the ND1 row (`QIAND0`, `QIXOR0`,
`QIIOR0`): classify a (the word now at `sp`) by `D-NUMARG1`, pop it
(the fixnum case pops before the next check), classify `t` by
`D-FIXNUM-NUMARG2`, and leave the bitwise result in `t` with CDR
code 0 (13.3, 13.4 steps 2-4). The entries and restarts are those of
13.5's table for `LOGAND`, `LOGXOR` and `LOGIOR`. At an `a`-wrong trap b
is popped and in `t`, a at `sp`; at a `b`-wrong trap both are popped and
a's value is in `M-1`. The routine pushes nothing: the push of 13.4 step
5 is `QIAND`'s (`M-T-TO-CPDL`), which the misc entry does not run.
Deliver `t` by 6.6. The number class (the bignum boolean routine) stops
`UNIMPLEMENTED` naming S3.11; the halt class halts. Stack effect: pops
2, then the delivery's.

### 18.A5 LSH

`XLSH` (`(LSH n nbits)`; nbits at `sp`, n below it):

1. nbits must pass `TRAP-UNLESS-FIXNUM` (13.3), else trap 12272 `ARGTYP
   FIXNUM PP 1 XLSH`, nothing popped; restart `XLSH` (12272).
2. Pop nbits; `k` := its pointer (unsigned, 0 to 2^25 - 1), kept in
   `M-K`.
3. n, now at `sp`, must pass `TRAP-UNLESS-FIXNUM`, else trap 12274
   `ARGTYP FIXNUM PP 0 XLSH0`, nbits popped and `k` in `M-K`; restart
   `XLSH0` (12274), which checks the replacement at `sp` and goes on with
   `M-K`.
4. Pop n; `u` := its pointer. With `k` read as a 25-bit signed count
   (bit 24, `%%Q-BOXED-SIGN-BIT`, set means a right shift of `m = 2^25 -
   k` places):
   * `0 <= k <= 24`: `t` := `FIX ((u << k) mod 2^25)` (`LSH-LEFT`, 48-54:
     a DPB of n's low `25 - k` bits at position `k` into `DTP-FIX`).
   * `1 <= m <= 24`: `t` := `FIX (u >> m)`, a logical shift of the 25-bit
     pointer, zero-filled from bit 24 (`XLSH1`, 56-63: an LDB of `25 - m`
     bits at position `m`).
   * Otherwise (`k` from 25 to 2^24 - 1, or `m` above 24): `t` := `FIX 0`
     (`XLSH-ZERO`).

The shift counts in the closed form are at most 24. LSH has no number
class and no bignum exit: a word of any other type traps at step 1 or 3,
and the result always fits. Stack effect: pops 2, then the delivery's.

### 18.A6 ASH

`XASH` (`(ASH n nbits)`; nbits at `sp`, n below it):

1. nbits must pass `TRAP-UNLESS-FIXNUM`, else trap 12535 `ARGTYP FIXNUM
   PP 1 XASH`, nothing popped; restart `XASH` (12535).
2. Pop nbits; `c` := its value (13.2), kept in `M-1` and `M-2`.
3. Classify n, now at `sp`, by `D-NUMARG` (13.3): a wrong type traps
   12540 `ARGTYP NUMBER PP 0 XASH1`, nbits popped, `c` in `M-2`; restart
   address 12540 (error-table restart `XASH1`, distinct from the code
   label `XASH1` of step 5), which classifies the replacement at
   `sp` and goes on with `M-2`. The number class (a bignum shift,
   `BIGASH`, or a flonum) stops `UNIMPLEMENTED` naming S3.11; the halt
   class halts.
4. Pop n; `x` := its value.
5. `c <= 0` (right shift; uc-logical 334-344): `r`
   := `x` shifted right arithmetically by `min(-c, 31)` places, the sign
   copied in from the left: `floor(x / 2^min(-c, 31))`. So `c <= -25`
   gives 0 for `x >= 0` and -1 for `x < 0`, and `c` = 0 gives `x`. `t` :=
   `FIX r` (`FIXPACK-T`; `r` always fits).
6. `1 <= c <= 6` (`XASH2`, then `ASHDPB`, uc-fctns 1449-1475): `r` := `x *
   2^c`, exact in 32 bits. If `r` lies in the fixnum range, `t` := `FIX
   r` (`XDPB1`, `RETURN-M-1`); otherwise the microcode makes a bignum:
   stop `UNIMPLEMENTED` naming S3.11. (The microcode pushes n back as a
   fixnum and DPBs its low 24 bits at position `c` into a background of
   sign bits; that equals `x * 2^c`.)
7. `c >= 7`: the microcode takes the bignum DPB path (`XASH2`'s branch to
   `ASHDPB1`, `ASHDPB2`, `BIGNUM-DPB-CLEANUP`), which allocates a bignum
   whatever `x` is, even when the result would fit (`(ASH 1 7)`, `(ASH 0
   10)`): stop `UNIMPLEMENTED` naming S3.11 (18.A12 FQ4).

Stack effect: pops 2, then the delivery's.

### 18.A7 *BOOLE

`XBOOLE` (`(*BOOLE fn a b)`; b at `sp`, a below it, fn below a):

1. Pop b into `M-T` and a into `M-A` (typed pointers, CDR code 0).
2. fn, now at `sp`, must pass `TRAP-UNLESS-FIXNUM`, else trap 12370
   `ARGTYP FIXNUM PP 0 XBOOLE` with a in `M-A`, b in `M-T`; restart
   `XBOOLE` (12370), which checks the replacement at `sp` and goes on.
3. Pop fn; `f` := its pointer bits 0-3 (`DPB M-B OAL-ALUF`: the ALU
   function field is 4 bits, `OAL-ALUF`, uc-parameters 275), kept in
   `M-S` as the field value `f << 3`. Push a back (raw push of `M-A`, CDR
   code 0).
4. Classify a, at `sp`, by `D-NUMARG1`: a wrong type traps 12374 `ARGTYP
   (FIXNUM BIGNUM) PP 1 XBOOLE1`, with fn popped, a pushed back, b in `t`
   and `M-S` set; restart `XBOOLE1` (12374). Pop a; `x` := its value
   (`M-1`).
5. Classify b, in `t`, by `D-FIXNUM-NUMARG2`: a wrong type traps 12376
   `ARGTYP (FIXNUM BIGNUM) M-T 2 XBOOLE2`, a popped and `x` in `M-1`;
   restart `XBOOLE2` (12376). `y` := b's value (`M-2`).
   The number class of step 4 or 5 (the bignum routine `BBOOLE`, or a
   flonum) stops `UNIMPLEMENTED` naming S3.11; the halt class halts.
6. `r` := the CADR ALU's boolean function `f` with the A operand `x` and
   the M operand `y` (uc-logical 193-195; function codes `sys/cadsym.lisp`
   264-279, meanings `doc/cons.text` 1600-1620). Bit by bit, `f`'s bit 0
   selects `x AND y`, bit 1 `(NOT x) AND y`, bit 2 `x AND (NOT y)`, bit 3
   `(NOT x) AND (NOT y)`; `r` is the OR of the selected terms:

   | `f` | CADR name | `r` |
   |---|---|---|
   | 0 | `SETZ` | 0 |
   | 1 | `AND` | `x AND y` |
   | 2 | `ANDCA` | `(NOT x) AND y` |
   | 3 | `SETM` | `y` |
   | 4 | `ANDCM` | `x AND (NOT y)` |
   | 5 | `SETA` | `x` |
   | 6 | `XOR` | `x XOR y` |
   | 7 | `IOR` | `x OR y` |
   | 8 | `ANDCB` | `(NOT x) AND (NOT y)` |
   | 9 | `EQV` | `NOT (x XOR y)` |
   | 10 | `SETCA` | `NOT x` |
   | 11 | `ORCA` | `(NOT x) OR y` |
   | 12 | `SETCM` | `NOT y` |
   | 13 | `ORCM` | `x OR (NOT y)` |
   | 14 | `ORCB` | `(NOT x) OR (NOT y)` |
   | 15 | `SETO` | -1 |

   fn's bits 4-24 are ignored: fn 16 acts as 0, fn -1 as 15.
7. `t` := `FIX` with `r`'s bits 0-24, CDR code 0. Two sign-extended
   operands give a sign-extended `r`, so the result always fits.

Stack effect: pops 3 (fn popped, a pushed back and popped again), then
the delivery's.

### 18.A8 %LOGLDB and %LOGDPB

Unlike LDB and DPB (13.8) these take the word's pointer as 25 raw bits,
do not check the word's type, and can produce a negative fixnum or set
bit 24. `defmic` 70-71 says the result is always a fixnum; `%LOGDPB`
keeps the word's data type (`Q-TYPED-POINTER`, uc-fctns 1392), and this
section follows the microcode (18.A12 FQ10). The byte specifier's size `s` is its bits 0-5
and its position `p` its bits 6-11, both 6-bit fields (uc-fctns 1214,
1218, 1393-1394).

**%LOGLDB** (`(%LOGLDB ppss word)`; word at `sp`, ppss below it):

1. Pop the word; `u` := its pointer (bits 0-24, zero-extended; any data
   type), kept in `M-1`.
2. ppss, at `sp`, must pass `TRAP-UNLESS-FIXNUM`, else trap 6726
   `ARGTYP FIXNUM PP 0` (no restart; the error handler reports it and
   cannot proceed), with the word popped.
3. `s` = 0: pop ppss; `t` := `FIX 0` (`XLDB-ZERO`).
4. `s` above 25: trap 6731 `ARGTYP FIXNUM-FIELD PP 0` (no restart), state
   as in step 2.
5. Pop ppss. `p` above 32: the routine's rotation field (`32 - p`) is
   negative and its high bits would reach other fields of the built
   instruction; the runtime stops `UNIMPLEMENTED` with a report naming
   the row and `p` (18.A12 FQ2). Otherwise `t` := `FIX` with pointer
   `rotr32(u, p mod 32) AND (2^s - 1)`: the 32-bit word `u` rotated right
   by `p` places, its low `s` bits (`XLLDB1`, 1209-1221; a C
   implementation rotates only when `p mod 32` is not 0). Bits above
   24 of `u` are 0, so a byte reaching past bit 24 reads zeros there and,
   past bit 31, wraps to `u`'s low bits.

Stack effect: pops 2, then the delivery's. The entries 6726 and 6731
are shared with `%P-LDB` and `%P-LDB-OFFSET`; `DEFAULT-ARG-LOCATIONS`
6720 (`%LOGLDB PP M-1`) tells the error handler the word is in `M-1`.

**%LOGDPB** (`(%LOGDPB value ppss word)`; word at `sp`, ppss, value
below):

1. Pop the word; `w` := its typed pointer (data type kept, CDR code 0;
   no type check), in `M-2`.
2. `s` := bits 0-5 and `p` := bits 6-11 of the word now at `sp` (ppss),
   whatever its data type (no check), in `M-K` and `M-E`; pop it.
3. value, now at `sp`, must pass `TRAP-UNLESS-FIXNUM`, else trap 7101
   `ARGTYP FIXNUM PP 0` (no restart), with the word and ppss popped and
   `M-2`, `M-K`, `M-E` set (`DEFAULT-ARG-LOCATIONS` 7075 names `M-1`,
   `(+ (LSH M-E 6) M-K)` and `M-2`).
4. Pop value; `v` := its whole word (`M-1`).
5. `I-DPB` with the width 25 (`M-ZR`): let `e` := `min(p + s, 25)`. If
   `s` = 0 or `p >= 25`, `w` is unchanged. Otherwise bits `p` to `e - 1`
   of `w`'s pointer are replaced by `v`'s bits 0 to `e - p - 1`
   (uc-fctns 1364-1380: a whole byte when `p + s <= 25`, else only its
   `25 - p` low bits). The data type of `w` is kept.
6. `t` := `w`.

The result has the word's data type, which need not be `DTP-FIX`: a
symbol or locative word gives a symbol or locative with a new pointer,
as `%MAKE-POINTER` would. Such a word is checked by the funnel when it
is used as an address (section 1). Stack effect: pops 3, then the
delivery's. `%LOGDPB` never traps on the word or ppss and never
allocates.

### 18.A9 Traps and continuations

As 16.12: `pc` is past the instruction, and `sp` and memory are as the
steps so far have left them.

| Row | Trap site | Resumes with | Live values |
|---|---|---|---|
| `\` | 13273, 13301, 12732 | none: no restart | a in `M-C`, b in `M-T`; the offending argument in `M-I` (13273); `M-1`, `M-2` the values (12732) |
| `*LOGAND` to `*LOGIOR` | `a` wrong | the routine's entry, the delivery | `t` = b; a at `sp` |
| the same | `b` wrong | the classification of `t`, the rest | `t` = b; `M-1` = a's value |
| `LSH` | 12272 | `XLSH`, from step 1 | none beyond the stack |
| `LSH` | 12274 | `XLSH0`, from step 3 | `M-K` = `k` |
| `ASH` | 12535 | `XASH`, from step 1 | none beyond the stack |
| `ASH` | 12540 | the classification of step 3 | `M-1` = `M-2` = `c` |
| `*BOOLE` | 12370 | step 2 | `M-A` = a, `M-T` = b |
| `*BOOLE` | 12374 | step 4 | `M-T` = b, `M-S` = `f << 3` |
| `*BOOLE` | 12376 | step 5 | `M-T` = b, `M-1` = `x`, `M-S` |
| `%LOGLDB` | 6726, 6731 | none | `M-1` = `u` |
| `%LOGDPB` | 7101 | none | `M-2` = `w`, `M-K` = `s`, `M-E` = `p` |

The trap
package also receives the `ARG-POPPED` entries at the same addresses
(13257, 13251 for `\`; 13301 and 13267 are not reached, since the
runtime stops on any `DTP-EXTENDED-NUMBER` first; 12272, 12370, 12374, 12376, 12535, 12540
and those of 13.5), as 13.5 says.

### 18.A10 Stops

As 13.9 and 16.13, with the state at the instruction's start:

* **`UNIMPLEMENTED`, S3.11:** an operand of the number class (`\`: any
  `DTP-EXTENDED-NUMBER`); the bignum operands of `*BOOLE` and
  `*LOGAND` to `*LOGIOR`; ASH's left shifts that leave the fixnum range (`1 <= c <=
  6`) and every ASH left shift by 7 or more.
* **`UNIMPLEMENTED`, unverified:** `%LOGLDB` with a position above 32
  (18.A8, FQ2).
* **halt:** the halt class of 13.3 under `D-NUMARG` (ASH's n),
  `D-NUMARG1` and `D-FIXNUM-NUMARG2` (`*BOOLE`, `*LOGAND` to
  `*LOGIOR`). `\`, LSH, `%LOGLDB` and `%LOGDPB` never halt: every other type
  traps, or is not checked.

### 18.A11 Worked examples

Numbers and words are written as in 13.10 (`FIX 177777777` is -1). Each
example has the arguments on the stack, the last at `sp` = 5010, and
destination D-IGNORE unless it says otherwise.

* **X1. `\`.** a `FIX 177777771` (-7) at 5007, b `FIX 2` at 5010: `r` =
  -1, `t` = `FIX 177777777`, `sp` = 5006. a `FIX 7`, b `FIX 177777776`
  (-2): `t` = `FIX 1`. a `FIX 100000000` (-2^24), b `FIX 177777777`: `t`
  = `FIX 0`. a `CHARACTER 101`, b `FIX 10`: `t` = `FIX 1`. b `FIX 0`:
  trap 12732 with `sp` = 5006, `t` = `FIX 0` with b's CDR code. a `SYMBOL 400000`, b `FIX
  3`: trap 13273, `M-I` = `SYMBOL 400000`, `sp` = 5006.
* **X2. `*LOGXOR`, D-PDL.** a `FIX 177777777` at 5007, b `FIX 1` at
  5010: `t` := `FIX 1`, `sp` 5007; pop a, `sp` 5006; `t` = `FIX
  177777776`, CDR code 0. D-PDL pushes it at 5007.
* **X3. LSH.** n `FIX 177777777`, nbits `FIX 1`: `t` = `FIX 177777776`.
  nbits `FIX 177777777` (-1): `t` = `FIX 77777777`. nbits `FIX 30` (24):
  n `FIX 1` gives `FIX 100000000`. nbits `FIX 31` (25): `FIX 0`.
* **X4. ASH.** n `FIX 177777771` (-7), nbits `FIX 177777777`: `t` = `FIX
  177777774` (-4). nbits `FIX 177777700` (-64): `t` = `FIX 177777777`.
  n `FIX 3`, nbits `FIX 6`: `t` = `FIX 300`. nbits `FIX 7`: stop (S3.11).
  n `FIX 1000000` (2^18), nbits `FIX 6`: 2^24, stop (S3.11).
* **X5. `*BOOLE`** (words octal, `f` decimal as in the table). fn `FIX 6` at 5006, a `FIX 14` at 5007, b `FIX 12`
  at 5010: `t` = `FIX 6`, `sp` = 5005. fn `FIX 2`: `FIX 2`. fn `FIX 4`:
  `FIX 4`. fn `FIX 21` (17, acts as 1): `FIX 10`. fn `FIX 12` (`f` 10,
  `SETCA`), a `FIX 0`: `FIX 177777777`.
* **X6. `%LOGLDB`.** ppss `FIX 3001` (`p` 24, `s` 1), word `FIX
  100000000`: `t` = `FIX 1`. ppss `FIX 0031` (`s` 25), the same word: `t`
  = `FIX 100000000` (negative). ppss `FIX 0032` (`s` 26): trap 6731 with
  `sp` = 5007.
* **X7. `%LOGDPB`.** value `FIX 1` at 5006, ppss `FIX 3001` at 5007, word
  `FIX 0` at 5010: `t` = `FIX 100000000`, `sp` = 5005. ppss `FIX 2702`
  (`p` 23, `s` 2), value `FIX 3`: `FIX 140000000`. ppss `FIX 3002` (`p`
  24, `s` 2), value `FIX 3`: only bit 24 is written, `FIX 100000000`.
  ppss `FIX 3101` (`p` 25): `t` = the word unchanged.

### 18.A12 Unverified points

* **FQ1. `*BOOLE`'s function codes.** The table rests on the CADR's ALU
  names (`cadsym` 264-279, `cons.text` 1600-1620) and on the built field
  holding only `f`: `M-S` is `fn` deposited into `OAL-ALUF` with no other
  bits, ORed into a `SETZ` instruction whose own ALU field is 0.
  Experiment: a fixture with each `f` from 0 to 15 on a = `FIX 14`, b =
  `FIX 12`, run in the reference, compared bit for bit. Default: as
  specified.
* **FQ2. `%LOGLDB` positions above 32.** The rotation `32 - p` is
  negative and its high bits would modify the built instruction's other
  fields; the sources do not say what the CADR does. Experiment: the
  same fixture with `p` from 33 to 63. Default: the stop.
* **FQ3. ASH's left-shift data type.** `XDPB1` returns a character when
  `M-TEM` holds `DTP-CHARACTER`; on ASH's path nothing sets `M-TEM`, so
  the CADR's result type depends on a stale register. The runtime
  returns `DTP-FIX`. Experiment: the lockstep compares every ASH result
  of the boot (417 executions). Default: `DTP-FIX`.
* **FQ4. ASH by 7 or more.** Every left shift of 7 places or more stops
  for S3.11, even when the result is a fixnum. Experiment: count, in the
  lockstep, the boot's ASH executions with `c >= 7`; if any, S3.11's
  bignum package carries them. Default: the stop.
* **FQ5. `\`'s started read.** `GET-ANY-BIG` and `GET-BIG-FIX` start a
  memory read at a non-fixnum argument's pointer before `ASSURE-BIGNUM`
  checks its type; for a wrong type the read is abandoned by the trap.
  The runtime makes no read. Experiment: a fixture with `(\ 'a 3)` in
  the reference, comparing the saved `VMA` and any page fault. Default:
  no read.
* **FQ6. The never-executed rows.** `*LOGAND` to `*LOGIOR` rest on the
  microcode alone. Experiment: a fixture FEF with each MISC form on
  fixnum operands and a wrong type in each place, run in the reference.
  Default: as specified.
* **FQ7. The run-time byte instructions of LSH and `%LOGLDB`.** The
  closed forms read the modified byte instruction as an LDB or DPB of
  the given length and rotation, with the outside bits from the A
  operand. Experiment: a fixture with LSH by -25 to 25 and `%LOGLDB` at
  each `p` from 0 to 32 with `s` 1 and 25. Default: the closed forms.
* **FQ8. Remainder signs.** `\` rests on `DIV` as 13.11 AU2 does; the AU2
  fixture adds `\` on each sign pair and `-2^24 \ -1`. Default: the sign
  of the dividend.
* **FQ9. Traps not exercised.** No fixture has a trap in these rows; they
  rest on the microcode, as 13.11 AU6 says.
* **FQ10. `%LOGDPB`'s data type.** The comment at `defmic` 71 and the
  routine disagree (18.A8). Experiment: `%LOGDPB` on a symbol word in
  the reference. Default: the microcode, data type kept.

### 18.A13 Catalog rows

`profiles/100/catalog/contracts.json` gives the 9 rows of 18.A1 with
this part as their contract and status `specified`.

### 18.B1 Rows

| Row | Routine | Arguments (last at `sp`) | Result |
|---|---|---|---|
| `MISC 480` (740) `SET-AR-1` | `XSET-AR-1`, `XSET-AR-1-X` (uc-array 83-96) | array, index, value | value, stored |
| `MISC 333` (515) `AS-1` | `XAS-1`, `XAS-1-X` (uc-array 98-110) | value, array, index | value, stored |
| `MISC 331` (513) `AR-2` | `XAR-2` (uc-array 491-493), `ARRAY-DECODE-2` (501-548), `XCOMMON-LISP-AR-1-X` | array, i, j | element, strings as characters |
| `MISC 332` (514) `AR-3` | `XAR-3` (552-554), `ARRAY-DECODE-3` (575-619), `XCOMMON-LISP-AR-1-X` | array, i, j, k | element, strings as characters |
| `MISC 481` (741) `SET-AR-2` | `XSET-AR-2` (472-474), `ARRAY-DECODE-2`, `XSET-AR-1-X` | array, i, j, value | value, stored |
| `MISC 482` (742) `SET-AR-3` | `XSET-AR-3` (556-559), `ARRAY-DECODE-3`, `XSET-AR-1-X` | array, i, j, k, value | value, stored |
| `MISC 320` (500) `COPY-ARRAY-CONTENTS` | `XCARC`, `XCARC0` to `XCARC5` (1810-1849), `GADPTR` (1864-1867) | from, to | `T` |
| `MISC 324` (504) `COPY-ARRAY-PORTION` | `XCAP` (1784-1807), the loop of `XCARC1` | from-array, from-start, from-end, to-array, to-start, to-end | `T` |
| `MISC 334` (516) `AS-2` | `XAS-2` (477-478), `ARRAY-DECODE-2`, `XAS-1-X` | value, array, i, j | value, stored |
| `MISC 335` (517) `AS-3` | `XAS-3` (561-563), `ARRAY-DECODE-3`, `XAS-1-X` | value, array, i, j, k | value, stored |
| `AREFI-NEW SET-AR-1` | `AREFI-SET-ARRAY-NEW` (uc-array 243-251), `XSET-AR-1-X` | array, value | value, stored at element `k` |
| `MISC AS-1` (old AREFI form, misc 64-79) | `AREFI`, `AREFI-ARRAY`, `AREFI-ASET` (uc-array 131-188) | value, array | value, stored at element `k` |

The argument lists are `defmic` 212-216 and 370-372. The rows share
three pieces with section 16 and add three: the one-dimensional decode
and the header read of 16.7, the element read of 16.8 (AR-2 and AR-3 read
through its COMMON-LISP column), and the subscript recheck of 16.9 are
used as they stand; the element store (18.B2), the multi-dimensional
decode (18.B3) and the indirect-array walk (18.B4) are new here. 18.B5
gives the restart of a `TRANS-TRAP` in a header or descriptor read, for
these rows and for the rows of section 16. The copy rows (end of
18.B3) run the element read of 16.8 and the store of 18.B2 in a loop. An array in the function
position of a call (`QARYR`) reaches the same decode and element read
through call activation; that path, its traps and its ADI case are
`docs/microcode-notes/callee-contract.md` section 8.

**The old AREFI misc form** (misc numbers below 128, `AREFI`, uc-array
131-188). Bits 4-5 of the misc number select the row (0 `AR-1`, 1
`ARRAY-LEADER`, 2 `%INSTANCE-REF`, 3 unused), bit 6 marks the store
form, and bits 0-3 are the immediate index `k`, 0 to 15. Only `MISC
AS-1` (bits 4-6 = 4; 12 executions in the boot) is specified here;
`MISC STORE-ARRAY-LEADER` (bits 4-6 = 5; 11 executions) is 16.10; the
read forms and the instance forms stay `unverified` (16.13).

### 18.B2 Element store by array type

With `E` and `q` from the decode and the type `y` = bits 19-23 of the
header `h` (`ARRAY-TYPE-STORE-DISPATCH`, uc-parameters 1597-1620;
routines uc-array 1440-1600), store the value `v` (a typed pointer, CDR
code 0) as element `q`. For the byte types, `n` elements per word of `b`
bits, the word is `E + floor(q / n)` and the element is at bit `(q mod
n) * b`, the first element of a word in its low bits, as in 16.8:

| `y` | Type | Store | Value check |
|---|---|---|---|
| 1 | `ART-1B` | byte store, `n` 32, `b` 1 (`QS1RY`) | fixnum |
| 2 | `ART-2B` | byte store, `n` 16, `b` 2 (`QS2RY`) | fixnum |
| 3 | `ART-4B` | byte store, `n` 8, `b` 4 (`QS4RY`) | fixnum |
| 4, 9 | `ART-8B`, `ART-STRING` | byte store, `n` 4, `b` 8 (`QSBARY`) | fixnum |
| 5, 12, 16 | `ART-16B`, `ART-HALF-FIX`, `ART-FAT-STRING` | byte store, `n` 2, `b` 16 (`QS16RY`) | fixnum |
| 6 | `ART-32B` | raw write of `v`, the whole word, at `E + q` (`QS32RY`); no read, no write test | none |
| 7, 10, 11, 13 | `ART-Q`, `ART-STACK-GROUP-HEAD`, `ART-SPECIAL-PDL`, `ART-REG-PDL` | raw write of `v`, the whole word, at `E + q` after the write test (`QSQARY`) | none |
| 8 | `ART-Q-LIST` | raw read at `E + q`; write the word with bits 0-29 from `v` and bits 30-31 (the CDR code) from the word read, after the write test (`QSLQRY`) | none |
| 14, 15, 17, 18, 19 | the float and complex types | none: the microcode makes or reads a flonum (`QSFARY`, `QSFFARY`, `QSCFARY`, `QSCARY`, `QSCFFARY`); the runtime stops `UNIMPLEMENTED` naming S3.11 | |
| 0, 20-31 | `ART-ERROR` and the unused codes | none: trap `BAD-ARRAY-TYPE M-B` (18.B6) | |

**The byte store** (`QSANUM`, uc-array 1446-1477):

1. Raw read of the word `w` at `E + floor(q / n)` (the microcode's
   `CHECK-PAGE-READ`, no transport: "just touched header").
2. `v` must pass `TRAP-UNLESS-FIXNUM` (13.3: `DTP-FIX` or
   `DTP-CHARACTER`), else trap 11640 `ARGTYP FIXNUM M-T 0`, which names
   no restart. The read of step 1 has been made.
3. Write, by the funnel's raw write (`lm_mem_write`, no write test), `w`
   with bits `(q mod n) * b` to `(q mod n) * b + b - 1` replaced by bits
   0 to `b - 1` of `v`'s pointer; every other bit of `w`, its data type
   and CDR code included, is kept. A character stored into a string
   leaves its code's low 8 (or 16) bits; the higher bits of `v` are
   dropped without a check.

**The Q stores** write with CDR code 0 (`ART-Q` and the three types
stored like it) or keep the slot's CDR code (`ART-Q-LIST`); neither
follows a forward in the slot, which is overwritten (the microcode reads
without a transport, uc-array 1491-1492). The write test is
`lm_write_tested` as in 16.10 (`GC-WRITE-TEST` after
`WRITE-MEMORY-DATA-START-WRITE`, uc-array 1484-1496). An `ART-32B` store
writes `v` whole with no check and no write test, so a later AR-1 reads
back `FIX` of its 25-bit pointer (16.8). The store is the instruction's
last memory access before the delivery, and `t` is `v` after it.

The store dispatch executes the instruction after it (`DISPATCH-XCT-NEXT`,
uc-array 92-96, 106-110) except on the bad-type entries (`P-BIT
INHIBIT-XCT-NEXT-BIT TRAP`, uc-parameters 1600, 1619): for the AS rows
that instruction pops the value, so `v` is popped just before the store
and is still on the stack at the bad-type trap.

### 18.B3 The rows

**MISC SET-AR-1** (`XSET-AR-1`):

1. Pop the value into `t` (typed pointer); `v` := `t`.
2. The index, at `sp`, must pass `TRAP-UNLESS-FIXNUM`, else trap 10314
   `ARGTYP FIXNUM PP 1 XSET-AR-1`; the restart `XSET-AR-1` (10314)
   repeats this check, the value staying popped in `t`.
3. Pop the index; `q` := its pointer. Pop the array `A`. The
   one-dimensional decode (16.7) on `A` and `q`; its subscript trap is
   10316 (16.9's trap, restart `XAREF-RECHECK-INDEX`).
4. The store of 18.B2. Deliver `t` by 6.6. Pops 3.

**MISC AS-1** (`XAS-1`): the index at `sp`, the array below it, the
value below that.

1. The index must pass `TRAP-UNLESS-FIXNUM`, else trap 10321 `ARGTYP
   FIXNUM PP 1 XAS-1`, nothing popped; restart `XAS-1` (10321).
2. Pop the index (`q`), pop the array, the one-dimensional decode; its
   subscript trap is 10323, with the value still on the stack.
3. On a store type, pop the value into `t`; the store. On a bad type,
   trap 10324 `BAD-ARRAY-TYPE M-B` with the value not popped. Deliver
   by 6.6. Pops 3.

**AREFI-NEW SET-AR-1** (`reg` 4; `AREFI-SET-ARRAY-NEW`). Pop the value
into `t`; pop the array; `q` := `k`; the one-dimensional decode (its
subscript trap is 10431, as for AREFI-NEW AR-1); the store; deliver
through `QMDTBD` (16.2). The bad-type trap is 10317. Pops 2.

**MISC AS-1, old AREFI form** (`AREFI`, `AREFI-ARRAY`, `AREFI-ASET`).
Pop the array (`AREFI`, uc-array 136); `q` := `k`, bits 0-3 of the misc
number; the one-dimensional decode (its subscript trap is 10364); then
as MISC AS-1 step 3, with the bad-type trap 10324; deliver through
`QMDTBD` (`AREFI-RETURN`, uc-array 181-184). Pops 2.

**The multi-dimensional decode** (`ARRAY-DECODE-2`, `ARRAY-DECODE-3`).
The order is the world's: the A-memory variable `A-ARRAY-INDEX-ORDER`
(`ARRAY-INDEX-ORDER`, state.json A 94; uc-parameters 774) is read whole
and compared with `A-V-NIL`. Not `NIL` (row-major, the last subscript
varying fastest; `NEW-ARRAY-INDEX-ORDER` is `T`, qcom 217-218): the
subscripts are taken last first. `NIL` (column-major,
`ARRAY-DECODE-2-REVERSE`, `-3-REVERSE`): first first. With the
subscripts `s1 .. sr` as the row's arguments name them (`s1` deepest):

1. Pop the subscripts, the one at `sp` first, into the registers
   below, then pop the array `A` (`GAHDRA`); each pop takes the whole word,
   CDR code kept:

   | Rank, order | `M-Q` | `M-J` | `M-I` |
   |---|---|---|---|
   | 2, row-major | `s2` | `s1` | |
   | 2, column-major | `s1` | `s2` | |
   | 3, row-major | `s3` | `s2` | `s1` |
   | 3, column-major | `s1` | `s2` | `s3` |

   Each holds the subscript's typed pointer.
2. `GAHDR` (16.7) on `A`: `h` in `M-B` (bits 0-24), `L`, the rank `D`,
   `E`, `S`; its trap 10767 and halt are 16.7's.
3. If `D` is not the row's rank, trap 10562 (rank 2) or 10625 (rank 3)
   `ARRAY-NUMBER-DIMENSIONS M-D r M-A`, the rank in `M-D`; the restart
   `ARRAY-DECODE-2-NEW-ARRAY-RESTART` (10555) or
   `ARRAY-DECODE-3-NEW-ARRAY-RESTART` (10617) runs `GAHDR` on the
   replacement in `M-A` and this step again, the subscripts kept.
4. `M-Q`, then `M-J`, then `M-I` must pass `TRAP-UNLESS-FIXNUM`, else
   trap 10563, 10564 (rank 2) or 10626, 10627, 10630 (rank 3) `ARGTYP
   FIXNUM M-Q 1` (`M-J 2`, `M-I 3`) with the restart
   `ARRAY-DECODE-2-ERROR-RESTART` (10563) or
   `ARRAY-DECODE-3-ERROR-RESTART` (10626), which repeats this step on
   the registers. The argument numbers are fixed in the entries: in the
   row-major order `M-Q` holds the last subscript, not argument 1
   (18.B9 BQ3).
5. The combined index, with `p(x)` a word's pointer (bits 0-24) and
   `w1`, `w2` the pointers of the words at `E - 1` and `E - 2` (raw
   reads, "no transport since just touched header", uc-array 538, 611,
   617):
   * rank 2: `q` = `(p(M-J) * w1 + p(M-Q)) mod 2^25`;
   * rank 3: `u` = `(p(M-I) * w1 + p(M-J)) mod 2^25`, then `q` = `(u *
     w2 + p(M-Q)) mod 2^25`.
   The microcode multiplies the whole words (`MPY`, 13.4) and adds the
   typed subscript, then keeps the pointer field (uc-array 540-545,
   613-619); the data-type bits contribute only multiples of 2^25, so
   the result is exactly the formula (it rests on `MPY`'s low half,
   13.11 AU2). The words at `E - 1` and `E - 2` are the multipliers the
   array was made with; the decode does not know which dimension they
   are and checks no subscript against its own dimension: only `q`
   against `S` is checked, so `(AR-2 A 0 5)` of a 3 by 4 array reads the
   element `(1 1)`.
6. If bit 16 of `h` (displaced) is set, the displaced setup of 16.7 with
   `E` as `GAHDR` left it and `q` (18.B4 when the displacement word is
   an array pointer).
7. If `q >= S`, the subscript trap of the row the decode returns into
   (18.B6), with `M-A`, `M-B`, `M-E`, `M-Q`, `M-S` as 16.9 says.

**MISC AR-2, AR-3.** The decode; the element read of 16.8's
COMMON-LISP column (`XCOMMON-LISP-AR-1-X`, so an `ART-STRING` element is
a `DTP-CHARACTER` word, unlike AR-1); deliver by 6.6. Pops 3 (AR-2) or
4 (AR-3). The subscript trap is 10305 and the bad-type trap 10306.

**MISC SET-AR-2, SET-AR-3.** Pop the value into `t`, then as AR-2 and
AR-3 up to the decode, then the store of 18.B2 (`XSET-AR-1-X`), deliver
by 6.6. Pops 4 or 5. Subscript trap 10316, bad type 10317.

**MISC AS-2, AS-3.** The decode (the value stays below the subscripts
and the array), then MISC AS-1 step 3 (`XAS-1-X`). Pops 4 or 5.
Subscript trap 10323, bad type 10324.

**The copy rows.** COPY-ARRAY-CONTENTS and COPY-ARRAY-PORTION copy
elements from a source array to a destination array, each by its own
type, and fill the destination's rest with zero or `NIL`. The
microcode keeps the element in `M-T`, which is `t`: at a trap inside
the loop `t` holds the element being copied, and the row ends with `t`
:= `T`. The source is `h`, `E`, `q`, `S` (`M-B`, `M-E`, `M-Q`, `M-S`:
header, base, next index, bound); the destination is `k`, `c`, `i`, `r`
(`M-K`, `M-C`, `M-I`, `M-R`). Here `k` names the destination header,
not an AREFI immediate index.

**The array setup** (`GADPTR`, uc-array 1864-1867) of an array `A` in
`M-A`: `GAHDR` (16.7; trap 10767, restart `GAHDR`); `q` := 0; if the
displaced bit of `h` is set, the displaced setup of 16.7 and, for an
indirect array, the walk of 18.B4, which can raise `q` and `S` by an
index offset (18.B4 step 1). `h`, `E`, `S` and `q` are the result.

**The copy loop** (`XCARC1` to `XCARC5`, uc-array 1825-1849):

1. If `i >= r`: `t` := `T`; the row ends.
2. a. If `q >= S` (the source is used up): `t` := `FIX 0` if `k`'s type is
   numeric (1-6, 9, 12, 14-19), `NIL` if it is 7, 8, 10, 11 or 13
   (`SKIP-IF-NUMERIC-ARRAY`, uc-parameters 1652-1676). Types 0 and 20-31
   dispatch to a `TRAP` that has no error-table entry: the runtime
   stops with a report (18.B9 BQ9) and pushes nothing. Otherwise push
   `FIX q`.
   b. Else push `FIX q` and read element `q` of the source by `h`'s
   type (16.8, the AR-1 column: a string element is a fixnum); `t` :=
   the element. A bad source type traps 12223 `BAD-ARRAY-TYPE M-B`
   before the push: the dispatch's trap entry inhibits the instruction
   after it, which is the push (uc-parameters 1548; uc-array 1827-1831).
3. Store `t` as element `i` of the destination by `k`'s type (18.B2,
   with `c` as its `E` and `i` as its `q`). A bad destination type traps
   12230 `BAD-ARRAY-TYPE M-K`; a byte type's fixnum check traps 11640.
   The pushed word is on the stack at either trap.
4. `i` := `i + 1`; pop the pushed word, `q` := its pointer plus 1; go
   to step 1.

The comparisons are of non-negative integers below 2^26 (18.B4's
bounds). Elements go in ascending order, each read after the previous
store, so when the two arrays share storage and the destination starts
above the source the copy reads elements it has already stored, as the
CADR does. Each iteration's store goes through the access funnel, so
3.2's work budget bounds the loop; a stop there leaves the elements
stored so far (3.2: the stop is terminal and nothing is rewound).

**COPY-ARRAY-CONTENTS** (`(COPY-ARRAY-CONTENTS from to)`; `XCARC`):

1. Pop `to` into `t` and `from` into `M-C`, as typed pointers.
2. The array setup of `to` (`M-A` := `to`; the `CALLS-SUB
   COPY-ARRAY-CONTENTS` entry at 12212 names the row for its trap).
   Then `r` := `S`, `c` :=
   `E` (overwriting `from` in `M-C`, which step 3 no longer needs:
   `from` is in `M-A`), `i` := `q`, `k` := `h`.
3. The array setup of `from` (`M-A` := `from`; entry 12220): `h`, `E`,
   `S`, `q`.
4. The copy loop. Deliver by 6.6. Pops 2.

**COPY-ARRAY-PORTION** (`(COPY-ARRAY-PORTION from-array from-start
from-end to-array to-start to-end)`; `XCAP`). No argument but the
arrays is type-checked; each index is the argument's pointer, so a
negative fixnum is a large index.

1. Pop to-end (`r` := its pointer), to-start (`q` := its pointer) and
   to-array into `M-A`; `GAHDR` (trap 10767, restart `GAHDR`;
   `CALLS-SUB COPY-ARRAY-PORTION` at 12166). `q` is not reset.
2. If the displaced bit of `h` is set, the displaced setup and the
   indirect walk with this `q`; `r` := `r` plus what the walk added to
   `q` (the microcode subtracts `q` from `M-R` before the setup and adds
   it after, uc-array 1789-1791). `i` := `q`.
3. If `r > S`, trap 12173 `SUBSCRIPT-OOB M-R M-S`, no restart, the
   source's three arguments still on the stack.
4. `c` := `E`, `k` := `h`.
5. Pop from-end (`t` := its pointer field alone, data type 0), from-start
   (`q` := its pointer) and from-array into `M-A`; `GAHDR` (10767;
   `CALLS-SUB` at 12200); step 2 with `t` in place of `r`; if `t > S`,
   trap 12204 `SUBSCRIPT-OOB M-T M-S`, no restart. `S` := `t`.
6. The copy loop. Deliver by 6.6. Pops 6.

A start at or beyond its end copies nothing into the destination, or
reads nothing from the source and fills.

### 18.B4 Indirect arrays

A displaced array whose displacement word (at `E`, 16.7) is a
`DTP-ARRAY-POINTER` is **indirect**: its elements are those of the
array it points to, read or stored by the indirect array's own type. Its
header's short index length is 2 or 3, the number of descriptor words:
`E` the array pointer, `E + 1` the indirect array's length and, when the
length is 3 (bit 0 of `h` set), `E + 2` an index offset
(`QDACMP` commentary, uc-array 1083-1102).

The walk (`QDACMP`, `QDACM2` to `QDACM6`, uc-array 1093-1141) starts
from the displaced setup of 16.7 with `S` the length just read at `E +
1`, `q` the index, `x` := the array pointer read at `E`, `hb` := `h` and
`Eb` := the location the read of `x` returned (`E`, or the target of a
forward it followed: the typed read with location of section 1); `o` is the type of the array the instruction named (bits
19-23 of its `h`):

1. If bit 0 of `hb` is set: `TRANSPORT` read at `Eb + 2`; the word must
   pass `TRAP-UNLESS-FIXNUM`, else trap 11313 `DATA-TYPE-SCREWUP ARRAY`
   (no restart). `d` := its pointer; if `d` is 2^24 or more (a negative
   offset) the runtime stops `UNIMPLEMENTED` (18.B9 BQ5); `S` := `S + d`, `q` := `q + d`.
2. `Dl` := `S`. The header read of `GAHDR` from its step 2 (16.7;
   `GAHD1`) at `pointer(x)`: `h'` at `L'`, `E'`, `S'` (a non-header
   halts). If `h'` is displaced, `S'` := the pointer of the word at `E' +
   1` (raw read).
3. If bits 19-23 of `h'` equal `o`: `S` := `S'` when `Dl >= S'`, else
   `Dl` (the smaller). Otherwise `S` := `Dl`: the named array's length
   controls when the types differ.
4. If `h'` is not displaced: `E` := `E'`; end. If it is: `TRANSPORT`
   read at `E'`; if that word is an array pointer, `x` := it, `hb` :=
   `h'`, `Eb` := the location that read returned, and go to step 1; otherwise `E` := its pointer;
   end.

At the end `M-A`, `M-B` and `M-D` are those the walk began with (the
microcode saves them and the type `o` on the stack above `sp` and pops
them again, uc-array 1093-1098, 1129-1133): the element is read or
stored at `E + q` (or its word, 16.8 and 18.B2) by the type in `M-B`,
the named array's, and `q` is compared with `S` by the decode's own
check. A word the walk pushes is above `sp` when the instruction ends
and is not machine state (section 1); the runtime does not write them.

**Bounds.** `q` and `S` after an offset are below 2^26; if either is
2^25 or more, the runtime stops `UNIMPLEMENTED` naming the row and the
array, state as at the instruction's start. Each link's header and
descriptor reads go through the funnel, so the work budget of 3.2
bounds the walk (a chain that reaches the limit is circular: each array
takes at least three words), stopping with 3.2's state. The budget
also bounds the instruction's work;
the CADR would loop. With mismatched types (step 3) `E + q` can run
past the target array, and a byte or `ART-32B` store then raw-writes
without a write test into whatever words follow, headers included; the
CADR does the same, and the address funnel (section 1) is the only
bound, so no runtime code may assume boxed words change only through the
write test. A trap or `TRANS-TRAP` inside the walk (11313, or
a `TRANS-TRAP` of steps 1, 2 or 4) is taken by the CADR with the saved
words (four, five during step 2) on the stack, one of them `M-D`, which the rank-1 decode
does not set; the runtime stops `UNIMPLEMENTED` there with a report (a
damaged indirect array; 18.B9 BQ5). The halts of step 2 are halts.

### 18.B5 TRANS-TRAP in a header or descriptor read

The `TRANSPORT-HEADER` read of an array or instance header (16.7 decode
step 2, `GAHDR` step 2, 16.11 locative step 1) traps `TRANS-TRAP` on
`DTP-TRAP` and `DTP-FREE`, and on `DTP-NULL` with the map bit set
(section 1's sources, for access `TRANSPORT-HEADER`); the descriptor reads of
the displaced setup (16.7, at `E + 1` and `E`) are `TRANSPORT` reads
with section 1's outcomes. Each runs the protocol of section 4.1
(`TRANS-REALLY-TRAP`, uc-transporter 143-151): push the two words, trap,
and at the restart pop the replacement and the two words. The
replacement becomes the word read, not dispatched again, and the routine
goes on from the read with the address it read (`VMA`, which the trap
saves as `SG-SAVED-VMA` and the resume restores; uc-transporter
130-131): for a header read it is `h` at that address, so a replacement
that is not a header takes the decode's next check (10471, or the halt
of `GAHDR`, or 4101). The continuation and live values are 18.B6's.
Reads inside the indirect walk are 18.B4's stops.

### 18.B6 Traps and continuations

| Row | Trap site | Resumes with | Live values |
|---|---|---|---|
| `SET-AR-1` | 10314 | the index check, the decode, the store, the delivery | `t` the value |
| `AS-1` | 10321 | `XAS-1` | none beyond the stack |
| SET and AS rows, rank 1 | 10456, 10473, `SUBSCRIPT-OOB` | as 16.12 for AR-1 | as 16.12, and `t` the value (SET rows) |
| rank 2 and 3 rows | 10767 | `GAHDR`, the decode, the access, the delivery | `M-A`, the subscript registers; `t` the value (SET rows) |
| rank 2 and 3 rows | 10562, 10625 | the restart of 18.B3 step 3 | `M-A`, `M-D` the rank, the subscript registers, `t` (SET rows) |
| rank 2 and 3 rows | 10563, 10564, 10626, 10627, 10630 | step 4 | `M-A`, `M-B`, `M-D`, `M-E`, `M-S`, the subscript registers, `t` (SET rows) |
| rank 2 and 3 rows | `SUBSCRIPT-OOB` 10305, 10316, 10323 | `XAREF-RECHECK-INDEX` (10311), the access, the delivery | `M-A`, `M-B`, `M-E`, `M-Q`, `M-S`; `t` (SET rows) |
| store rows | `BAD-ARRAY-TYPE` 10317, 10324 | none (no restart) | `M-B` |
| store rows | 11640 | none (no restart) | `t` the value |
| copy rows | 10767 (either array) | `GAHDR`, the rest of the setup, the row | `M-A` the array; the registers set so far: `t`, `M-C` (CONTENTS), or `M-R`, `M-Q` and, for the source, `t`, `M-Q`, `M-C`, `M-K`, `M-I`, `M-R` (PORTION) |
| COPY-ARRAY-PORTION | 12173, 12204 | none (no restart) | `M-R` or `t` (as `M-T`), `M-S` |
| copy rows | 12223, 12230 | none (no restart) | `M-B` or `M-K`; the copy registers |
| copy rows | 11640 | none (no restart) | `t` the element; `FIX q` at `sp` |
| copy rows | `TRANS-TRAP` of a source element read | the read, steps 3-4 of the loop, the loop (section 4.1) | `M-B`, `M-E`, `M-Q`, `M-S`, `M-C`, `M-K`, `M-I`, `M-R`; `FIX q` at `sp` |
| any row of 16 or 18.B | `TRANS-TRAP` of a header or descriptor read (18.B5) | the read's next step, the rest, the delivery | the decode's registers so far, `VMA` the address read; `t` the value (SET rows) |

The trap package also receives the annotations at these addresses
(`strata/ucode.dl`): `CALLS-SUB AX-3` at 10624, `CALLS-SUB ARRAY-INDIRECT`
at 11320. `BAD-ARRAY-TYPE`, 11640 and 11313 cannot be proceeded. A
subscript trap is found by the return address of the call that checks
the bound, as 16.15 AQ3 says: the decode's check returns into the row
(`XCOMMON-LISP-AR-1-X`, `XSET-AR-1-X`, `XAS-1-X`), so the entry is the
one placed before that label.

### 18.B7 Stops

As 16.13, the state reported is that at the instruction's start:

* **Float and complex store types** (18.B2): `UNIMPLEMENTED`, S3.11.
* **A write test that would copy a stack closure** (`ART-Q`,
  `ART-Q-LIST` and the types stored like `ART-Q`): stops as the typed
  write's does (allocator contract 7); an extra-PDL object is copied
  out.
* **The indirect walk**: an index or length of 2^25 or more, the work
  budget of 3.2, a trap or `TRANS-TRAP` inside it (18.B4).
* **Halts**: a non-header word under `GAHDR` or in the walk.
* **The copy rows**: float and complex types in the element read or
  store (`UNIMPLEMENTED`, S3.11), the fill of a destination of type 0 or
  20-31 (BQ9). Such a stop inside the loop leaves the elements stored
  so far; 13.9's rewind restores `sp`, `t` and the popped arguments.
  The work budget's stop in the loop is 3.2's: terminal, nothing
  rewound.

### 18.B8 Worked examples

Words are written as in 13.10 (octal), `P` the array's header address.

**MISC SET-AR-1 on an `ART-8B` array.** Header at `P`: `(18 << 25) |
(4 << 19) | (1 << 12) | 10` (10 elements; shifts and lengths decimal). Stack: the array,
`FIX 5`, `FIX 172` (the value at `sp`). Pop `FIX 172` into `t`; the
index passes; pop it (`q` = 5) and the array. Short rank-1 header: `S` =
10, `E` = `P + 1`; 5 < 10. Type 4: the word is `E + 1` = `P + 2`, bit
`8 * 1` = 8. Raw read: `w` = 10420641101 octal (bytes 101, 102, 103,
104 octal from the low end). The value passes; write `w`
with bits 8-15 = 172: 10420675101. `t` = `FIX 172`. Pops 3.

**MISC AR-2, row-major.** A 3 by 4 `ART-Q` array: header at `P`
`(18 << 25) | (7 << 19) | (2 << 12) | 12` (12 elements, decimal), the word at
`P + 1` `FIX 4`; `E` = `P + 2`. Stack: the array, `FIX 2`, `FIX 3`.
`A-ARRAY-INDEX-ORDER` is T: `M-Q` = `FIX 3`, `M-J` = `FIX 2`. `q` = 2 *
4 + 3 = 11 (octal 13) < 12: `TRANSPORT` read at `P + 15` (octal). With
the order `NIL` the same stack gives `q` = 3 * 4 + 2 = 14 >= 12: trap
`SUBSCRIPT-OOB` 10305 with `M-Q` = 16 (octal) and `M-S` = 14 (octal).

**Indirect with an offset** (numbers decimal). `B` is `ART-8B`, displaced, header
`(18 << 25) | (4 << 19) | (1 << 16) | (1 << 12) | 3`; its descriptor at
`E` = `PB + 1`: an array pointer to `C`, `FIX 6`, `FIX 4`. `C` is
`ART-8B` of length 24, not displaced, data at `PC + 1`.
`(AR-1 B 2)`: the decode takes the displaced path, `S` = 6; the walk:
bit 0 of `B`'s header set, `d` = 4, `S` = 10, `q` = 6; `C`'s `S'` = 24;
same type, 10 < 24, so `S` = 10; `E` = `PC + 1`. 6 < 10: byte 6 of `C`,
bits 16-23 of the word at `PC + 2`. `(AR-1 B 6)` gives `q` = 10: the
subscript trap 10277 with `M-Q` = 10 and `M-S` = 10.

**`ART-Q-LIST` store keeps the CDR code.** Element 0 of an
`ART-Q-LIST` array holds `SYMBOL 1234` with CDR code `CDR-NEXT`.
SET-AR-1 with the value `FIX 7`: the word becomes `FIX 7` with CDR code
`CDR-NEXT`; on an `ART-Q` array it would become `FIX 7` with CDR code 0.

**COPY-ARRAY-PORTION with a fill** (derived from the steps, BQ8). The
source is an `ART-STRING` "abcdef" (short length 6), the destination
an `ART-Q` array of length 4; the arguments are the string, `FIX 1`,
`FIX 3`, the `ART-Q` array, `FIX 0`, `FIX 4`. Destination: `r` = 4,
`q` = `i` = 0, 4 <= 4. Source: `t` = 3 <= 6, `S` := 3, `q` = 1. The
loop stores `FIX 142` and `FIX 143` (`b`, `c`) at elements 0 and 1,
then finds `q` = 3 >= `S` and stores `NIL` (`ART-Q` is not numeric) at
2 and 3. `i` = 4 = `r`: `t` := `T`. Pops 6.

### 18.B9 Unverified points

* **BQ1. The stores.** The byte merge, the CDR codes kept or cleared
  and the absent write test of `ART-32B` rest on reading the store
  routines. The lockstep compares the words after the boot's SET-AR-1
  and AS-1 executions (3993 and 1347). Default: as specified.
* **BQ2. The index order.** The decode follows the word in
  `A-ARRAY-INDEX-ORDER`, so no default is needed; the booted world is
  expected to hold `T` (qcom 217-218). Experiment: read A 94 in the
  S0.7 export and run AR-2 on a 2 by 3 array in the reference.
* **BQ3. The argument numbers of 10563-10630.** In the row-major order
  the entries name `M-Q` argument 1 although it holds the last
  subscript; the error handler would report the wrong argument. The
  runtime gives the entries as they are. Experiment: AR-2 with a symbol
  as the last subscript in the reference, comparing the message.
* **BQ4. The subscript trap addresses of the rank-2 and rank-3 rows**
  (10305, 10316, 10323) rest on the return-address rule of 16.15 AQ3,
  with the same experiment.
* **BQ5. Traps inside the indirect walk.** The runtime stops where the
  CADR traps with its saved registers on the stack, and where a negative
  offset (18.B4 step 1) would wrap the index. Experiment: an
  indirect array with a non-fixnum offset in the reference, to see
  what the error handler shows and leaves. Default: the stop.
* **BQ6. The header `TRANS-TRAP` restart.** 18.B5 rests on the
  transport trap's protocol and on `VMA` being restored by the resume
  (`docs/state-contract.md`, VMA provisional, D1). Experiment: a fixture
  whose array header slot holds `DTP-NULL` in old space, proceeded with
  a header in the reference. Default: as specified.
* **BQ7. Not exercised.** One fixture reads through an indirect array:
  `tests/fixtures/100/s011/body-14843` runs an AR-1 on one, through the
  walk of 18.B4, and agrees with the reference. No fixture stores
  through an indirect array or has a multi-dimensional or displaced
  access or any trap of these rows; AR-3 ran 12 times, SET-AR-2 78,
  AS-2, AS-3 and SET-AR-3 never. Experiment: fixtures of those rows
  over such arrays (the boot and Listener traces have none). Default:
  the steps as written.
* **BQ8. The copy rows.** No committed fixture runs COPY-ARRAY-CONTENTS
  (163 boot executions) or COPY-ARRAY-PORTION (98 boot, 235 Listener),
  so their example is derived. Experiment: fixtures of a
  COPY-ARRAY-PORTION from a string into a longer `ART-Q` array (the
  fill), of one between an `ART-8B` and an `ART-STRING` array, and of a
  COPY-ARRAY-CONTENTS of a displaced array, compared after each
  instruction. Default: the steps as written.
* **BQ9. The fill for a destination of a bad type.** When the source is
  used up and the destination's type is 0 or 20-31,
  `SKIP-IF-NUMERIC-ARRAY` dispatches to a `TRAP` with no error-table
  entry after it (uc-array 1847), and what the error handler then does
  is not derived. A destination of such a type traps 12230 at its
  first store when the source is not empty, so only a copy from an
  empty or used-up source reaches it. Experiment: COPY-ARRAY-PORTION
  with an empty source range into an array whose header type was set
  to 0 by `%P-DPB`, in the reference. Default: the stop.

### 18.B10 Catalog rows

`profiles/100/catalog/contracts.json` gives the 12 rows of 18.B1 with
this section as their contract and status `specified`, and the rows of
section 16 that stopped on an indirect array or a header `TRANS-TRAP`
point to 18.B4 and 18.B5.

## 19. Misc primitives (S3.10, third group)

This section gives the misc rows that follow section 16 in the boot
(`PACKAGE-CELL-LOCATION`, `%ASSURE-PDL-ROOM`), the list stores
`RPLACA`, `RPLACD`, `SETCAR` and `SETCDR` (whose `RPLACD` step the
nonlocal contract calls as `lm_rplacd`), and the rows among the 30 most
executed in the boot that no other section gives and need no allocator, stack
group, closure or number contract of their own. 19.13 names the rows of
that list left to other packages. 19.6 and 19.7 also give the array
header queries and pointer subprimitives the boot runs less often. It
also gives `BOUNDP` and the symbol, predicate, function and PDL rows
after the first 30 in `profiles/100/catalog/frequency.txt` that need no
other contract: `SYMEVAL`, `FSYMEVAL`, `%EXTERNAL-VALUE-CELL`,
`%FUNCTION-INSIDE-SELF` and `%ARGS-INFO` (19.4), `ARRAYP`, `INTEGERP`,
`CHARACTERP` and `VECTORP` (19.5), and `POP-M-FROM-UNDER-N` (19.9).

Conventions are section 16's (16 opening paragraphs, 16.2): misc numbers
are the catalog's (decimal) with the octal `DEFMIC` number after them,
error-table entries are named by their I-memory address in octal, and
`FIX n`, `T` and `NIL` are as in 12.2. Citations add `uc-cr`
(`sys/ucadr/uc-call-return.lisp`), `uc-cadr` (`sys/ucadr/uc-cadr.lisp`),
`uc-tr` (`sys/ucadr/uc-transporter.lisp`), `uc-pf` (`sys/ucadr/uc-page-fault.lisp`),
`uc-sa` (`sys/ucadr/uc-storage-allocation.lisp`), `uc-par`
(`sys/ucadr/uc-parameters.lisp`) and `defmic` (`sys/cold/defmic.lisp`).
Data-type codes are `word.dl` `word_data_types` (decimal).

### 19.1 Rows

| Row | Routine | Arguments (last at `sp`) | Result |
|---|---|---|---|
| `MISC 215` (327) `RPLACA` | `XRPLCA`, `QRAR4` (uc-fctns 694-713) | x, v | x |
| `MISC 216` (330) `RPLACD` | `XRPLCD`, `QRDR3` (738-807) | x, v | x |
| `MISC 468` (724) `SETCAR` | `XSETCAR` (827-832) | x, v | v |
| `MISC 469` (725) `SETCDR` | `XSETCDR` (820-825) | x, v | v |
| `MISC 241` (361) `VALUE-CELL-LOCATION` | `XVCL`, `XCL1` (2101-2108) | symbol | locative to its value cell |
| `MISC 536` (1030) `PACKAGE-CELL-LOCATION` | `XPACKAGE-CELL-LOCATION` (2119-2121) | symbol | locative to its package cell |
| `MISC 340` (524) `%EXTERNAL-VALUE-CELL` | `XEVC`, `XCL1` (2094-2108) | symbol | locative to the cell holding its value |
| `MISC 382` (576) `BOUNDP` | `XBOUNP`, `XBOUNP1` (2293-2305) | symbol | `T` or `NIL` |
| `MISC 380` (574) `FBOUNDP` | `XFCTNP`, `XBOUNP1` (2289-2305) | symbol | `T` or `NIL` |
| `MISC 251` (373) `SYMEVAL` | `XSYMEV`, `XSYME2` (2127-2136) | symbol | its value |
| `MISC 384` (600) `FSYMEVAL` | `XFCTEV`, `XSYME2` (2123-2136) | symbol | its function |
| `MISC 322` (502) `%FUNCTION-INSIDE-SELF` | `XFUNCTION-INSIDE-SELF` (uc-cr 2943-2955) | none | `SELF`'s function, or `SELF` |
| `MISC 346` (532) `%ARGS-INFO` | `XARGI` (uc-cr 3006-3053), `XARGI-DISPATCH` (uc-par 1831-1864) | function | `FIX` argument descriptor |
| `MISC 235` (353) `NUMBERP` | `XNUMBP` (1118-1122) | x | `T` or `NIL` |
| `MISC 512` (1000) `FIXNUMP` | `XFIXNUMP` (2274-2277) | x | `T` or `NIL` |
| `MISC 381` (575) `STRINGP` | `XSTRINGP` (uc-array 930-942) | x | `T` or `NIL` |
| `MISC 379` (573) `ARRAYP` | `XARRAYP` (2269-2272) | x | `T` or `NIL` |
| `MISC 219` (333) `INTEGERP` | `XFIXP` (1124-1135) | x | `T` or `NIL` |
| `MISC 514` (1002) `CHARACTERP` | `XCHARACTERP` (2284-2287) | x | `T` or `NIL` |
| `MISC 504` (770) `VECTORP` | `XVECTORP` (uc-array 919-928) | x | `T` or `NIL` |
| `MISC 361` (551) `ARRAY-LENGTH` | `XAIXL` (uc-array 824-833) | array | `FIX` length |
| `MISC 362` (552) `ARRAY-ACTIVE-LENGTH` | `XAAIXL` (uc-array 835-844), `XAIXL1` | array | `FIX` fill pointer or length |
| `MISC 323` (503) `ARRAY-HAS-LEADER-P` | `XAHLP` (uc-array 1737-1744) | array | `T` or `NIL` |
| `MISC 490` (752) `ARRAY-RANK` | `XARRAY-RANK` (uc-array 846-851) | array | `FIX` rank |
| `MISC 489` (751) `ARRAY-LEADER-LENGTH` | `XARRAY-LEADER-LENGTH` (uc-array 853-860) | array | the leader length word or `NIL` |
| `MISC 491` (753) `ARRAY-DIMENSION` | `XARRAY-DIMENSION`, `ARRAY-DIMENSION` (uc-array 958-992), `ARRAY-IMPLICIT-DIMENSION` (994-1023) | array, n | dimension `n` |
| `MISC 510` (776) `NAMED-STRUCTURE-P` | `XNAMED-STRUCTURE-P` (2317-2353) | x | a symbol or `NIL` |
| `MISC 210` (322) `ASSQ` | `XASSQ` (1909-1924) | key, alist | the element or `NIL` |
| `MISC 408` (630) `%POINTER-DIFFERENCE` | `XPDIF` (1688-1692) | p1, p2 | `FIX` |
| `MISC 314` (472) `%P-LDB` | `XPLDB`, `XLLDB1` (1205-1221) | ppss, pointer | `FIX` |
| `MISC 315` (473) `%P-DPB` | `XPDPB` (1407-1421), `XDPB-ZERO` (1551-1555) | value, ppss, pointer | `NIL` (or `FIX`, 19.7) |
| `MISC 196` (304) `%POINTER` | `XDAT` (1168-1172) | x | `FIX` of its pointer |
| `MISC 293` (445) `%P-POINTER` | `XPDAT`, `XPDAT1` (1636-1641) | pointer | `FIX` of the pointer field there |
| `MISC 389` (605) `%P-LDB-OFFSET` | `XOPLDB` (1190-1194), `XOMR0` (1700-1704), `XLLDB1` | ppss, pointer, offset | `FIX` |
| `MISC 409` (631) `%P-CONTENTS-AS-LOCATIVE` | `XPCAL`, `XPCAL1` (1672-1682) | pointer | `DTP-LOCATIVE` |
| `MISC 410` (632) `%P-CONTENTS-AS-LOCATIVE-OFFSET` | `XPCALO` (1684-1686), `XOMR0`, `XPCAL1` | pointer, offset | `DTP-LOCATIVE` |
| `MISC 412` (634) `%STORE-CONDITIONAL` | `XSTACQ` (uc-cadr 187-211) | pointer, old, new | `T` or `NIL` |
| `MISC 432` (660) `%REGION-NUMBER` | `XRGN` (uc-pf 1250-1271) | x | `FIX` region or `NIL` |
| `MISC 350` (536) `%ASSURE-PDL-ROOM` | `XAPDLR` (uc-cr 1711-1720) | n | `t` unchanged |
| `MISC 447` (677) `%MAKE-EXPLICIT-STACK-LIST` | `XMESL` (uc-cr 1743-1765) | e1 ... en, n | a list on the stack |
| `MISC 467` (723) `%MAKE-EXPLICIT-STACK-LIST*` | `XMESL*` (uc-cr 1767-1776) | e1 ... en, n | a dotted list on the stack |
| `MISC 201` (311) `%SPREAD` | `XSPREAD` (uc-cr 1815-1840) | list | pushes the elements |
| `MISC 419` (643) `SHRINK-PDL-SAVE-TOP` | `XSHRINK-PDL-SAVE-TOP` (uc-cr 2830-2833) | value, n | value |
| `MISC 252` (374) `POP-M-FROM-UNDER-N` | `XPOP-M-FROM-UNDER-N` (uc-cr 2876-2894) | n, k | `t` unchanged |

Every row is a MISC row (`MISC` or `MISC1` by its number, section 6.6).
Unless a subsection says otherwise the result goes to `t` with CDR code
0 and is delivered by 6.6.

### 19.2 Shared definitions

Delivery, pops, typed reads, addresses and continuations are 16.2's.
Two more:

**Frame size.** `d` := `(sp - ap - 1) mod 1024`: the CADR computes the
frame size in the 10-bit PDL-buffer index (`M-A-1 PDL-POINTER A-AP`,
uc-cr 1713, 1838), so it is taken modulo 1024. The limit these rows enforce is 248
words past the function word (370 octal: "fudge factor of 10" for
compiler pushes, uc-cr 1714-1716); ordinary pushes are not checked
against it. `d` is the true frame size while the frame is under 1024
words, which every frame the compiler builds is.

**The list store.** `QRAR4` (uc-fctns 706-713): the funnel's typed write
`lm_write_typed(vm, pointer(c), LM_KIND_TRANSPORT_WRITE, v)`. It follows
the cell by the `TRANSPORT-WRITE` outcomes (a `DTP-NULL`, `DTP-TRAP` or
`DTP-FREE` word is overwritten, 5), stores `v`'s typed pointer with the
CDR code of the word it replaces, and runs the write test; the write
test's copying outcomes are 5's (`lm_alloc_write_test` for the extra
PDL; the stack-closure outcome stops).

### 19.3 RPLACA, SETCAR, RPLACD and SETCDR

Each pops `v`, then `x`, as typed pointers (`M-T`, `M-S`), and sets the
return value `r` (`M-A`): `x` for RPLACA and RPLACD, `v` for SETCAR and
SETCDR. Then:

**The CAR store** (`XSETCAR1`, dispatch `QRACDT`, uc-fctns 837-866), on
`x`'s data type:

* `DTP-LIST` (14), `DTP-LOCATIVE` (13): the list store of 19.2 at
  `pointer(x)`.
* `DTP-INSTANCE` (23): the CADR sends the instance the `:SET-CAR`
  message (`XSETCARCDR-INSTANCE`, 717-726). The runtime stops
  `UNIMPLEMENTED`, as 12.13 does for CAR of an instance.
* Any other: trap 6333 `ARGTYP CONS M-S 0 RPLACA`, both arguments
  popped. The restart `RPLACA` (entry 6332, resuming at 6333) reruns this dispatch on the
  replacement in `M-S`; `r` is not recomputed, so RPLACA restarted
  returns the original `x`.

**The CDR store** (`XSETCDR1`, dispatch `QRDCDT`, 871-900), on `x`'s data
type. `lm_rplacd(vm, x, v)` is this step with its traps and stops, with
`r` = `x` on the forwarding path's stack; it
neither pops nor sets `t`.

* `DTP-LOCATIVE`: the list store at `pointer(x)`, as the CAR store does
  (the dispatch entry is `QRAR4`, "NOTE CAR!!", 884): the cell keeps its
  CDR code. A locative's cdr is the cell's contents, as in 12.4.
* `DTP-SYMBOL` (3), by the cdr-of-symbol mode of 12.2 (`QRDRSY`,
  `RPLACD-SYM-DISPATCH`, 750-762): mode 3, `x` := a `DTP-LOCATIVE` with
  pointer `pointer(x) + 3` (the property-list cell; 16.2's address rule)
  and the CDR store runs again on it (`QRDPRP`, 764-766). `NIL` is not
  special: in mode 3, `RPLACD` of `NIL` stores into `NIL`'s property
  cell. Modes 0-2: trap 6366 `ARGTYP CONS M-S 0 RPLACD`, restart `RPLACD`
  (entry 6364, resuming at 6365), which reruns the CDR store on the replacement.
* `DTP-INSTANCE`: the `:SET-CDR` message; the runtime stops
  `UNIMPLEMENTED`.
* `DTP-LIST`: the cons store below.
* Any other: trap 6365 `ARGTYP CONS M-S 0 RPLACD`, restart entry 6364 (resuming at 6365).

**The cons store** (`QRDR3`, 768-807), for a list `x`:

1. Typed read by `TRANSPORT-CDR` at `pointer(x)`: the word `w` (`M-I`)
   and its location `L` (12.2, 12.4 step 1).
2. On `w`'s CDR code (`RPLACD-CDR-DISPATCH`):
   * 0, `CDR-NORMAL`: the list store of 19.2 at `L + 1` (16.2's address
     rule) (`RPLACD-FULL-NODE`).
   * 1, `CDR-ERROR`: trap 6375 `BAD-CDR-CODE VMA`, `VMA` the location
     `L` with `x`'s data type. No restart.
   * 2, `CDR-NIL`: if `v` is `NIL` (same object), nothing is stored,
     but the write test runs on the unchanged car word,
     `lm_alloc_write_test(vm, L, w)`, as the CADR's `QRDR2` does (`RPLACD-NEXT-NIL` jumps there, uc-fctns
     793-797; `GC-WRITE-TEST` dispatches on `MD`, which holds `w`, with
     `VMA` at `L`, uc-parameters 369-371). The test is not redundant: a
     store with no write test, such as `%MAKE-LIST`'s fill (allocator
     contract 7, 9), can leave `w` pointing into the extra PDL, and this
     test then copies it out and rewrites `L`, so the row can allocate.
     A stack-closure car stops as the list store's write test does
     (19.11).
     Otherwise as 3.
   * 3, `CDR-NEXT`: the cell has no cdr word, so it is moved to a new
     full cons and the old car word forwarded to it (`RPLACD-CDR-NEXT`,
     789-807):
     1. Push `r`, then the location word (`L` with `x`'s data type, the
        CADR's `VMA`), both raw with CDR code 0.
     2. If the representation type of the page holding `L` is not
        `LIST` (0; the map's meta bits, `%%REGION-REPRESENTATION-TYPE`,
        `qcom` 91-92), trap 6414 `RPLACD-WRONG-REPRESENTATION-TYPE M-S`,
        no restart, the two words pushed (`ARG-POPPED 0 (PP 1) M-T`).
     3. Push `w` (whole word) and `v`.
     4. `ar` := the area of `L` as `%AREA-NUMBER` gives it (`XARN`, uc-pf
        1234-1244): `FIX` of the area number, or `NIL` when `L` is in no
        region, which `lm_alloc` reads as the default area.
     5. The cons of the allocator's `CONS` row with area spec `ar`
        (`QCONS`, uc-sa 121-136; `docs/microcode-notes/allocator-contract.md` section 9):
        `lm_alloc(LIST, ar, 2)` giving `c`; pop `v`, store its typed
        pointer with `CDR-ERROR` at `c + 1`, write test; pop `w`, store
        its typed pointer with `CDR-NORMAL` at `c`, write test.
     6. Pop the location word; raw write at its pointer `L` of the word
        `DTP-HEADER-FORWARD` (11), pointer `c`, CDR code 0, after the
        write test (`lm_write_tested`).
     7. Pop `r` (the CADR returns the popped word, which is `r`).

     The CADR can take a sequence break in the allocation ("THIS CODE
     CAN SEQUENCE BREAK", 790); the runtime takes them at instruction
     boundaries only (12.15 U8).

Then `t` := `r`; deliver. Stack effect: pops 2 (the cons store's pushes
are popped again), then the delivery's.

### 19.4 Symbol cells and functions

**VALUE-CELL-LOCATION and PACKAGE-CELL-LOCATION** (`XCL1`, uc-fctns
2102-2108): `k` := 1 (value cell) or 4 (package cell). The word at `sp`
must be `DTP-SYMBOL`, by `TRAP-UNLESS-SYM` (uc-par 1759-1792: every
other data type traps), else trap 7773 `ARGTYP SYMBOL PP T`, the argument
not popped; the entry names no restart. Pop it; `t` := the
`DTP-LOCATIVE` word with pointer `pointer(symbol) + k` (16.2's address
rule). Nothing is read: the result is the cell's address, whatever the
cell holds; an external-value-cell pointer in the value cell is not
followed. Pops 1. The same entry serves `FUNCTION-CELL-LOCATION` (`k` =
2) and `PROPERTY-CELL-LOCATION` (`k` = 3), rows outside this group.

**The cell read without a trap.** %EXTERNAL-VALUE-CELL, BOUNDP and
FBOUNDP read a symbol cell by `TRANSPORT-IVC`, whose outcomes are those of section 1's sources for that kind: an external-value-cell pointer and
the one-Q, header and body forwards are followed to the word they name,
so a special variable's value is found in its external cell;
`DTP-NULL`, `DTP-TRAP`, `DTP-FREE` and the unused codes are returned
without trapping ("not using contents, don't barf if null", 2302); the
other outcomes (the `DTP-GC-FORWARD` halt, the old-space and
`DTP-SELF-REF-POINTER` stops) are section 1's. The read gives the word
and its location `L`: the address of the word returned, after the
forwards it followed (the CADR's `VMA`).

**Restarts with `k` in `M-1`.** BOUNDP, FBOUNDP, SYMEVAL and FSYMEVAL
keep the cell offset `k` in `M-1`, which a trap saves (3.1). A restart
uses `M-1` as the error handler leaves it, whole, and the cell address
`pointer(symbol) + M-1` follows 16.2's address rule.

**%EXTERNAL-VALUE-CELL** (`XEVC`, uc-fctns 2094-2099). VALUE-CELL-LOCATION's
check and pop (the routine calls `XVCL`): a non-symbol at `sp` traps
7773 as above, not popped, no restart. Then the `TRANSPORT-IVC` read at
`pointer(symbol) + 1` (the value cell). `t` := the `DTP-LOCATIVE` word
with pointer `L` (2099). For a value cell holding an external-value-cell
pointer, as a special or closed-over variable's does, the result
addresses the external cell; otherwise the value cell itself. The value
read is not used. Pops 1.

**BOUNDP and FBOUNDP** (`XBOUNP`, `XFCTNP`, `XBOUNP1`, 2289-2305).
`k` := 1 for BOUNDP (the value cell) or 2 for FBOUNDP (the function
cell), kept in `M-1`.

1. The word at `sp` must be `DTP-SYMBOL` (`TRAP-UNLESS-SYM`), else trap
   10155 `ARGTYP SYMBOL PP 0 XBOUNP1`, not popped, `t` unchanged. The
   restart (entry 10154, resuming at `XBOUNP1`, 10155) reruns the check
   on the replacement left at `sp`, with `k` from `M-1`. BOUNDP and
   FBOUNDP share the entry; `M-1` tells them apart.
2. Pop it. The `TRANSPORT-IVC` read at `pointer(symbol) + k`.
3. `t` := `NIL` if the word returned is `DTP-NULL` (1); any other data
   type gives `T`.

Pops 1.

**SYMEVAL and FSYMEVAL** (`XSYMEV`, `XFCTEV`, `XSYME2`, 2123-2136). `k`
:= 1 for SYMEVAL or 2 for FSYMEVAL, kept in `M-1`.

1. The check of BOUNDP step 1, with its own entry: trap 10007 `ARGTYP
   SYMBOL PP T XSYME2`, not popped, `t` unchanged. The restart (entry
   10006, resuming at `XSYME2`, 10007) reruns the check on the
   replacement at `sp`, `k` from `M-1`.
2. Pop it. Typed read by `TRANSPORT` at `pointer(symbol) + k`, with
   4.1's outcomes: external-value-cell pointers and forwards are
   followed; `DTP-TRAP`, `DTP-FREE` and new-space `DTP-NULL` (an unbound
   variable or an undefined function) take the transport trap protocol
   of 4.1, `t` at the trap being the previous instruction's `t`, and
   the replacement word, not dispatched again, is the word returned.
3. `t` := the typed pointer of the word returned.

Pops 1.

**%FUNCTION-INSIDE-SELF** (`XFUNCTION-INSIDE-SELF`, uc-cr 2943-2955).
No arguments. `s` := the word `SELF` (4.6 step 1) with its CDR code
cleared, put in `t`. On the data type of `s`:

* `DTP-INSTANCE` (23): `TRANSPORT-HEADER` read at `pointer(s)`, giving
  the instance header `h` (its data type is not checked); then typed
  read (`TRANSPORT`) at `pointer(h) + 4`, the descriptor's
  `%INSTANCE-DESCRIPTOR-FUNCTION` word (qcom 1372; the offsets of
  `docs/microcode-notes/callee-contract.md` 6.1). `t` := the typed pointer of the word
  returned.
* `DTP-CLOSURE` (20), `DTP-ENTITY` (25): typed read (`TRANSPORT`) at
  `pointer(s)`, the closure's function (the read of the CAR step,
  `QCAR4`, uc-fctns 29-31); `t` := the typed pointer of the word
  returned.
* Any other data type, `DTP-STACK-CLOSURE` and `NIL` included: `t`
  stays `s`.

Pops 0. A `TRANS-TRAP` in the header read runs 18.B5's protocol; one in
a `TRANSPORT` read runs 4.1's. At either, `t` is `s`.

**%ARGS-INFO** (`XARGI`, `XARGI0`, uc-cr 3006-3053; `XARGI-DISPATCH`,
uc-par 1831-1864). Pop the function into `g` (`M-S`, typed pointer).
The walk is the one `docs/microcode-notes/callee-contract.md` 12.4 step 1 runs for
`INTERNAL-APPLY`; this row returns the whole descriptor. Repeat, on the
data type of `g`:

* `DTP-SYMBOL` (`XARGI3`): `g` := the typed pointer of the word the
  `TRANSPORT` read at `pointer(g) + 2` (the function cell) returns;
  repeat.
* `DTP-CLOSURE`, `DTP-ENTITY`, `DTP-STACK-CLOSURE` (`XAGICL`): `t` :=
  `DTP-LIST` with pointer `pointer(g)`; run the CAR step of 12.3 on it
  (a `TRANSPORT` read at `pointer(g)`); `g` := the resulting `t`;
  repeat.
* `DTP-U-ENTRY` (`XAGUE1`): raw read of the word `me` at
  `A-V-MICRO-CODE-ENTRY-AREA + pointer(g)` (callee contract 3 step 2;
  there is no range check against `%NUMBER-OF-MICRO-ENTRIES` here, the
  address follows 16.2's rule). If `me` is not `DTP-FIX`, the function
  is no longer microcoded: `g` := the typed pointer of the word the
  `TRANSPORT` read at the same address returns (the CADR dispatches the
  word it read through `TRANSPORT`, `XAGUE3`); repeat. Otherwise
  `t` := the typed pointer of the word the `TRANSPORT` read at
  `A-V-MICRO-CODE-ENTRY-ARGS-INFO-AREA + pointer(g)` returns; end.
* `DTP-FEF-POINTER` (`XAGM1`): `t` := the typed pointer of the word the
  `TRANSPORT` read at `pointer(g) + 3` (`%FEFHI-FAST-ARG-OPT`,
  `strata/fef.dl`) returns; end.
* `DTP-ARRAY-POINTER` (`XAGAR1`): `TRANSPORT-HEADER` read at
  `pointer(g)` giving `h` (its data type is not checked); `r` := its
  rank (bits 12-14); `t` := `FIX (r + 64 r)`, the rank in both
  `%%ARG-DESC-MAX-ARGS` (bits 0-5) and `%%ARG-DESC-MIN-ARGS` (bits 6-11,
  qcom 530-531); end.
* `DTP-STACK-GROUP` (`XAGISG`): `t` := `FIX 77` (octal), all ones in
  `%%ARG-DESC-MAX-ARGS` and every other bit 0; end.
* `DTP-NULL`, `DTP-FIX`, `DTP-EXTENDED-NUMBER`, `DTP-LOCATIVE`,
  `DTP-LIST`, `DTP-SMALL-FLONUM`, `DTP-SELECT-METHOD`, `DTP-INSTANCE`,
  `DTP-CHARACTER` (the dispatch's return entries): `t` := `FIX 1000077`
  (octal), `%%ARG-DESC-INTERPRETED` (bit 18, qcom 527) and all ones in
  `%%ARG-DESC-MAX-ARGS`; end.
* `DTP-TRAP`, `DTP-FREE`, `DTP-SYMBOL-HEADER`, `DTP-HEADER`, the
  forwards 8-12, `DTP-ARRAY-HEADER`, `DTP-INSTANCE-HEADER`,
  `DTP-SELF-REF-POINTER` and the unused codes 29-31: the CADR halts
  (`ILLOP`); the runtime stops with a report naming the row and the
  type.

Deliver `t`. Pops 1. Every iteration makes a funnel read, so 3.2's
work budget bounds the walk: a function cell chain or closure chain
that loops reaches 3.2's limit and stops `UNIMPLEMENTED` with 3.2's report and state. `t` changes only in the
closure step, which leaves it the new `g`, and at the end; at a trap
in a symbol, U-entry or FEF read, `t` is the previous instruction's
`t` or the last closure step's result.

### 19.5 Type predicates

**NUMBERP** (`XNUMBP`; dispatch `POPJ-IF-NOT-NUMBER`, uc-par 1795-1827).
Pop x; on its data type: `DTP-FIX` (5), `DTP-EXTENDED-NUMBER` (6) and
`DTP-SMALL-FLONUM` (21) give `T`; `DTP-TRAP` (0), the forwards 8-12,
`DTP-SELF-REF-POINTER` (27) and the unused codes 29-31 halt (`ILLOP`;
the runtime stops with a report); every other type gives `NIL`. Pops 1.

**FIXNUMP** (`XFIXNUMP`). Pop x; `T` if its data type is `DTP-FIX`, else
`NIL`, for every data type. Pops 1.

**STRINGP** (`XSTRINGP`, uc-array 930-942). Pop x. If x is not
`DTP-ARRAY-POINTER` (17), `NIL` (a stack group is not a string).
Otherwise `TRANSPORT-HEADER` read at `pointer(x)` giving `h`: `T` if
the rank (bits 12-14) is 1 and the array type (bits 19-23) is
`ART-STRING` (9) or `ART-FAT-STRING` (16), else `NIL`. The header's own
data type is not checked. Pops 1.

**NAMED-STRUCTURE-P** (`XNAMED-STRUCTURE-P`, uc-fctns 2317-2353):

1. Pop x (`M-A`). If it is not `DTP-ARRAY-POINTER`, `t` := `NIL`, end.
2. `TRANSPORT-HEADER` read at `pointer(x)`: `h` and its location `L`.
   If bit 10 of `h` (`%%ARRAY-NAMED-STRUCTURE-FLAG`) is clear, `NIL`.
3. If `h` has a leader (bit 17): raw read at `L - 1`; if its pointer
   (all 25 bits) is at most 1, `NIL` (the leader has no element 1).
   Otherwise the slot is leader element 1, at `L - 3`.
4. If `h` has no leader: the slot is element 0, found by the
   one-dimensional decode of 16.7 entered at its step 2 with the rank
   forced to 1 (`ARRAY-DECODE-1-FORCE-A-Q`, uc-array 443-462): the
   header is read again by `TRANSPORT-HEADER`; `E` := `L + 1` for rank
   0, else `L` plus the rank, so the dimension words are skipped; then
   16.7 step 3 runs on the header with its rank field replaced by 1
   (long length: raw read at `L + 1`, `S` := its pointer, `E` := `E +
   1`; displaced: the displaced setup with this `E`; a header that is
   not `DTP-ARRAY-HEADER`, trap 10471, which 16.7 names). There is no
   subscript check (`M-Q` = -1, which the signed compare never finds at
   or above `S`). If `S` is 0, `NIL`; otherwise the slot is at `E`.
5. `TRANSPORT` read of the slot, `r` := its typed pointer. `DTP-SYMBOL`:
   `t` := `r`. `DTP-CLOSURE` (20): `TRANSPORT` read at `pointer(r)` (the
   closure's function, the CAR step on `r` as a list); `t` := that word's
   typed pointer if it is a symbol, else `NIL`. Any other: `NIL`.

Pops 1. The leader reads of step 3 are raw (`CHECK-PAGE-READ` with no
transport dispatch, 2328-2333); the slot read of step 5 is typed.

**ARRAYP** (`XARRAYP`) and **CHARACTERP** (`XCHARACTERP`). Pop x; `T`
if its data type is `DTP-ARRAY-POINTER` (17), respectively
`DTP-CHARACTER` (28), else `NIL`, for every data type (a stack group is
not an array). Nothing is read. Pops 1.

**INTEGERP** (`XFIXP`, uc-fctns 1124-1135). Pop x.

1. `DTP-FIX`: `T`.
2. `DTP-EXTENDED-NUMBER` (6): `t` := `T`, then `TRANSPORT-HEADER` read
   at `pointer(x)` giving `h` (its data type is not checked). `T` if
   `h`'s `%%HEADER-TYPE-FIELD` (bits 19-23, qcom 335) is
   `%HEADER-TYPE-BIGNUM` (6, `word.dl` `Q-HEADER-TYPES`), else `NIL`.
3. Any other data type: `NIL`.

Pops 1. A `TRANS-TRAP` in the header read runs 18.B5's protocol, with
`t` = `T`. The CADR compares the header type with `M-4`, set before the
read, and `M-4` is not among the registers a stack group saves (3.1),
so a proceed of that trap cannot be resumed as the CADR would: a
proceed stops `UNIMPLEMENTED` (19.11, MQ9).

**VECTORP** (`XVECTORP`, uc-array 919-928). Pop x (`M-A`). If it is not
`DTP-ARRAY-POINTER`, `NIL`. Otherwise `TRANSPORT-HEADER` read at
`pointer(x)` giving `h`: `T` if its rank (bits 12-14) is 1, else `NIL`,
whatever the array type, displaced and leader bits. The header's own
data type is not checked. Pops 1.

### 19.6 ARRAY-LENGTH

`XAIXL` (uc-array 824-833). Pop the array into `M-A` and run `GAHDR`
(16.7), whose trap 10767 restarts by the error-table entry at 10770, resuming at
`GAHDR` (10771; the
`CALLS-SUB ARRAY-LENGTH` entry at 11016 attributes the trap to this
row). If the displaced bit (16) of `h` is clear, `t` := `FIX S`.
Otherwise raw read at `E + 1` (the displaced length word) and `t` :=
`FIX` of its pointer. Pops 1. The fill pointer is not consulted
(`ARRAY-ACTIVE-LENGTH` does that, and so does LENGTH, 16.5 step 5).

The four rows below begin as ARRAY-LENGTH does: pop the array into
`M-A` and run `GAHDR` (16.7), whose trap 10767 restarts at `GAHDR`
(10771); the `CALLS-SUB` entry after each row's call names the row the
trap is reported under. `h`, `L`, `D`, `E` and `S` are `GAHDR`'s. Each
pops 1.

**ARRAY-ACTIVE-LENGTH** (`XAAIXL`; `CALLS-SUB ARRAY-ACTIVE-LENGTH` at
11025). If the leader bit (17) of `h` is set, raw read at `L - 2`,
leader element 0 (the fill pointer), whatever the leader's length: a
leader of length 0 has no element 0, and the word below its length word
is read all the same, as on the CADR. If that word's data type is
`DTP-FIX`, `t` := `FIX` of its pointer. Otherwise (no leader, or a
first leader element that is not a fixnum) `t` := ARRAY-LENGTH's
result from `GAHDR`'s registers (`XAIXL1`): `FIX S`, or for a
displaced array `FIX` of the pointer of the word read raw at `E + 1`.

**ARRAY-HAS-LEADER-P** (`XAHLP`; 12130). `t` := `T` if bit 17 of `h` is
set, else `NIL`.

**ARRAY-RANK** (`XARRAY-RANK`; 11034). `t` := `FIX D`, the rank (bits
12-14 of `h`, 0 to 7).

**ARRAY-LEADER-LENGTH** (`XARRAY-LEADER-LENGTH`; the entry at 11037
reads `CALLS-SUB ARRAY-ACTIVE-LENGTH`, copied from that row in the
source, and the trap package receives it as it stands). Leader bit
clear: `t` := `NIL`. Set: raw read at `L - 1`; `t` := the typed pointer
of the word read, bits 0-29 as stored. The leader length is the word's
bits 0-17 (16.7), but the row returns the whole typed pointer
(`Q-TYPED-POINTER MD`, uc-array 860), not the field.

**ARRAY-DIMENSION** (`(ARRAY-DIMENSION array n)`, n at `sp`):

1. n must pass `TRAP-UNLESS-FIXNUM` (13.3), else trap 11161 `ARGTYP
   FIXNUM PP 1 XARRAY-DIMENSION`, nothing popped; the restart
   (`XARRAY-DIMENSION`, 11161) reruns this step on the replacement.
2. Pop n: `c` := its pointer (`M-C`; a negative fixnum is a large `c`).
   Pop the array into `M-A` and run `GAHDR` as above.
3. If `c >= D`, trap 11165 `BAD-ARRAY-DIMENSION-NUMBER M-A M-C
   XARRAY-DIMENSION-1`; the restart (`XARRAY-DIMENSION-1`, 11164) reruns
   this step on `M-C`. The step first checks `c < 0` (trap 11164 with
   the same entry), which cannot fire: `c` is a 25-bit pointer. A rank-0 array traps for every `c`.
4. The order is the world's, read as in 18.B3 (`A-ARRAY-INDEX-ORDER`,
   state.json A 94, compared whole with `A-V-NIL`). The header stores
   all dimensions but one, the implicit one: dimension 0 when the order
   is not `NIL` (row-major), dimension `D - 1` when it is `NIL`.
   * Not `NIL` and `c` not 0: raw read at `E - c`; `t` := the word
     read, whole, CDR code included (`((M-T) MD)`, uc-array 979).
   * `NIL` and `c + 1` not `D`: raw read at `E - D + c + 1`; `t` := the
     word read, whole.
   * Otherwise `t` := `FIX` with bits 0-24 of the implicit dimension
     (`XARRAY-IMPLICIT-DIMENSION`, 989-992).
5. **The implicit dimension** (`ARRAY-IMPLICIT-DIMENSION`): `len` :=
   ARRAY-LENGTH's value from `GAHDR`'s registers (`XAIXL1`: `S`, or for
   a displaced array the pointer of the word read raw at `E + 1`). If
   `D` is 1 the dimension is `len`. Otherwise `p` := the product of the
   pointers of the `D - 1` stored dimension words, read raw at `E - 1`,
   `E - 2`, down to `E - D + 1` in that order, each product kept to its
   low 32 bits as a signed value (`MPY`, uc-arith 33-39). If `len` is 0
   the dimension is 0. Otherwise, if `p` is 0, trap 12732
   `DIVIDE-BY-ZERO`, which names no restart (`DIV`, uc-arith 45-59);
   else the dimension is `len / p`, signed 32-bit, truncated toward
   zero.

Pops 2.

### 19.7 Pointer subprimitives: %POINTER-DIFFERENCE, %P-LDB, %P-DPB

None checks a data type of its pointer arguments, and each address is
the argument's pointer field (bits 0-24).

**%POINTER-DIFFERENCE** (`XPDIF`). Pop p2, then p1. `t` := `FIX` with
pointer `(pointer(p1) - pointer(p2)) mod 2^25`, which reads as a signed
fixnum by 13.2 (the CADR subtracts p2's pointer from p1's whole word and
keeps bits 0-24). No trap. Pops 2.

**%P-LDB** (`(%P-LDB ppss pointer)`; `XPLDB`, `XLLDB1`):

1. Pop the pointer `p`. Raw read at `pointer(p)`: `u` := the whole
   32-bit word (CDR code and data type included; the word may be
   unboxed). The CADR keeps the address in `VMA` (`DEFAULT-ARG-LOCATIONS
   %P-LDB PP VMA`, 6721).
2. ppss, at `sp`, must pass `TRAP-UNLESS-FIXNUM` (13.3: `DTP-FIX` and
   `DTP-CHARACTER` pass), else trap 6726 `ARGTYP FIXNUM PP 0`, no
   restart, `p` popped.
3. `s` := bits 0-5 of ppss, `p'` := bits 6-11. `s` = 0: pop ppss; `t` :=
   `FIX 0` (`XLDB-ZERO`).
4. `s` above 25: trap 6731 `ARGTYP FIXNUM-FIELD PP 0`, no restart, state
   as at step 2.
5. Pop ppss. `p'` above 32: the routine's rotation field is negative and
   would reach other fields of the instruction it builds; the runtime
   stops `UNIMPLEMENTED` naming the row and `p'` (19.12 MQ2). Otherwise
   `t` := `FIX` with pointer `rotr32(u, p' mod 32) AND (2^s - 1)`.

This is `%LOGLDB`'s extraction with the whole word in place of a 25-bit
pointer; 6726 and 6731 are the entries `%LOGLDB` uses. Pops 2.

**%P-DPB** (`(%P-DPB value ppss pointer)`; `XPDPB`):

1. Pop the pointer `p` (whole word). Raw read at `pointer(p)`: `u` :=
   the whole word (`M-1`); the address stays in `VMA`.
2. ppss, at `sp`, must pass `TRAP-UNLESS-FIXNUM`, else trap 7112
   `ARGTYP FIXNUM PP 1`, no restart, `p` popped (`DEFAULT-ARG-LOCATIONS
   %P-DPB PP PP VMA`, 7106).
3. `s` := bits 0-5 of ppss. `s` = 0 (`XDPB-ZERO`): `t` := `FIX` with
   pointer bits 0-24 of `u`; pop ppss and value; nothing is written.
   The result is then the word's pointer, not `NIL`: the routine shares
   DPB's zero-size exit.
4. `p'` := bits 6-11 of ppss; pop ppss. Pop the value (whole word, no
   type check).
5. If `s + p'` is above 32, the runtime stops `UNIMPLEMENTED` naming the
   row, `s` and `p'` (19.12 MQ3). Otherwise raw write at `pointer(p)` of
   `u` with bits `p'` to `p' + s - 1` replaced by the value's bits 0 to
   `s - 1`. The write is raw: no transport, no write test, CDR code and
   data type are bits like any other ("VMA can be left pointing at
   unboxed data", 1416).
6. `t` := `NIL`.

Pops 3 in every completed case.

**%POINTER** (`XDAT`). Pop x (no type check). `t` := `FIX` with x's
pointer, CDR code 0. No memory access, no trap. Pops 1.

**%P-POINTER** (`XPDAT`, `XPDAT1`). Pop p. Raw read at `pointer(p)`:
no transport dispatch, so a forward, a `DTP-NULL` or an unboxed word
there is read as stored. `t` := `FIX` with the word's pointer (bits
0-24). This is 12.12's %P-DATA-TYPE with the pointer field in place of
the data type. Pops 1.

**%P-LDB-OFFSET** (`(%P-LDB-OFFSET ppss pointer offset)`; `XOPLDB`,
joining %P-LDB at `XOPLD1`):

1. Pop the offset `o`, then the pointer `p`, whole words with no type
   check (`M-B`, `M-C`: `DEFAULT-ARG-LOCATIONS %P-LDB-OFFSET PP M-C
   M-B`, uc-fctns 1190).
2. `TRANSPORT-HEADER` read at `pointer(p)`, keeping its location `L`,
   as 12.12 %P-CONTENTS-OFFSET step 1.
3. Raw read at `(L + pointer(o)) mod 2^25`, the sum wrapping as 12.12
   step 2's does; `XOMR0` makes this read with `CHECK-PAGE-READ` and no
   transport dispatch (1704). `u` := the whole word.
4. %P-LDB's steps 2-5 on `u` with ppss at `sp`: traps 6726 and 6731
   (no restart; `p` and `o` popped), the size-0 result, the stop for a
   position above 32 (MQ2).

Pops 3.

**%P-CONTENTS-AS-LOCATIVE** (`XPCAL`, `XPCAL1`). The row picks up the
pointer field of an external-value-cell pointer, a `DTP-NULL` or any
invisible word as a locative (uc-fctns 1672-1674):

1. Pop p (typed pointer). Raw read at `pointer(p)`: `w`. Nothing is
   followed or trapped on.
2. **The old-space step** (`TRANS-OLD0`, uc-tr 25-35), whatever `w`'s
   data type: if the page holding `pointer(w)` is old space, the CADR
   copies the object (or takes its GC forward), writes the new pointer
   back into the word at `pointer(p)` and repeats this step on it. The
   runtime has no collector (allocator contract 10): it stops
   `UNIMPLEMENTED` naming the collector, as a typed read of an
   old-space pointer does. The test is 19.13's `lm_mem_old_space`;
   otherwise nothing is written (MQ7).
3. `t` := `DTP-LOCATIVE` with `w`'s pointer, CDR code 0.

Pops 1. No trap.

**%P-CONTENTS-AS-LOCATIVE-OFFSET** (`(POINTER OFFSET)`; `XPCALO`).
%P-LDB-OFFSET's steps 1-3 (pop `o`, then `p`; the header read; the raw
read at `(L + pointer(o)) mod 2^25`) give `w`; then
%P-CONTENTS-AS-LOCATIVE's steps 2 and 3, the old-space step's write-back
going to the word at `(L + pointer(o)) mod 2^25`. Pops 2.

**%STORE-CONDITIONAL** (`(%STORE-CONDITIONAL pointer old new)`;
`XSTACQ`):

1. Pop new, then old, as typed pointers (`M-A`, `M-B`).
2. The pointer, at `sp`, must have data type `DTP-LOCATIVE` (13), else
   trap 120 `ARGTYP LOCATIVE PP 0`, no restart, new and old popped.
   Pop it.
3. `TRANSPORT-READ-WRITE` read at its pointer, with location (12.2):
   the word `w` at `L`. The kind's outcomes are those of section 1's sources for `TRANSPORT-READ-WRITE`; on a page that is not old
   space (map bit 19 set) they equal `TRANSPORT`'s for every data type.
4. If old differs from `w`'s typed pointer, `t` := `NIL`; nothing is
   written.
5. Otherwise write at `L` the word with `w`'s CDR code and new's typed
   pointer, by the funnel's raw write after the write test
   (`lm_write_tested`, as 18.B2's `ART-Q-LIST` store), and `t` := `T`.

Pops 3. The CADR takes no sequence break between the read and the
write (`CHECK-PAGE-READ-NO-INTERRUPT`, uc-cadr 201); the runtime takes
events only between instructions (3.2), so the row is as atomic as the
CADR's.

**%REGION-NUMBER** (`XRGN`). Pop x (no type check). `lm_region_number(vm,
pointer(x), &r)` (allocator contract 12; 19.13): `t` := `FIX r`, or
`NIL` when no region holds the address. No trap; an address outside the
paged space stops as that interface says. Pops 1.

### 19.8 ASSQ

`XASSQ` (uc-fctns 1909-1924). Arguments `(KEY ALIST)`. Pop the alist
into `t` and the key into `k` (`M-D`), both as typed pointers; the alist
is also kept as `M-B`. Repeat:

1. If `t` is `NIL`, the result is `NIL`.
2. Run the CAR-and-CDR step of 12.5 on `t`: the element `e` (`M-A`) and
   the cdr. Push the cdr (raw push, CDR code 0).
3. Run the CAR step of 12.3 on `e` (the element's key; an element that
   is not a list takes the CAR step's error modes, so `NIL` gives
   `NIL`).
4. Pop the pushed cdr into `t`. If the key of step 3 is `k` (same
   object), the result is `e`; else go to 1.

Deliver the result. Pops 2. The work budget of 3.2 bounds the walk, as it bounds
MEMQ's (12.11): a walk that reaches the limit is circular or too long, and the
funnel's stop leaves 3.2's state.

### 19.9 PDL rows: %ASSURE-PDL-ROOM, %MAKE-EXPLICIT-STACK-LIST(*), %SPREAD, SHRINK-PDL-SAVE-TOP

**%ASSURE-PDL-ROOM** (`XAPDLR`, uc-cr 1711-1720). Pop n; `n'` := its
pointer (25 bits, unsigned; any data type). If `d + n'` (19.2) is above
248, trap 2604 `STACK-FRAME-TOO-LARGE`, no restart, n popped
(`ARG-POPPED 0 M-1`: the count is in `M-1`). Otherwise nothing changes:
`t` is what the previous instruction left, and the delivery delivers it.
Pops 1.

**%MAKE-EXPLICIT-STACK-LIST** (`XMESL`, uc-cr 1743-1765). The elements
`e1` ... `en` are on the stack, `en` just below the count n.

1. Pop n; `n'` := its pointer. If `n'` is 0, `t` := `NIL`, end.
2. If `n'` is above `sp - ap` the list would reach the frame's function
   word or the frames below: the runtime stops `UNIMPLEMENTED` naming
   the row and `n'` (19.12 MQ4).
3. `f` := `sp - n' + 1`, the address of `e1`. Each of the words `f` to
   `sp - 1` gets CDR code `CDR-NEXT` (3) and the word at `sp` gets
   `CDR-NIL` (2), keeping each typed pointer (raw rewrites of PDL words;
   the CADR edits its PDL buffer, no write test).
4. `t` := `DTP-LIST` with pointer `f`.

Nothing is popped past n: the list stays on the stack, and the frame
returning frees it. Pops 1.

**%MAKE-EXPLICIT-STACK-LIST*** (`XMESL*`, uc-cr 1767-1776): as above,
then the word at `sp` gets `CDR-ERROR` (1) and the word at `sp - 1`
`CDR-NORMAL` (0), so the last element is the cdr of the full cons
before it: `(e1 ... en-1 . en)`. With `n'` 0 the CADR rewrites a word
its index register last pointed at, and with `n'` 1 the word below the
list; the runtime stops `UNIMPLEMENTED` for `n'` below 2 (19.12 MQ4).
Pops 1.

**%SPREAD** (`XSPREAD`, uc-cr 1815-1840). The routine pushes the
elements itself and skips the misc delivery (it discards its return to
the destination store, `MICRO-STACK-DATA-POP`, 1817).

1. Pop the list into `t` (typed pointer); keep it as `M-D` for the error
   message; `M-C` := the instruction's destination.
2. `b` := `d - 248` (signed): minus the pushes the frame still allows.
3. While `t` is not `NIL`: run the CAR step of 12.3 on `t`, keeping `t`
   as `M-A`; push the car's typed pointer with CDR code `CDR-NEXT`; run
   the CDR step of 12.4 on `M-A`, into `t`. Then, if `b` is negative,
   add 1 to it and repeat; otherwise add 1 and trap 2677
   `STACK-FRAME-TOO-LARGE`, no restart, the element just pushed and `t`
   the rest of the list.
4. `t` is `NIL`. If the destination is `D-LAST`, set the CDR code of
   the word at `sp` to `CDR-NIL` (the rest of the word kept) and
   activate the open call, `lm_call_activate(vm)` (section 14;
   `XAOCB`, `QMRCL`, uc-cr 1691-1702). Any other destination: nothing
   more; in particular `D-RETURN` does not return.

Stack effect: pops 1, pushes one word per element. The CAR and CDR
steps' traps and stops are 12.3's and 12.4's; a list that ends in an
atom other than `NIL` takes that atom into the CAR step.

**SHRINK-PDL-SAVE-TOP** (`XSHRINK-PDL-SAVE-TOP`, uc-cr 2830-2833).
Arguments `(VALUE-TO-MOVE N-SLOTS)`. Pop n (`M-B` := its pointer), then
the value into `t` (typed pointer). If `M-B` is above `sp - ap`
the pop would reach the frame's function word: the runtime stops
`UNIMPLEMENTED` naming the row and `M-B` (19.12 MQ4). Otherwise the
steps of POPPDL with count `M-B` (12.12, from `XPOPIP-2`): `sp` := `sp - M-B` within section 1's
bound, and the open call blocks above the new `sp` are flushed with
12.12's checks. Deliver `t`. Stack effect: pops 2 + `M-B`, then the
delivery's.

**POP-M-FROM-UNDER-N** (`XPOP-M-FROM-UNDER-N`, uc-cr 2876-2894).
Arguments `(NUM-POPS NUM-TO-KEEP)`: the compiler emits it to `D-IGNORE`
after pushing `FIX n` and `FIX k`, to drop `n` words from under the `k`
values on top of the stack (`sys/sys/qcp2.lisp` 2103-2106, for `k` of
2 or more).

1. Pop k (`M-1` := its pointer, 25 bits, any data type), then n (`M-2`
   := its pointer).
2. Unless `sp >= ap + n + k` (signed, `sp` after the two pops), the
   copy's destination `b + 1` below would reach the frame's function
   word or the frames below: the runtime stops `UNIMPLEMENTED` naming
   the row, n and k (19.12 MQ4).
3. `b` := `sp - k - n` (`M-B`), at least `ap` by step 2. The open call
   blocks above `b` are flushed as 12.12 flushes those above the new
   `sp` (`XPOPIP-1`: while `b < ipmark`, with 12.12's checks), before
   `sp` changes. 12.12's `ILLEGAL-INSTRUCTION` trap (`ipmark` equal to
   `ap`) cannot be reached here: the flush runs only while `ipmark`
   is above `b`, and so above `ap`.
4. `c` := k, or 1 when k is 0: the CADR's copy loop makes its push in
   the delay slot of the loop's jump, so it copies at least one word,
   and with k 0 that word is the popped n at `sp + 1`. The `c` words at
   `sp - k + 1` to `sp - k + c` are copied, lowest first, to `b + 1` to
   `b + c`: whole words, CDR codes kept, raw PDL accesses with no write
   test, as the CADR moves words within its PDL buffer. `sp` := `b + c`.

`t` is unchanged and the delivery of 6.6 delivers it. Stack effect:
pops 2 + n (1 + n when k is 0).

### 19.10 Traps and continuations

As 16.12. The live values each site hands over:

| Row | Trap site | Resumes with | Live values |
|---|---|---|---|
| RPLACA, SETCAR | 6333 | the CAR store's dispatch (restart entry 6332, resuming at 6333) | `M-S` x, `M-T` v, `M-A` r |
| RPLACD, SETCDR | 6365, 6366 | the CDR store's dispatch (restart entry 6364, resuming at 6365) | `M-S`, `M-T`, `M-A` |
| RPLACD, SETCDR | 6375 | none | `VMA` the location word, `M-S`, `M-T`, `M-A` |
| RPLACD, SETCDR | 6414 | none | `M-S`; `r` and the location word pushed |
| RPLACD, SETCDR | the allocation of 19.3 step 5 | the allocator's restart, then steps 5-7 | `r`, location word, `w`, `v` on the stack (`docs/microcode-notes/allocator-contract.md` section 3's traps) |
| VALUE-, PACKAGE-CELL-LOCATION, %EXTERNAL-VALUE-CELL | 7773 | none | the argument at `sp` |
| BOUNDP, FBOUNDP | 10155 | `XBOUNP1` | the argument at `sp`; `M-1` k (the `TRANSPORT-IVC` read never traps `TRANS-TRAP`) |
| SYMEVAL, FSYMEVAL | 10007 | `XSYME2` | the argument at `sp`; `M-1` k |
| SYMEVAL, FSYMEVAL | `TRANS-TRAP` of the cell read | that read (section 4.1), the delivery | `VMA` the cell's location; `M-1` |
| %FUNCTION-INSIDE-SELF | `TRANS-TRAP` of the header read (18.B5) or of the function read (4.1) | that read, then the rest of 19.4's step | `t` = s |
| %ARGS-INFO | `TRANS-TRAP` of a function-cell read or of a not-microcoded U-entry's read | that read (section 4.1), then `g` := the word and the walk | `M-S` g; `t` as 19.4 says |
| %ARGS-INFO | `TRANS-TRAP` of the FEF word read or of the args-info word read | that read (section 4.1), then `t` := the word and the delivery | `M-S` g; `t` as 19.4 says |
| %ARGS-INFO | the CAR step of a closure | that step (12.2), then `g` := `t` and the walk | `t` the step's input; `M-S` g |
| %ARGS-INFO | `TRANS-TRAP` of the array header read | 18.B5, then the result | `M-S` g |
| INTEGERP | `TRANS-TRAP` of the header read | 18.B5; a proceed stops (19.11) | `t` = `T` |
| VECTORP | `TRANS-TRAP` of the header read | 18.B5, then the rank test | `M-A` x |
| NAMED-STRUCTURE-P | `TRANS-TRAP` of the slot read or of the closure's function read (step 5); 10471 | that read, then step 5 (section 4.1); none for 10471 | `M-A` x |
| ARRAY-LENGTH | 10767 | `GAHDR` | `M-A` |
| ASSQ | the CAR-and-CDR step | that step, then 2-4 | `t`; `M-D` k; `M-B` the alist |
| ASSQ | the CAR step of step 3 | that step, then 4 | `t` = `e` (`M-A`); `M-D`; `M-B`; the cdr pushed at `sp` |
| %P-LDB | 6726, 6731 | none | `VMA` the address, ppss at `sp` |
| %P-DPB | 7112 | none | `VMA` the address, ppss and value on the stack |
| ARRAY-ACTIVE-LENGTH, ARRAY-HAS-LEADER-P, ARRAY-RANK, ARRAY-LEADER-LENGTH | 10767 | `GAHDR`, then the row's step | `M-A` |
| ARRAY-DIMENSION | 11161 | `XARRAY-DIMENSION`: step 1 | n at `sp`, the array below it |
| ARRAY-DIMENSION | 10767 | `GAHDR`, then steps 3-5 | `M-A`; `M-C` c |
| ARRAY-DIMENSION | 11165 | `XARRAY-DIMENSION-1`: steps 3-5 | `M-A`, `M-C`; `GAHDR`'s `M-B`, `M-D`, `M-E`, `M-S` |
| ARRAY-DIMENSION | 12732 | none | `M-A`; `M-2` the product `p` |
| %P-LDB-OFFSET, %P-CONTENTS-AS-LOCATIVE-OFFSET | `TRANS-TRAP` of the header read (step 2) | step 3, the rest | `M-B` the offset; `M-C` the pointer; `VMA` the location read; ppss at `sp` (%P-LDB-OFFSET) |
| %P-LDB-OFFSET | 6726, 6731 | none | `M-C`, `M-B`; `VMA` the address of step 3; ppss at `sp` |
| %STORE-CONDITIONAL | 120 | none | `M-A` new, `M-B` old; the pointer at `sp` |
| %STORE-CONDITIONAL | `TRANS-TRAP` of the read of step 3 | the read, steps 4-5 | `M-A` new, `M-B` old; `VMA` the address read |
| %ASSURE-PDL-ROOM | 2604 | none | `M-1` n' |
| %SPREAD | a CAR or CDR step | that step, then the loop | `t`; `M-A`; `M-B` b; `M-C` the destination; `M-D` the list |
| %SPREAD | 2677 | none | as above |

`STACK-FRAME-TOO-LARGE` names no restart: the error handler reports it
and cannot proceed. A `TRANS-TRAP` in the `TRANSPORT-HEADER` read of STRINGP,
VECTORP, INTEGERP, NAMED-STRUCTURE-P, ARRAY-LENGTH or the header
queries of 19.6 (through `GAHDR`), %FUNCTION-INSIDE-SELF or %ARGS-INFO
runs 18.B5's
protocol, and NAMED-STRUCTURE-P's element-0 decode of an indirect array
is 18.B4's. A `TRANS-TRAP` in a typed read of a value (SYMEVAL's and
FSYMEVAL's cell, %ARGS-INFO's and %FUNCTION-INSIDE-SELF's `TRANSPORT`
reads, ASSQ's steps, NAMED-STRUCTURE-P's slot) runs section
4.1's protocol with the continuation above.

### 19.11 Stops and halts

As 13.9: a stop is not guest-visible, and the state is as at the
instruction's start, `pc` past it.

* **Instances** in the CAR and CDR stores: stop `UNIMPLEMENTED`, as
  12.13 (instance invocation, S3.5).
* **%P-LDB and %P-LDB-OFFSET with `p'` above 32; %P-DPB with `s + p'`
  above 32**: stop (19.12 MQ2, MQ3).
* **%P-CONTENTS-AS-LOCATIVE and its OFFSET form on a word whose pointer
  is in old space**: stop `UNIMPLEMENTED` naming the collector (19.7,
  MQ7).
* **%REGION-NUMBER** on an address outside the paged space: stops as
  `lm_region_number` does (19.13).
* **%MAKE-EXPLICIT-STACK-LIST with `n'` above `sp - ap`; the starred row
  with `n'` below 2; SHRINK-PDL-SAVE-TOP with a count above `sp - ap`;
  POP-M-FROM-UNDER-N with `sp` below `ap + n + k`**: stop (MQ4).
* **A proceed of a `TRANS-TRAP` in INTEGERP's header read**: stop
  `UNIMPLEMENTED` naming the row and the replacement word (MQ9).
* **A write test that would copy a stack closure** in the list store,
  the cons store or %STORE-CONDITIONAL's store: stops as the typed
  write's does (design 4.5).
* **Halts**: NUMBERP's halt types; %ARGS-INFO's halt types (19.4);
  `GAHDR`'s non-header word (16.7), in ARRAY-LENGTH and the header
  queries of 19.6.
* **Raw and typed accesses** stop, fault or halt as the funnel's do
  (section 1); %P-LDB, %P-DPB, %P-POINTER, %P-LDB-OFFSET and the
  locative rows reach any mapped address, unboxed data included.

### 19.12 Unverified points

* **MQ1. RPLACD of a CDR-NEXT cell.** 19.3's forwarding path rests on
  reading `RPLACD-CDR-NEXT`; no fixture runs it. Experiment: a fixture
  doing `RPLACD` on the first cell of a `LIST`-built (CDR-coded) list,
  compared after the instruction (new cons, its area, the header
  forward). Default: as specified.
* **MQ2. %P-LDB with a position above 32.** The built instruction's
  fields overlap (as section 18, 18.A12 FQ2, says for `%LOGLDB`). Experiment: run
  `%P-LDB` with ppss `(33 << 6) | 4` in the reference. Default: the stop.
* **MQ3. %P-DPB with a byte past bit 31.** The CADR's masker with a
  rotation and width whose sum exceeds 32, and a size field above 32
  (the routine keeps only the low five bits of `s - 1`), are not
  derived. Experiment: run `%P-DPB` with `p'` 30 and `s` 4, and with `s`
  40, in the reference. Default: the stop.
* **MQ4. Explicit stack lists the compiler does not build.** The
  microcode does not check `n` against the frame; the bounds of 19.9 are
  the runtime's. SHRINK-PDL-SAVE-TOP's count is bounded the same way;
  the CADR lowers its 10-bit PDL pointer and compares modulo the buffer
  (uc-cr 2819-2822). POP-M-FROM-UNDER-N's counts are bounded the same
  way; its k of 0, which the compiler does not emit, is specified from
  the routine (19.9 step 4). Experiment: the lockstep reports the counts these rows
  meet over a boot (the boot runs them 35,558 times, POP-M-FROM-UNDER-N
  185 times). Default: the stops.
* **MQ5. NAMED-STRUCTURE-P on a long, displaced or multi-dimensional
  array without a leader.** Step 4 follows `ARRAY-DECODE-1-FORCE-A-Q`
  and `ARRAY-DECODE-1-UNUSUAL`; named structures in the world have
  leaders or are short. Experiment: a fixture over a two-dimensional
  named-structure array. Default: as specified.
* **MQ6. Traps not exercised.** No fixture has a trap in these rows;
  they rest on the microcode, as 13.11 AU6 says for section 13.
* **MQ7. The old-space test of a word that is not a pointer.**
  `TRANS-OLD0` makes the map entry of the page `pointer(w)` names valid
  (`D-GET-MAP-BITS`) and tests its old-space bit whatever `w`'s data
  type, so a fixnum is tested as an address. What the CADR does for an
  address no region holds is not derived. With the collector off no
  page is old space (allocator contract 10, E8), so the answer matters
  only after `GC-ON`, which itself stops. Experiment: in the reference,
  %P-CONTENTS-AS-LOCATIVE of a cell holding `FIX` of a free-space
  address. Default: such an address is not old space.
* **MQ8. The header queries, the pointer subprimitives and
  %STORE-CONDITIONAL.** No committed fixture runs any of the rows 19.6
  and 19.7 add after %P-DPB and ARRAY-LENGTH (the boot runs them 5 to
  232 times each, `profiles/100/catalog/frequency.txt`); their worked
  examples (19.14) are derived. The points that rest on reading the
  microcode alone: ARRAY-LEADER-LENGTH returning the whole typed
  pointer, ARRAY-DIMENSION returning the stored word whole, and
  ARRAY-ACTIVE-LENGTH reading `L - 2` for a leader of length 0.
  Experiment: the purpose-made run of `tests/fixtures/100/s011/uncovered.txt`
  extended with these rows, compared at each instruction. Default: as
  specified.
* **MQ9. INTEGERP resumed after a header-read trap.** The CADR's resumed
  routine compares the header type with `M-4`, which the trap does not
  save (3.1), so what it returns depends on what the error handler's
  stack group left in `M-4`. Experiment: in the reference, point a
  `DTP-EXTENDED-NUMBER` at a `DTP-NULL` word, run INTEGERP on it,
  proceed the trap with a bignum header and read the result. Default:
  the trap is taken and a proceed stops; an extended number whose
  header traps is a damaged object.
* **MQ10. No fixture runs the symbol, predicate, function and
  POP-M-FROM-UNDER-N rows of 19.4, 19.5 and 19.9 named in the opening
  paragraph.** BOUNDP, SYMEVAL, FSYMEVAL, %EXTERNAL-VALUE-CELL,
  %FUNCTION-INSIDE-SELF, %ARGS-INFO, ARRAYP, INTEGERP, CHARACTERP,
  VECTORP and POP-M-FROM-UNDER-N rest on the routines cited in 19.1;
  their examples in 19.14 are derived. Experiment: a reference fixture
  for each. Default: as specified.

### 19.13 Dependencies and the rows left to other packages

The rows use, from the other contracts:

* `lm_alloc(vm, LIST, spec, 2, false, no roots, &a)` and
  `lm_alloc_write_test(vm, va, w)` (`docs/microcode-notes/allocator-contract.md`
  sections 3, 7, 12): the cons of 19.3 step 5.
* `lm_area_number(vm, va, &area)` (allocator contract 12, which owns the
  address-space map and region tables it reads): `%AREA-NUMBER` (`XARN`, uc-pf 1234-1244), `FIX` of the area
  holding `va`, or `NIL` when no region holds it. It does not trap.
* `lm_pager_representation(vm, va, &rep)` (pager contract 18, which owns the
  page hash table): the
  representation type in the meta bits of the page holding `va` (PHT2
  bits 16-17), which the CADR reads from its map after making the map
  entry valid (`D-GET-MAP-BITS`). The page holding `L` was just read in
  step 1, so it is mapped; a page with no entry stops with the pager's
  report.
* `lm_region_number(vm, va, &region)` (allocator contract 12):
  %REGION-NUMBER, the region holding `va` or `LM_REGION_NONE` (`NIL`).
  It does not trap; an address outside the paged space stops.
* `lm_mem_old_space(vm, va)` (the access funnel, `include/lm/mem.h`):
  whether the page holding `va` is old space, by the same test a typed
  read makes before it returns `LM_MEM_NEEDS_TRANSPORT` (the page's
  `LM_XLATE_OLDSPACE` flag, or the pager's `map_bits` for a page the
  fill cannot fill); it reads no guest word and never traps. An address
  no region holds is not old space (MQ7). %P-CONTENTS-AS-LOCATIVE's
  old-space step (19.7).
* `lm_call_activate(vm)` (section 14): %SPREAD to `D-LAST`.

The rows among the 30 the boot executes most that no other section
gives and this section does not specify, and their packages:

| Row | Boot executions | Package |
|---|---|---|
| `MISC 284 INTERNAL-APPLY` | 3,645,318 | calls: spreads a list into a call and activates it (`docs/microcode-notes/callee-contract.md` 12.4) |
| `MISC 365 %UNIBUS-READ`, `MISC 416 %XBUS-WRITE`, `MISC 415 %XBUS-READ` | 2,427,294; 402,308; 291 | section 21 (21.4), over the device windows of `docs/device-contract.md` |
| `MISC 238 \`, `MISC 232 LSH`, `MISC 446 ASH` | 402,773; 346; 417 | section 18, part A (second fixnum group) |
| `MISC 333 AS-1`, `MISC 480 SET-AR-1` | 1,347; 3,993 | section 18, part B (array stores) |
| `MISC 385 AP-1` | 10,044 | section 20 (20.6) |
| `MISC 304 INTERNAL-FLOOR-1` | 5,710 | numbers (S3.11) |
| `MISC 449 %DRAW-RECTANGLE`, `MISC 448 %DRAW-CHAR` | 1,385; 637 | section 21 (21.7, 21.8) |
| `MISC 511 TYPEP-STRUCTURE-OR-FLAVOR` | 1,624 | section 20 (20.7) |

The other rows of the 30 are 19.1's.

### 19.14 Worked examples

**RPLACD of a full cons.** Stack: x = `DTP-LIST` pointer `0x1000`, then
v = `FIX 7`. The word at `0x1000` has CDR code `CDR-NORMAL`. Pop v and
x; `r` := x. `TRANSPORT-CDR` read at `0x1000`: `L` = `0x1000`. CDR code
0: the list store at `0x1001`, whose word `w'` keeps its CDR code
(`CDR-ERROR`) and gets `FIX 7`. `t` := x. Pops 2.

**SETCDR of a locative.** x = `DTP-LOCATIVE` pointer `0x2005` whose word
has CDR code `CDR-NEXT`, v = symbol `S`. The CDR store dispatches the
locative to the list store at `0x2005`: the word becomes `S`'s typed
pointer with CDR code `CDR-NEXT`. `t` := `S`.

**%P-LDB.** ppss = `FIX 0o3010` (`p'` = 0o30 = 24, `s` = 8), pointer =
`FIX 0x3000`, whose word is `0xC5001234`. `u` = `0xC5001234`;
`rotr32(u, 24) AND 0xFF` = `0xC5`. `t` := `FIX 0xC5` (bits 24-31: the CDR code, the data type and pointer bit 24).

The examples below are derived from the steps (MQ8): no committed
fixture runs their rows.

**%P-LDB-OFFSET.** ppss = `FIX 0o0610` (`p'` = 6, `s` = 8), pointer =
`DTP-ARRAY-POINTER 0x4000` whose word is an array header (no forward),
offset = `FIX 2`. Pop the offset and the pointer; `L` = `0x4000`; raw
read at `0x4002`: `u` = `0x0A001F40`. `rotr32(u, 6) AND 0xFF` = `0x7D`.
`t` := `FIX 0x7D`. Pops 3.

**%P-CONTENTS-AS-LOCATIVE.** pointer = `DTP-LOCATIVE 0x7801`, whose
word is `0x12008000` (`DTP-EXTERNAL-VALUE-CELL-POINTER` to `0x8000`,
a page that is not old space). The forward is not followed: `t` :=
`0x1A008000`, `DTP-LOCATIVE 0x8000`.

**%STORE-CONDITIONAL.** pointer = `DTP-LOCATIVE 0x5000`, old = `FIX 0`,
new = `FIX 1`; the word at `0x5000` is `0xCA000000` (`CDR-NEXT`, `FIX
0`). Its typed pointer `0x0A000000` equals old: the word becomes
`0xCA000001` (CDR code kept) and `t` := `T`. The same instruction again
finds `FIX 1`, which differs from old: `t` := `NIL`, nothing written.

**ARRAY-ACTIVE-LENGTH.** array = `DTP-ARRAY-POINTER 0x6002`, header
`0x243A100A` (`ART-Q`, leader bit, rank 1, short length 10 decimal); the leader
length word at `0x6001` is `FIX 1` and element 0 at `0x6000` is `FIX
4`. `t` := `FIX 4`. With `NIL` at `0x6000`, `t` := `FIX 10` (decimal).

**ARRAY-DIMENSION.** A 3 by 5 `ART-Q` array in row-major order
(`A-ARRAY-INDEX-ORDER` is `T`): header `0x2438200F` at `L` = `0x7000`
(rank 2, short length 15; numbers in this example are decimal), `E` = `0x7002`, the stored dimension word
`FIX 5` at `0x7001`. n = 1: `t` := the word at `E - 1`, `FIX 5`. n = 0:
`len` = 15, `p` = 5, `t` := `FIX 3`. n = 2: trap 11165.

**%MAKE-EXPLICIT-STACK-LIST.** `ap` = 500, `sp` = 506, the words at
504-506 hold `a`, `b`, and `FIX 2`. Pop n: `sp` = 505, `n'` = 2 <= 5.
`f` = 504: word 504 gets `CDR-NEXT`, word 505 `CDR-NIL`. `t` :=
`DTP-LIST` 504, the list `(a b)`.

**%ASSURE-PDL-ROOM.** `ap` = 500, `sp` = 521 with `FIX 300` at 521. Pop:
`sp` = 520, `d` = 19, `d + 300` = 319 > 248: trap 2604.

The examples below are derived from the routines (MQ10); octal values.

**BOUNDP, SYMEVAL and %EXTERNAL-VALUE-CELL of a special.** Symbol `S`
= `DTP-SYMBOL` pointer 20000. Word 20001 (its value cell) is
`DTP-EXTERNAL-VALUE-CELL-POINTER` pointer 30000; word 30000 is
`DTP-NULL` pointer 20000 (unbound). BOUNDP: pop `S`; the
`TRANSPORT-IVC` read at 20001 follows the pointer to 30000 and returns
the `DTP-NULL` word; `t` := `NIL`. %EXTERNAL-VALUE-CELL: the same read;
`t` := `DTP-LOCATIVE` pointer 30000. SYMEVAL: the `TRANSPORT` read
follows to 30000 and traps `TRANS-TRAP`: `FIX 20000` and `FIX 1` are
pushed, `t` is what the previous instruction left, `VMA` is 30000 and
`M-1` is 1. If the error handler proceeds with `FIX 5` pushed, the
restart pops it and the two words, and `t` := `FIX 5`. With word 30000
holding `FIX 7` instead, BOUNDP gives `T` and SYMEVAL `FIX 7`.

**%ARGS-INFO of a symbol naming a compiled function.** `g` = symbol
`F`, pointer 21000; word 21002 holds `DTP-FEF-POINTER` 40000; word
40003 holds `FIX 202` (two required arguments). Pop `F`; the function
cell read gives the FEF; the read at 40003 gives `t` := `FIX 202`. A
rank-2 array gives the same `FIX 202`; a list (an interpreted
function) gives `FIX 1000077`.

**INTEGERP.** x = `DTP-EXTENDED-NUMBER` pointer 50000, the word at 50000
a `DTP-HEADER` whose bits 19-23 are 6: `T`. With
`%HEADER-TYPE-FLONUM` there: `NIL`. x = `FIX 3`: `T` with no read.

**POP-M-FROM-UNDER-N.** `ap` = 500, `ipmark` = 500 (no open block),
`sp` = 511; words 503-505 are to be dropped, 506 and 507 hold values
`a` and `b`, 510 holds `FIX 3` and 511 `FIX 2`. Pop k = 2 and n = 3:
`sp` = 507 >= `ap + n + k` = 505. `b` = 502, not below `ipmark`, so no
block is flushed. Words 506 and 507 are copied to 503 and 504; `sp` :=
504. `t` is unchanged.

### 19.15 Catalog rows

`profiles/100/catalog/contracts.json` gives the 44 rows of 19.1 with
this section as their contract; a row whose handler the runtime does
not have has status `specified`.

## 20. Misc primitives (S3.10, fourth group)

This section gives the property-list rows (`INTERNAL-GET-2` and the rows
that share its walk), `NTH` and the rows that share its loop, `AP-1`
(a locative to an array element) and `TYPEP-STRUCTURE-OR-FLAVOR`, which
runs the `GET` and `NTH` walks from microcode. Conventions are section
19's (19 opening paragraphs): misc numbers are the catalog's (decimal)
with the octal `DEFMIC` number after them, error-table entries are named
by their I-memory address in octal, citations without a file are
`uc-fctns` (`sys/ucadr/uc-fctns.lisp`), and data-type codes are
`word.dl` `word_data_types` (decimal).

### 20.1 Rows

| Row | Routine | Arguments (last at `sp`) | Result |
|---|---|---|---|
| `MISC 208` (320) `INTERNAL-GET-2` | `XGET`, `XGET1` (1739-1760) | object, indicator | the property's value or `NIL` |
| `MISC 530` (1022) `INTERNAL-GET-3` | `XINTERNAL-GET-3` (1733-1737), then `XGET3` | object, indicator, default | the value or the default |
| `MISC 470` (726) `GET-LOCATION-OR-NIL` | `XGETI` (1790-1808) | object, indicator | locative to the value's cell, or `NIL` |
| `MISC 209` (321) `GETL` | `XGETL` (1815-1841) | object, indicator list | the plist tail at the first match, or `NIL` |
| `MISC 272` (420) `NTHCDR` | `XNTHCDR` (589-607) | n, list | the n-th cdr |
| `MISC 271` (417) `NTH` | `XNTH` (586-588), then `XNTHCDR`, `QCAR` | n, list | the n-th element |
| `MISC 520` (1010) `NTHCDR-SAFE` | `XNTHCDR-SAFE` (673-690), `CDR-SAFE` (653-655) | n, object | the n-th cdr, a non-list as `NIL` |
| `MISC 521` (1011) `NTH-SAFE` | `XNTH-SAFE` (670-672), then `XNTHCDR-SAFE`, `CAR-SAFE` (636-638) | n, object | the n-th element, a non-list as `NIL` |
| `MISC 385` (601) `AP-1` | `XAP-1`, `XAP-1-X`, `XAP-1-A` (uc-array 112-127) | array, index | locative to the element |
| `MISC 511` (777) `TYPEP-STRUCTURE-OR-FLAVOR` | `XTYPEP-STRUCTURE-OR-FLAVOR` (2356-2406) | object, type | `T` or `NIL` |

The argument lists are `defmic` 76-77, 144-145, 268, 358, 413, 423-424
and 433. Every row is a MISC row (`MISC` or `MISC1` by its number,
section 6.6); the result goes to `t` with CDR code 0 and is delivered by
6.6. None writes guest memory except the stack.

### 20.2 Shared definitions

Delivery, pops, typed reads, addresses and continuations are 16.2's;
the CAR step, the CDR step and the CAR-and-CDR step are 12.3, 12.4 and
12.5, with their error modes, traps, restarts and stops. "`a` is `b`" is
12.2's same object. Three more:

**Walks and the work budget.** Every walk below reads its list
through the funnel, so the work budget of 3.2 bounds the rows' walks,
nested walks
included (TYPEP's `GET`, `NTH` and MEMQ walks add to the one count of
its instruction): the funnel's `LM_MEM_WORK_LIMIT` stops the row
`UNIMPLEMENTED` with 3.2's report and state. For one walk this is MEMQ's bound: a walk
that reaches the limit is circular or too long (12.11). GETL's
product of two walks, TYPEP's repeated walks and an NTHCDR or NTH of a large count around a
circular list (20.5) can also reach it where the CADR would finish;
that is the documented limit of 3.2 (no world is known to hold a plist
and an indicator list whose product approaches it). The safe rows walk
to the end of the list (20.5) and reach it on a circular one. The
CADR can take a sequence break inside `QCDR-SB` and the CAR-and-CDR
read; the runtime takes them only at instruction boundaries (12.15 U8).

**The property list of an object** (`PLGET`, 1849-1882). Input the
object `o`; the result is one of: a property list `p`, or **invoke**,
meaning the CADR would send `o` a message. On `o`'s data type:

* `DTP-SYMBOL` (3), `NIL` included: `TRANSPORT` read at `pointer(o) +
  3` (the property cell; 16.2's address rule), `p` := the typed pointer
  of the word returned (`PLGET2`, 1878-1882). The cdr-of-symbol mode is
  not consulted.
* `DTP-LIST` (14), `DTP-LOCATIVE` (13): a disembodied property list. `p`
  := the CDR step (12.4) on `o`: for a list its cdr, for a locative the
  contents of the cell.
* `DTP-INSTANCE` (23): invoke (`PLGET1`).
* `DTP-ARRAY-POINTER` (17): push `M-A`, `M-E`, `M-D`, `M-B` in that
  order (raw pushes of the whole registers), then `o`; run
  NAMED-STRUCTURE-P (19.5), which pops `o`; pop the four words back
  (1864-1874). If it gives `NIL`, `p` := `NIL`; otherwise invoke. For
  INTERNAL-GET-2 and -3 the four registers hold the row's values (20.3
  steps 1 and 2), so the five words pushed are, from the lowest: `k`
  (`M-A`), `e` (`M-E`: the default's typed pointer, or `NIL` for
  INTERNAL-GET-2), `k` (`M-D`), `o` (`M-B`), `o`, each a typed pointer
  with CDR code 0. A trap inside the check (19.10) hands the error
  handler the first four as they lie on the PDL, and the pops restore
  them unchanged after a proceed.
  GETL never sets `M-D` or `M-E`, and GET-LOCATION-OR-NIL never sets
  `M-E`, so in those rows the CADR pushes whatever earlier instructions
  left there: a trap inside the check (19.10) would hand the error
  handler stack words no state defines. The runtime stops
  `UNIMPLEMENTED` at such a trap in GETL and GET-LOCATION-OR-NIL, as
  18.B4 does for its unset `M-D`; without a trap the words are above
  `sp` afterwards and are not state.
* Any other data type: `p` := `NIL` (`XFALSE`, as Maclisp does).

The CADR marks invoke by returning the object with both CDR-code bits
set, and each row tests bit 30 of the result (`JUMP-IF-BIT-SET
(BYTE-FIELD 1 36)`); a property list is a typed pointer, CDR code 0, so
the test is exactly the invoke case.

**Invoke stops.** Where the CADR invokes, it calls `o` with the
row's operation keyword from the instance-invoke vector
(`INSTANCE-INVOKE-1`, 1884-1900; `:GET`, `:GET-LOCATION-OR-NIL` and
`:GETL` by the `INSTANCE-INVOKE-...` index the row names) and the
registers the row's routine pushes, through `MMCALL` (INTERNAL-GET-2
and -3 send `k` and `e`, so INTERNAL-GET-2 sends a `NIL` default it was
not given; GET-LOCATION-OR-NIL sends `k`; GETL sends `M-D`, which it
never sets, not its indicator list, 1843-1847): an instance runs its flavor's
method, a named structure its `NAMED-STRUCTURE-INVOKE` handler. The
runtime stops `UNIMPLEMENTED` naming the row, `o`'s data type and the
operation, as 12.13 does for CAR of an instance (instance invocation and
calls of named structures, S3.5).

### 20.3 INTERNAL-GET-2, INTERNAL-GET-3 and GET-LOCATION-OR-NIL

**INTERNAL-GET-2 and INTERNAL-GET-3** (`XGET`, `XGET3`). The compiler
emits INTERNAL-GET-2 for `GET` with two arguments and INTERNAL-GET-3 for
three (the error table names the row `GET`, `DEFAULT-ARG-LOCATIONS GET
M-B M-D`).

1. INTERNAL-GET-3 pops the default into `e` (`M-E`); INTERNAL-GET-2 sets
   `e` := `NIL`.
2. Pop the indicator into `k` (`M-D`), then the object into `o` (`M-B`),
   both as typed pointers, and copy `k` into `M-A` as well (`XGET3`,
   uc-fctns 1743-1748: the copy is for the instance invoke; GET-LOCATION-OR-NIL
   makes the same copy, 1792-1796). `M-B` := `o` runs in the delay slot of
   the call to `PLGET`, so it is set before 20.2's pushes.
3. The property list of `o` (20.2). Invoke: the invoke stop. Otherwise
   `t` := `p`.
4. If `t` is `NIL`, the result is `e` (`XGET-NOT-FOUND`).
5. The CAR-and-CDR step (12.5) on `t`: the car `i` (`M-A`) and the cdr
   into `t`.
6. If `i` is `k`: the CAR step (12.3) on `t`; its result is the result
   (`JUMP-EQUAL M-A A-D QCAR`). A plist of odd length whose last
   indicator matches gives the CAR of `NIL`: `NIL` under car-of-symbol
   mode 1 or 2, the argument-type trap under 0 or 3 (12.3).
7. Otherwise the CDR step (12.4) on `t`, into `t`, and go to 4.

Deliver the result. Pops 2 (INTERNAL-GET-2) or 3 (INTERNAL-GET-3); the
named-structure check's pushes are popped again. A plist link that is
not a list takes the CAR-and-CDR step's non-list path (12.5), whose CAR
step runs first: a plist ending in a symbol other than `NIL` at step 5
traps or not by the car-of-symbol mode (in the default mode 1 it traps),
and one ending there at step 7 by the cdr-of-symbol mode.

**GET-LOCATION-OR-NIL** (`XGETI`). Steps 2 to 5 and 7 as above; the
not-found result is the `NIL` in `t` (`M-E` is not set). At a match (step 6)
the result is the `DTP-LOCATIVE` (13) word with pointer `pointer(t)`,
the cell holding the value; nothing is read. When the matching
indicator is the last element of an odd-length plist, `t` is `NIL` and
the result is a locative with `NIL`'s pointer: the CADR builds it the
same way (`XGETI2`, 1806-1808). Pops 2.

### 20.4 GETL

`XGETL`. Arguments `(OBJECT INDICATOR-LIST)`; the error table names
them in `M-B` and `M-S`.

1. Pop the indicator list into `M-A`, then the object into `o` (`M-B`),
   both typed pointers.
2. The property list of `o` (20.2). Invoke: the invoke stop. Otherwise
   `t` := `p`; `s` (`M-S`) := the indicator list.
3. If `t` is `NIL`, the result is `NIL`.
4. Push `t` (raw push, CDR code 0): the current plist link `l`. The CAR
   step on `t`: the indicator `i` (`M-A`).
5. `t` := `s`. Repeat:
   1. If `t` is `NIL`, go to 6.
   2. Push `t` (raw, CDR code 0). The CAR step on `t`.
   3. If that car is `i`: pop the pushed indicator-list link and
      discard it, pop `l` into `t`; the result is `t`, the plist from
      the matching indicator (`POP1TJ`, 1902-1904).
   4. Otherwise pop the pushed link into `t` and run the CDR step on it
      (`QCDR-SB`), into `t`; repeat.
6. Pop `l` into `t` (as a typed pointer); the CDR step on `t`, then the
   CDR step again (past the value), into `t`; go to 3.

Deliver the result. Pops 2; the words pushed are popped again. The
indicator list is walked once per plist entry, so the work budget of
3.2 bounds the product (20.2).

### 20.5 NTHCDR, NTH, NTHCDR-SAFE and NTH-SAFE

**NTHCDR** (`XNTHCDR`, `XNTHCDR-0`, `XNTHCDR-1`):

1. Pop the list into `t` (typed pointer). The count n, at `sp`, must
   pass `TRAP-UNLESS-FIXNUM` (13.3: `DTP-FIX` and `DTP-CHARACTER`
   pass), else trap 6257 `ARGTYP POSITIVE-FIXNUM PP 0 XNTHCDR0`; and
   bit 24 of its pointer (`BOXED-SIGN-BIT`) must be clear, else trap
   6261, the same entry. At either trap n is at `sp` and the list in
   `t`; the restart `XNTHCDR0` (6257, the check itself; 6256 pops the
   list) runs this step's check again on the replacement at `sp`. `M-B` := n's typed pointer.
2. Pop n; `c` (`M-1`) := its pointer, 0 to 2^24 - 1.
3. `M-A` := `t` (the list as popped; the error table reports it with
   `M-B`). If `c` is 0 the result is `t`, whatever its type.
4. Repeat: if `t` is `NIL`, the result is `NIL`. Otherwise the CDR step
   (12.4; `QCDR-SB`) on `t`, into `t`. If `c` is above 1, `c` := `c -
   1` and repeat; otherwise the result is `t`.

So the result is the `c`-th cdr, or `NIL` as soon as the walk reaches
`NIL`. A trap in the CDR step is annotated `CALLS-SUB NTHCDR` with
`ARG-POPPED 0 M-B M-A` (6266).

**NTH** (`XNTH`): NTHCDR's steps, then the CAR step (12.3) on the result
(the CADR pushes `QCAR` as the return of the NTHCDR walk, so a restart
of step 1 still ends in the CAR step).

**NTHCDR-SAFE** (`XNTHCDR-SAFE`): steps 1 to 3 as NTHCDR with the traps
6315 and 6317 (`ARGTYP POSITIVE-FIXNUM PP 0 XNTHCDR-SAFE-0`, restart
`XNTHCDR-SAFE-0`, 6315) and the annotation `CALLS-SUB NTHCDR-SAFE` at
6324. Step 4 uses the **safe CDR** (`CDR-SAFE`, 653-655): `M-1` := the
data type of `t`; if it is not `DTP-LIST` (14), `t` := `NIL`; otherwise
the CDR step on `t`. A locative or a symbol is a non-list here. The safe
CDR keeps its type test in `M-1`, the register that holds the count, so
after the first safe CDR the loop compares the data type of the link
just walked with 1, not the count: for a list (14) it repeats, and a
non-list's safe CDR is `NIL`, which ends the walk at the next test. For
every n of 1 or more the walk therefore runs to the end of the list and
the result is `NIL` (or the work budget of 3.2 stops it, on a circular
list);
only n = 0 returns the object. The documented meaning of the row is the
n-th cdr; the contract follows the microcode (20.10 PQ6).

**NTH-SAFE** (`XNTH-SAFE`): NTHCDR-SAFE's steps, then the **safe CAR**
(`CAR-SAFE`, 636-638) on the result: `NIL` if it is not `DTP-LIST`,
otherwise the CAR step. With the walk above, the result is the safe CAR
of the object for n = 0 and `NIL` for every other n.

The safe rows still take the list part of the steps: a `CDR-ERROR` code
traps `BAD-CDR-CODE` (12.4), a `TRANSPORT` read can take the transport
trap, and an instance is a non-list, so they never invoke. Every row
pops 2.

### 20.6 AP-1

`XAP-1` (uc-array 112-127). The index is at `sp`, the array below it.

1. The index must pass `TRAP-UNLESS-FIXNUM`, else trap 10326 `ARGTYP
   FIXNUM PP 1 XAP-1`, nothing popped; restart `XAP-1` (10326).
2. Pop the index (`q` := its pointer), pop the array, the
   one-dimensional decode (16.7) on the array and `q`, with an indirect
   array's walk (18.B4); its subscript trap is 10330 (16.9's trap,
   restart `XAREF-RECHECK-INDEX`, 10311).
3. On the type of the array the instruction named (bits 19-23 of its
   header, `M-B`), by `SKIP-IF-NUMERIC-ARRAY` (uc-parameters 1650-1675):
   * `ART-Q` (7), `ART-Q-LIST` (8), `ART-STACK-GROUP-HEAD` (10),
     `ART-SPECIAL-PDL` (11), `ART-REG-PDL` (13): `t` := the
     `DTP-LOCATIVE` word with pointer `E + q` (16.2's address rule;
     `XAP-1-A`).
   * The numeric types 1-6, 9, 12 and 14-19 (the bit, byte, string,
     half-fix, float and complex types; `ART-COMPLEX` is numeric here
     though its words are boxed): trap 10333 `NUMBER-ARRAY-NOT-ALLOWED
     M-A`, no restart, both arguments popped.
   * Type 0 and 20-31: the dispatch calls `TRAP` from an instruction
     with no error-table entry; the runtime stops `UNIMPLEMENTED` naming
     the row and the type (20.10 PQ4).

Nothing is read at the element: the locative is an address, as
VALUE-CELL-LOCATION's is (19.4). For an indirect array `E` and `q` are
those the walk leaves (18.B4), so the locative can point into the
target array or past it. Deliver by 6.6. Pops 2.

### 20.7 TYPEP-STRUCTURE-OR-FLAVOR

`XTYPEP-STRUCTURE-OR-FLAVOR` (2356-2406). Arguments `(OBJECT TYPE)`.
Pop the type into `y` (`M-I`), then the object into `x` (`M-A`), both
typed pointers. On `x`'s data type: `DTP-ARRAY-POINTER`, the structure
path; `DTP-INSTANCE`, the flavor path; any other, `t` := `NIL`.

**The structure path** (`XTYPEP-STRUCTURE`, `XTYPEP-STRUCTURE-1`,
`XTYPEP-STRUCTURE-2`):

1. `n` := NAMED-STRUCTURE-P's result (19.5) on `x`, entered after its
   type check (`XNAMED-STRUCTURE-P-0`): a symbol, or `NIL`.
2. If `n` is `y`, `t` := `T`; end. (With `y` = `NIL` an array that is
   not a named structure gives `T`.)
3. Push `x`, then `y` (raw pushes of the typed pointers, CDR code 0).
4. The `GET` of 20.3 with object `n`, indicator `ds` and default `NIL`,
   where `ds` is support-vector entry 2, `SVC-DEFSTRUCT-DESCRIPTION`
   (uc-parameters 183; 17.2's support vector): a `TRANSPORT` read at
   `A-V-SUPPORT-ENTRY-VECTOR` + 2. The System 100 band holds the symbol
   `DEFSTRUCT-DESCRIPTION` there (read from the S0.7 v2 Listener image;
   the runtime reads the entry each time). The CADR passes `n` and `ds`
   on the stack and `GET` pops them; `GET` of a symbol or `NIL` reads
   its property cell, and a later `n` (step 6) can be any object, so the
   property list of 20.2 runs in full, invoke stop included. `d` := the
   result.
5. If `d` is `NIL`, `t` := `NIL`. Otherwise the steps of `NTH` (20.5)
   with count `FIX 13` and list `d`, then the CAR step on the result:
   `t` := `(CAR (NTH 13 d))`.
6. Pop `y`, then `x`. If `t` is `NIL`, the result is `NIL`. Otherwise
   `n` := `t` and go to 2.

The loop is bounded by the work budget of 3.2: an include chain that
cycles stops there. The microcode does not check
`DEFSTRUCT-DESCRIPTION-NAMED-P`, which its comment lists (2367-2371).

**Element 13 is not the include slot in System 100.** The microcode's
comment calls element 13 `DEFSTRUCT-DESCRIPTION-INCLUDE`, but System
100's description is a list whose element 10 is the name, 11 the include
slot, 12 the initial offset and 13 an unused `DUMMY` slot
(`sys/sys2/struct.lisp` 302-330; the comment there says the microcode
knows the include index). The S0.7 v2 Listener image agrees: the
descriptions of `DEFSTRUCT-DESCRIPTION`, `PACKAGE` and `READTABLE` hold
their own name at 10, `NIL` at 11, `FIX 0` at 12 and `NIL` at 13. The
contract follows the microcode: element 13, so on a world whose element
13 is `NIL` the structure path answers `T` only for the object's own
type (20.10 PQ2).

**The flavor path** (`XTYPEP-FLAVOR`, 2394-2406):

1. `TRANSPORT-HEADER` read at `pointer(x)`: the instance header `h`.
   `b` := `pointer(h)`, the instance descriptor (the CADR gives it
   `DTP-ARRAY-POINTER`; only the pointer is used). The data type of `h`
   is not checked.
2. `TRANSPORT` read at `b + 14` (`%INSTANCE-DESCRIPTOR-DEPENDS-ON-ALL`,
   position 14 of `INSTANCE-DESCRIPTOR-OFFSETS`, counting from 0,
   `sys/cold/qcom.lisp` 1354-1386, the list of the names of all the
   flavor's components, kept for this row): the word `w`.
3. If `w` is not `DTP-LIST`, `t` := `NIL`. Otherwise MEMQ (12.11) of
   `y` in `w`: `t` := `T` if it finds `y`, else `NIL`.

Deliver `t`. Pops 2 in every case; the words pushed are popped again.

### 20.8 Traps and continuations

As 16.12 and 12.2: each trap site hands the trap package the row, the
next step and the live values. The CADR keeps the remaining walk in its
micro-stack, which the stack group saves; the runtime's continuation
names the step instead.

| Row | Trap site | Resumes with | Live values |
|---|---|---|---|
| GET rows, GETL | a step of the property list (20.2) | that step, then the row's walk | `M-A`, `M-B`, `M-D`, `M-E` (GET rows); `M-A`, `M-B` (GETL); in the named-structure check of INTERNAL-GET-2 and -3, the four saved words on the stack and `M-A` = `o` (GETL and GET-LOCATION-OR-NIL stop there, 20.2) |
| INTERNAL-GET-2, -3, GET-LOCATION-OR-NIL | the CAR-and-CDR step of 20.3 step 5 | that step, then step 6 | `t`; `M-B` o; `M-D` k; `M-E` e (INTERNAL-GET-2 and -3 only) |
| INTERNAL-GET-2, -3 | the CAR step of step 6 | that step, the delivery | as above, `M-A` i |
| INTERNAL-GET-2, -3, GET-LOCATION-OR-NIL | the CDR step of step 7 | that step, then step 4 | as above |
| GETL | the CAR step of step 4 or 5.2 | that step, then the rest of the walk | `t`; `M-B` o; `M-S` s; `M-A` i (step 5.2); `l` and, in 5.2, the indicator-list link pushed |
| GETL | a CDR step of 5.4 or 6 | that step, then the walk | as above, without the popped words |
| NTHCDR, NTH | 6257, 6261 | `XNTHCDR0` (6257), then the walk (and the CAR step for NTH) | `t` the list; n at `sp`; for NTH the pending CAR step |
| NTHCDR, NTH | the CDR step of step 4 | that step, the rest of the walk (and the CAR step) | `t`; `M-1` c; `M-A` the list; `M-B` n; the pending CAR step (NTH) |
| NTH | the final CAR step | that step, the delivery | `t`; `M-A`; `M-B` |
| NTHCDR-SAFE, NTH-SAFE | 6315, 6317; the safe CDR's and safe CAR's list steps | as for NTHCDR and NTH, restart `XNTHCDR-SAFE-0` (6315) | as for NTHCDR and NTH, except that `M-1` holds the count only until the first safe CDR runs, and the data type of the link it walked from then on (20.5); the continuation saves `M-1` as it is |
| AP-1 | 10326 | `XAP-1` | none beyond the stack |
| AP-1 | the decode's traps, `SUBSCRIPT-OOB` 10330, a `TRANS-TRAP` of a header or descriptor read (18.B5) | as 16.12 for AR-1 (restart `XAREF-RECHECK-INDEX` for 10330), then step 3 | as 16.12 |
| AP-1 | 10333 | none (no restart) | `M-A`, `M-B` |
| TYPEP | a trap in NAMED-STRUCTURE-P (19.10) | as 19.10, then step 2 | `M-A` x, `M-I` y |
| TYPEP | a trap in the `GET` or `NTH` walk, or the CAR step of 20.7 step 5 | as for those rows, then the rest of 20.7 | as for those rows, and `x`, `y` pushed on the stack below the walk's own words |
| TYPEP | a `TRANS-TRAP` of the support-vector read or of the flavor path's descriptor read; of the flavor path's `TRANSPORT-HEADER` read | that read (section 4.1; 18.B5's protocol for the header read), then the rest | `M-A`, `M-I`; on the structure path `x`, `y` pushed |
| TYPEP | a trap in the flavor path's MEMQ | as 12.2's MEMQ row, then step 3 | as 12.2, and `M-I` y |

The argument-type, `BAD-CDR-CODE` and `TRANS-TRAP` traps of the steps
are 12.2's, with their restarts (`RESTART CAR`, `RESTART CDR`, none for
`BAD-CDR-CODE`). The trap package also receives the `DEFAULT-ARG-LOCATIONS`
annotations of these rows (`strata/ucode.dl`): `GET M-B M-D` (7415),
`GET-LOCATION-OR-NIL M-B M-D`, `GETL M-B M-S` (7500), `INTERNAL-GET-3
M-B M-D M-E`, `NTH PP M-T`, `NTHCDR PP M-T`, `NTH-SAFE PP M-T` and
`NTHCDR-SAFE PP M-T`.

### 20.9 Stops and halts

As 13.9: a stop is not guest-visible, and the state is as at the
instruction's start, `pc` past it. Words a row pushed above the
restored `sp` are not machine state (section 1).

* **Invoke**: the property list of an instance or of a named structure
  (20.2), in the GET rows, GETL and TYPEP's `GET`.
* **Instances in the CAR and CDR steps** (NTH, NTHCDR, the GET walks,
  TYPEP's `NTH`): as 12.13.
* **A trap inside the named-structure check of GETL or
  GET-LOCATION-OR-NIL** (20.2).
* **AP-1 on an array type 0 or 20-31** (20.6; PQ4).
* **The decode's stops and halts** (16.13, 18.B7) for AP-1, and
  NAMED-STRUCTURE-P's (19.11) for the property list of an array and for
  TYPEP.
* **Raw and typed accesses** stop, fault or halt as the funnel's do
  (section 1).

### 20.10 Unverified points

* **PQ1. Named structures and instances in GET.** The boot's 198
  INTERNAL-GET-2 and 43 GETL executions are not known to stay off the
  invoke path. Experiment: the lockstep reports the data type of the
  object at each GET row over a boot (`s011/body-150026696` is one
  INTERNAL-GET-2). Default: the invoke stop, which names S3.5.
* **PQ2. TYPEP's include walk.** 20.7 follows the microcode's element
  13, which the System 100 layout and image say is not the include slot.
  Experiment: a fixture running `TYPEP-STRUCTURE-OR-FLAVOR` on an
  instance of a structure that includes another, asking for the included
  type, in the reference (the Lisp definition answers `T`; the
  microcode's reading of element 13 answers `NIL` when that slot is
  `NIL`). Default: as specified (element 13).
* **PQ3. The flavor descriptor offset.** Offset 14 is derived by
  counting `INSTANCE-DESCRIPTOR-OFFSETS` (the `ASSIGN-VALUES` of
  `qcom` 1386 gives each name its position; the repeated `IGNORE` names
  do not shift the later ones); no fixture reads it. Experiment: the
  boot's TYPEP rows on instances (1624 boot executions in all),
  compared word for word. Default: as specified.
* **PQ4. AP-1 on an undefined array type.** `SKIP-IF-NUMERIC-ARRAY`
  calls `TRAP` for type 0 and 20-31 from 10331, where the error table
  has no entry. Experiment: AP-1 on an array whose header type was set
  to 0 with `%P-DPB`, in the reference. Default: the stop.
* **PQ5. Traps not exercised.** No fixture has a trap in these rows;
  they rest on the microcode, as 13.11 AU6 says for section 13.
  Experiment: a reference fixture per trap site of 20.8 (6257, 6261, a
  CDR-step trap in NTHCDR and in a GET walk, 10333), compared after the
  error handler's restart. Default: as specified.
* **PQ6. NTHCDR-SAFE and NTH-SAFE.** 20.5 follows the microcode's reuse
  of `M-1`, which makes every count of 1 or more walk to the end of the
  list. Experiment: `(NTHCDR-SAFE 1 '(A B C))` and `(NTH-SAFE 1 '(A B
  C))` in the reference (the documented results are `(B C)` and `B`;
  the microcode reading gives `NIL` and `NIL`). Neither row runs in the
  boot or the Listener traces. Default: as specified.

### 20.11 Dependencies and the rows left to other packages

The rows need no interface beyond those of sections 12, 16, 18 and 19.
The invoke stop and the instance stops of the steps are replaced when
S3.5 gives instance invocation and calls of named structures
(`docs/microcode-notes/callee-contract.md`): a misc row then calls the object with the
operation keyword and the row's arguments and takes the value in `t`,
as 17.7's guest call does for `EQUAL`.

Rows that share code with this section and are not specified here:

| Row | Boot executions | Why |
|---|---|---|
| `MISC 253 GET-LEXICAL-VALUE-CELL` (375) | 0 | shares `XGETI1`, but first scans a list in the PDL buffer word by word, a fast path whose result differs from the plist walk when a value equals the key (1769-1788) |
| `MISC 417 ELT` (641), `SETELT` | 0 | share the NTHCDR walk with reversed arguments (`XNTHCDR-REVERSE`, 555-581), and dispatch an array to `COMMON-LISP-AR-1` and `SET-AR-1` |
| `MISC 462 AP-1-FORCE` (716) | 0 | shares `XAP-1-X` after `ARRAY-DECODE-1-FORCE`, the rank-forced decode (uc-array 430-462) |
| `MISC 386 AP-2`, `MISC 387 AP-3` | 0; 0 | the multi-dimensional decode (18.B3); an arrays package (`AP-LEADER` is 21.5) |
| `MISC 231 GET-PNAME` (347) | 39 | a symbol cell read (`XGPN`, 1994), with section 19.4's rows |

### 20.12 Worked examples

The plist in these examples is CDR-coded at `0o20000`: words
`0o20000` = symbol `A` (`CDR-NEXT`), `0o20001` = `FIX 5` (`CDR-NEXT`),
`0o20002` = symbol `B` (`CDR-NEXT`), `0o20003` = `FIX 7` (`CDR-NIL`). The
symbol `S` is at `0o10000`, and its property cell `0o10003` holds
`DTP-LIST 0o20000`.

**INTERNAL-GET-2 S B.** Pop `k` = `B`, `o` = `S`. The property list:
`TRANSPORT` read at `0o10003`, `t` := `DTP-LIST 0o20000`. Step 5: car
`A`, cdr `DTP-LIST 0o20001` (`CDR-NEXT`). `A` is not `B`: the CDR step
on `0o20001` (`CDR-NEXT`) gives `DTP-LIST 0o20002`. Step 5: car `B`, cdr
`DTP-LIST 0o20003`; a match: the CAR step on `0o20003` gives `FIX 7`.
`t` := `FIX 7`. Pops 2. With INTERNAL-GET-3 S C `FIX 0`, the walk ends at
`NIL` after the CDR step on `0o20003` (`CDR-NIL`) and `t` := `FIX 0`.

**GET-LOCATION-OR-NIL S B.** As above to the match; `t` := `DTP-LOCATIVE
0o20003`.

**GETL S (C B).** The walk pushes `l` = `DTP-LIST 0o20000`, takes `i` =
`A`, finds neither `C` nor `B` equal to it, pops `l` and steps twice to
`0o20002`; then `i` = `B` matches the list's second element, and `t` :=
`l` = `DTP-LIST 0o20002`, the plist `(B 7)`.

**NTH 2 of the list at `0o20000`.** n = `FIX 2`: `c` = 2. CDR step:
`0o20001`; `c` > 1, `c` := 1; CDR step: `0o20002`; `c` is 1: the walk
ends. The CAR step on `0o20002` gives `B`. NTHCDR 5 of the same list:
four CDR steps reach `NIL` (`0o20003` is `CDR-NIL`), and the next
iteration returns `NIL`. NTH with n = `FIX -1` (pointer `0o177777777`)
traps 6261.

**AP-1.** Array `DTP-ARRAY-POINTER 0o30000` whose header is `ART-Q`,
rank 1, short length 10; index `FIX 3`. The decode gives `E` =
`0o30001`, `S` = 10; 3 < 10. `ART-Q` is not numeric: `t` :=
`DTP-LOCATIVE 0o30004`. On an `ART-8B` array the same operands trap
10333.

**TYPEP-STRUCTURE-OR-FLAVOR.** `x` a named structure whose name is
`FOO`, `y` = `BAR`. NAMED-STRUCTURE-P gives `FOO`, not `BAR`. Push `x`,
`y`; `GET` of `FOO`'s `DEFSTRUCT-DESCRIPTION` gives the description `d`;
`NTH 13 d` is `NIL` (the `DUMMY` slot) and its CAR is `NIL`; pop `y`,
`x`; `t` := `NIL`. With `y` = `FOO`, step 2 gives `T` at once.

### 20.13 Catalog rows

`profiles/100/catalog/contracts.json` gives the 10 rows of 20.1 with
this section as their contract and status `specified`.

## 21. Misc primitives (S3.10, fifth group)

This section gives `%OPEN-CALL-BLOCK` and `%ACTIVATE-OPEN-CALL-BLOCK`
(a call block opened from data), the four bus rows that reach the device
windows (`%XBUS-READ`, `%XBUS-WRITE`, `%UNIBUS-READ`, `%UNIBUS-WRITE`),
`AP-LEADER` (a locative to a leader slot), `INDICATORS-VALUE` (`t` as a
value) and the two TV rows
`%DRAW-CHAR` and `%DRAW-RECTANGLE`. Conventions are section 19's: misc
numbers are the catalog's (decimal) with the octal `DEFMIC` number after
them, error-table entries are named by their I-memory address in octal
(`strata/ucode.dl` `error_table`), and data-type codes are `word.dl`
`word_data_types` (decimal). Routine line numbers are of the file each row
names. Addresses, offsets and word values are octal; bit numbers, bit
counts and other counts are decimal.

### 21.1 Rows

| Row | Routine | Arguments (last at `sp`) | Result |
|---|---|---|---|
| `MISC 347` (533) `%OPEN-CALL-BLOCK` | `XOCB`, then `CBM0` (uc-call-return 1662-1692; uc-macrocode 466-484) | function, ADI pair count, destination | the function word |
| `MISC 349` (535) `%ACTIVATE-OPEN-CALL-BLOCK` | `XAOCB` (uc-call-return 1694-1703) | none | none: activates the open block |
| `MISC 415` (637) `%XBUS-READ` | `XXBR`, `XUBR0` (uc-cadr 121-130) | X-bus word offset | the word read, as an integer |
| `MISC 416` (640) `%XBUS-WRITE` | `XXBW` (uc-cadr 163-172) | X-bus word offset, word | the address word |
| `MISC 365` (555) `%UNIBUS-READ` | `XUBR`, `XUBR0` (uc-cadr 132-137) | Unibus byte address | the word read, as an integer |
| `MISC 366` (556) `%UNIBUS-WRITE` | `XUBW` (uc-cadr 174-184) | Unibus byte address, word | the word |
| `MISC 388` (604) `AP-LEADER` | `XAPLD`, `XFLAD1` (uc-array 1712-1733, 1747-1751) | array, index | locative to the leader slot |
| `MISC 525` (1015) `INDICATORS-VALUE` | `XPUSH-CDR-STORE-INDS` (uc-macrocode 785-786) | none on the stack (`defmic` lists `OBJECT`) | `t` unchanged |
| `MISC 448` (700) `%DRAW-CHAR` | `X-DRAW-CHAR` (uc-tv 144-263), `SELECT-SHEET`, `TVXYADR` | font, character code, x, y, ALU function, sheet | `NIL` |
| `MISC 449` (701) `%DRAW-RECTANGLE` | `X-DRAW-RECTANGLE` (uc-tv 298-345), `SELECT-SHEET`, `TVXYADR` | width, height, x, y, ALU function, sheet | `NIL` |

The argument lists are `defmic` 228, 230, 248-249, 271, 298-299,
332-333 and 428. Every row is a MISC row (section 6.6); the result goes to `t`
and is delivered by 6.6, except `%ACTIVATE-OPEN-CALL-BLOCK`, which
delivers nothing (21.3).

### 21.2 Shared definitions

Delivery, pops, typed and raw reads, addresses and continuations are
16.2's; the array header and `GAHDR` are 16.7's. A raw write is the
funnel's `lm_mem_write`, with no write test: these routines store with
`VMA-START-WRITE` and `CHECK-PAGE-WRITE` and no `GC-WRITE-TEST`. Four
more definitions:

**Integer to 32 bits** (`GET-32-BITS`, uc-arith 395-415). Input the word
`v` at `sp`; the result `u` is 32 bits:

1. `v` is `DTP-FIX`: pop it; `u` := its value sign-extended from 25 bits
   (`FXUNPK-P-1`, 611-616). This test is a compare with `DTP-FIX` alone
   (398-399), not `TRAP-UNLESS-FIXNUM`: a `DTP-CHARACTER` word goes on
   to step 2 and traps there.
2. Otherwise pop `v` into `M-I`. If its data type is not
   `DTP-EXTENDED-NUMBER` (6), trap 13273 `ARGTYP (FIXNUM BIGNUM) M-I
   NIL`, no restart (`ASSURE-BIGNUM`, 382-393). The runtime reads no
   memory here. The CADR has started a read at the word (400) and traps
   before its `CHECK-PAGE-READ`, so the read's data is unused and its
   fault never taken; only a read with a side effect, of a device
   register in the I/O window, could differ (21.11 BQ2).
3. `TRANSPORT-HEADER` read at `pointer(v)`: the header `h` at the
   transported location `L`. If the header-type field of `h` (bits
   19-23) is not the bignum type (numbers contract 2), trap 13301 with
   the same entry. Only the field is tested, whatever `h`'s data type
   (`ASSURE-BIGNUM` masks it out of the word, 390-391), as `GET-FLONUM`
   does (numbers contract 7.4): a word of another data type whose bits
   19-23 are 6 is taken as a bignum header, and the halt class of
   numbers contract 6.1 does not apply here.
4. `n` := `BIGNUM-HEADER-LENGTH` of `h` (bits 0-17). Raw read at `L + 1`:
   `u` := that word (all 32 bits, though a digit uses 31). If `n` is 2 or
   more, raw read at `L + 2` and set bit 31 of `u` to bit 0 of that word.
   If `BIGNUM-HEADER-SIGN` (bit 18) is set, `u` := `-u` modulo 2^32.

**32 bits to an integer** (`RETURN-M-1`, uc-arith 629-633; 13.2). For a
32-bit word `r` read as a two's-complement value: in -2^24 to 2^24 - 1,
`t` := `FIX` of `r` (CDR code 0); otherwise `t` := the overflow bignum of
numbers contract 5.7 (one digit when |r| < 2^31, else two;
`FIX-OVERFLOW-1`, 667-718), consed as its 9.2 says with no roots: no
operand is live across the cons.

**The bus windows.** `LOWEST-IO-SPACE-VIRTUAL-ADDRESS` is 177000000 and
`LOWEST-UNIBUS-VIRTUAL-ADDRESS` 177400000 (uc-cadr 10-11), the first
addresses of the X-bus I/O and Unibus windows (`docs/device-contract.md`
section 1). A bus row forms a 25-bit address as section 1 says and hands
it to the funnel, which routes it to the window's device handler like any
other address in the window: a listed register does what the device
contract's tables say, and an unlisted one stops `LM_MEM_DEVICE_ERROR`
naming the window, the address and the direction. The rows never form a
host address; no argument reaches anything but the funnel.

**The ALU function.** The TV rows take the ALU function `f` as bits 0-3
of the popped word (`DPB ... OAL-ALUF`, a 4-bit field at bit 3 of the
microinstruction, uc-parameters 275; the routines OR it into a `SETZ`
instruction, whose ALU-op field is 0, `sys/sys/cadsym.lisp` 264). The
data type is not checked; bits 4-31 are ignored. The new word is `f(m,
a)`, bitwise over all 32 bits, where `m` is the old word (the
instruction's M source, `READ-MEMORY-DATA`) and `a` the row's pattern
(the A source). The 16 codes are the assembler's names (`cadsym`
264-279):

| `f` | Name | Result | `f` | Name | Result |
|---|---|---|---|---|---|
| 0 | `SETZ` | 0 | 10 | `ANDCB` | `~m & ~a` |
| 1 | `AND` | `m & a` | 11 | `EQV` | `~(m ^ a)` |
| 2 | `ANDCA` | `m & ~a` | 12 | `SETCA` | `~a` |
| 3 | `SETM` | `m` | 13 | `ORCA` | `m \| ~a` |
| 4 | `ANDCM` | `~m & a` | 14 | `SETCM` | `~m` |
| 5 | `SETA` | `a` | 15 | `ORCM` | `~m \| a` |
| 6 | `XOR` | `m ^ a` | 16 | `ORCB` | `~m \| ~a` |
| 7 | `IOR` | `m \| a` | 17 | `SETO` | all ones |

`ANDCA` complements its A operand: `XOCB` clears a flag with `ANDCA` of
the word and a mask (uc-call-return 1685-1686). The other names follow
the same rule, `C` complementing the operand named after it (21.11
TQ1). Lisp passes `ALU-IOR`, `ALU-ANDCA`, `ALU-XOR` and `ALU-SETA`
(`cold/docmic.lisp` 1393, `window/sheet.lisp` 1281). Bits of the word
outside the pattern are rewritten too: `f(m, 0)` is `m` for `IOR`, `XOR`
and `ANDCA` and 0 for `SETA`.

**The work of a TV row.** %DRAW-CHAR's row loop and %DRAW-RECTANGLE's
column and row loops run as many times as the guest's counts say,
with no check ahead of the work: the CADR has none, and finishes or
traps partway. Every %DRAW-RECTANGLE row reads a screen word (21.8
step 5), and every %DRAW-CHAR row charges one work unit before its
reads (21.7 step 7), since a row the sheet clips reads nothing; so
the work budget of 3.2 bounds both rows, and a drawing that reaches
the limit stops there with 3.2's state, the words already drawn
staying drawn. A whole 768 by 963 screen is 23,112 words, a
rectangle of 24 columns of 963 rows, whose work is 46,249 units.

Comparisons in the TV rows are of 32-bit two's-complement values, as the
CADR's conditional jumps are; sums are modulo 2^32 and become addresses
by section 1's rule.

### 21.3 %OPEN-CALL-BLOCK and %ACTIVATE-OPEN-CALL-BLOCK

These rows open a call block whose function and destination are data,
for calls whose argument count is not known when the code is compiled;
the arguments are then pushed and `%ACTIVATE-OPEN-CALL-BLOCK` activates
the block. The block is section 14's: the opening is `lm_call_open`
(14.2) and the activation `lm_call_activate` (14.4) with the callee
contract (`docs/microcode-notes/callee-contract.md`), which this section does not
restate.

**%OPEN-CALL-BLOCK** (`XOCB`). No operand is type-checked.

1. Pop the destination: `d` := its pointer. If `d` = 4, `d` := 2
   (`D-RETURN`, uc-parameters 173; the routine maps the old code). If
   `d` is then not 0 to 3 the runtime stops `UNIMPLEMENTED` naming the
   row and `d` (21.11 OQ1).
2. Pop the ADI pair count: `n` := its pointer.
3. Pop the function: `fn` := its typed pointer.
4. If `n` > 0, the ADI is the `2n` words from `s - 2n + 1` to `s`, where
   `s` is `sp` now. If `2n > s - ap`, that is if the lowest ADI word
   `s - 2n + 1` is at or below `ap` (compared as signed integers without
   wrapping, `n` being up to 2^25 - 1), the runtime stops with a report:
   those words would be the current frame's function word or its call
   block, or lie below it, which the CADR reaches through its 10-bit
   PDL-buffer index; below the active frame that index may alias words
   that are not in the buffer. The stop is a conservative bound, not a
   proven aliasing (21.11 OQ2). An ADI whose lowest word is `ap + 1` is
   legal: a function with no arguments and no locals pushes it there. A
   larger `n` that reaches down into the current frame's arguments and
   locals is legal too, and step 6 changes bit 30 of those words as the
   CADR does (uc-call-return 1675-1686).
5. **Open**: `lm_call_open(vm, fn, d)` (14.2): the four block words at
   `s + 1` to `s + 4`, the function word `fn` with CDR code 0, `ipmark`
   := `s + 4`. Its stops (the deltas, the PDL bound) come before any
   write of step 6.
6. If `n` > 0 (`XOCB1`-`XOCB3`): set bit 30 (`%%ADI-PREVIOUS-ADI-FLAG`,
   `frame.json` `adi_fields`) in each word from `s - 2n + 2` to `s`, and
   clear it in the word at `s - 2n + 1`, the last word of the ADI. `lc` :=
   1 if the info word of any pair (`s`, `s - 2`, ..., `s - 2n + 2`) has
   `%%ADI-TYPE` (bits 20-22) equal to `ADI-FEXPR-CALL` (3, `frame.json`
   `adi_kinds`), else 0. Set `%%LP-ENS-LCTYP` (bit 16) to `lc` in the
   entry state at `s + 3`, and set `%%LP-CLS-ADI-PRESENT` (bit 20) in the
   call state at `s + 1`. The ADI words are rewritten in place, raw,
   within section 1's PDL bound; only bit 30 changes.
7. `t` := `fn`. Deliver by 6.6 (`defmic` 738 allows only `D-IGNORE`).
   Pops 3, pushes 4.

The CADR makes step 6's changes to the ADI words before it opens the
block and sets the two state bits after; nothing between reads them, so
the order above gives the same words and lets a stop in step 5 leave the
ADI unchanged. A block with `%%LP-ENS-LCTYP` set is a fexpr call, and
its activation is `lm_call_activate` like any other: the callee contract
(section 11) says how each kind of callee takes the bit. Of the FEF
paths, only the fast option with a rest argument (14.5) and the ADL
(14.6) consult it; a fast-option FEF without a rest argument ignores it
and is entered as an ordinary call (14.5 step 1).

**%ACTIVATE-OPEN-CALL-BLOCK** (`XAOCB`). The word at `sp` (section 1's
bound) gets CDR code `CDR-NIL` (2), its other bits kept: the last
argument, or the function word itself when no argument was pushed. Then
`lm_call_activate(vm)` (14.4) activates the block at `ipmark`. The
instruction's destination is not used: the CADR's misc dispatch pushes a
return address for every destination but `D-IGNORE` (uc-macrocode
508-518), and `XAOCB` pops the micro-stack empty before it activates
(1695-1699, marked as a workaround for a compiler bug), so no delivery
runs. The call's value goes where the block's own destination says.
Pops 0.

### 21.4 The bus rows

**%XBUS-READ** (`XXBR`). The offset `o` is at `sp`.

1. `o` must pass `TRAP-UNLESS-FIXNUM` (13.3: `DTP-FIX` or
   `DTP-CHARACTER`), else trap 51 `ARGTYP FIXNUM PP 0`, nothing popped,
   no restart. Only the pointer of `o` is used below, whichever of the
   two it is.
2. Pop `o`. The address is `pointer(o) + 177000000`. Offsets 0 to 377777
   reach the X-bus window, and 400000 to 777777 the Unibus window (the
   word for Unibus byte address `2 (pointer(o) - 400000)`); every other
   offset, a negative one included, gives a sum of 2^25 or more, which
   stops by section 1's rule.
3. Raw read at the address: the word `r`. `t` := `r` as an integer (21.2).
   Deliver by 6.6. Pops 1.

**%UNIBUS-READ** (`XUBR`). As %XBUS-READ, with trap 56 and the address
`177400000 + ((a >> 1) & 377777)`, where `a` is the whole argument word:
bits 1-17 of the byte address, so every argument addresses a word of the
Unibus window, and the sign and bit 0 are ignored. A Unibus register
reads 16 bits (device contract 1.2), so `t` is always a fixnum.

After the read only the overflow bignum's cons of an X-bus word outside
the fixnum range can fail; its traps restart inside the allocation
(allocator contract section 9), and an X-bus read is pure, so no
restart repeats a read that acts. The CADR takes no sequence break
between the read and the return (uc-cadr 128-130); the runtime takes
none inside an instruction.

**%XBUS-WRITE** (`XXBW`). The word is at `sp`, the offset below it.

1. Integer to 32 bits (21.2) on the word, which pops it: `u`. Its traps
   13273 and 13301 name no restart.
2. The offset `o` must pass `TRAP-UNLESS-FIXNUM`, else trap 101 `ARGTYP
   FIXNUM PP 0` with the word already popped; no restart.
3. Pop `o`. The address is formed as for %XBUS-READ. `t` := the whole
   popped word plus 177000000, modulo 2^32: whenever the address fits,
   `o`'s CDR code and data type (`DTP-FIX`, or `DTP-CHARACTER`) and the
   address as the pointer (`M-T`; the source calls it a random fixnum,
   uc-cadr 169).
4. Raw write of `u` at the address. Deliver by 6.6. Pops 2.

**%UNIBUS-WRITE** (`XUBW`). The word `v` is at `sp`, the address below.

1. `v` must pass `TRAP-UNLESS-FIXNUM`, else trap 106 `ARGTYP FIXNUM PP
   1`, nothing popped; no restart.
2. Pop `v`: `t` := its typed pointer.
3. The address word must pass `TRAP-UNLESS-FIXNUM`, else trap 110
   `ARGTYP FIXNUM PP 0` with `v` popped and in `t`; no restart (the
   source notes the entry is not continuable, uc-cadr 178).
4. Pop it; the address is formed as for %UNIBUS-READ. Raw write of `t`
   at the address; the register takes bits 0-15 (device contract 1.2).
   Deliver by 6.6. Pops 2.

What the device does with each read or write, and which registers stop,
is the device contract's (sections 1.1, 1.2, 6 and 13.3): the keyboard
data and bus-interface registers stop there, and Lisp reaches the mouse,
clock, beeper, IOB control, TV memory and control, and Chaosnet
registers.

### 21.5 AP-LEADER and INDICATORS-VALUE

**AP-LEADER** (`XAPLD`, uc-array 1747-1751) calls `XFLAD1`, the start
of `MISC ARRAY-LEADER` (16.10): the index at `sp` must pass `TRAP-UNLESS-FIXNUM`,
else trap 12115 `ARGTYP FIXNUM PP 1`, nothing popped, no restart; pop the
index (`q` its pointer), pop the array, `GAHDR` (16.7) and the leader
address of 16.10, with its traps 12121 and 12125 and their restarts.
Then `t` := the `DTP-LOCATIVE` word with pointer `L - (q + 2)`, the
slot's address, CDR code 0 (`XAP1B`). Nothing is read at the slot.
Deliver by 6.6. Pops 2.

**INDICATORS-VALUE** (`XPUSH-CDR-STORE-INDS`, uc-macrocode 785-786) is a
lone `POPJ` ("Return the contents of M-T"): it pops nothing, reads
nothing and leaves `t` as the previous instruction left it, so the
delivery of 6.6 turns the indicators (section 7) into a value: `D-PDL`
pushes `t`'s typed pointer with `CDR-NEXT`, `D-IGNORE` changes nothing.
The `defmic` entry (428) names an argument `OBJECT`, but the routine
takes none from the stack; its last flag keeps the compiler from
treating it as an ordinary call. The compiler emits it after an
instruction that sets `t` as a predicate, such as
`PUSH-CDR-IF-CAR-EQUAL` (uc-macrocode 742-756; fixture
`s27/call-1035007651`). It has no trap and no stop of its own.

### 21.6 The sheet and the position

Both TV rows first select the sheet they draw on, then turn x and y into
a word address and a bit.

**The sheet parameters** are machine state: `A-TV-CURRENT-SHEET` (A 102,
Lisp-visible as `%CURRENT-SHEET`), the key, and six cached words (A
355-362, state contract section 1, hidden in the display record):
`ADDRESS` (`A-TV-SCREEN-BUFFER-ADDRESS`), `END`
(`-BUFFER-END-ADDRESS`), `LPL` (`-LOCATIONS-PER-LINE`), `BITOFF`
(`-BUFFER-BIT-OFFSET`), `P` (`-BUFFER-PIXEL-SIZE-MROT`, the log2 of the
bits per pixel) and `WIDTH` (`A-TV-SCREEN-WIDTH`). While the key equals
the sheet the rows use the cached words, not the sheet's; Lisp clears
the key when a sheet's array changes (state contract, A 355-362).

**Selecting the sheet** (`SELECT-SHEET`, uc-tv 63-123). Pop the sheet:
`x` := its typed pointer.

1. `x` is `DTP-INSTANCE` (23):
   1. If `x` differs from the word `A-CURRENTLY-PREPARED-SHEET` (all 32
      bits; the forwarded variable `CURRENTLY-PREPARED-SHEET`), trap
      22237 `TURD-ALERT M-C`, `x` in `M-C`, no restart.
   2. If `x` equals `A-TV-CURRENT-SHEET`, done.
   3. Raw read at `pointer(x) + 2` (instance variable 2): `LPL` := its
      pointer. Raw read at `pointer(x) + 16` (decimal 14): `WIDTH` := its
      pointer. `TRANSPORT` read at `pointer(x) + 1`: the screen array
      word `A`, whole.
   4. `GAHDR` (16.7) on `A`: `h`, `L`, `D`, `E`, `S`. `q` := 0. If the
      displaced bit of `h` is set, the displaced setup of 16.7 gives `E`
      and `S`; an indirect array (displaced to an array pointer) stops
      `UNIMPLEMENTED` naming the row (21.11 TQ2).
   5. `y` := the array type (bits 19-23 of `h`). If `y` is 0 the runtime
      stops `UNIMPLEMENTED` (21.11 TQ3). `P` := `y - 1`. If `P` > 5,
      trap 22261 `ARGTYP NUMERIC-ARRAY M-A`, no restart. If `D` is not
      2, trap 22262 `ARRAY-NUMBER-DIMENSIONS M-D 2 M-A`, no restart.
      (`LPL`, `WIDTH` and `P` are already written at these traps; the key
      is not.)
   6. `BITOFF` := `(q mod 2^27) << P` (0 here); `ADDRESS` := `E`; `END`
      := `E + ((S >> (5 - P)) mod 2^27)`, the data's length in words;
      `A-TV-CURRENT-SHEET` := `x`.
2. `x` is `DTP-ARRAY-POINTER` (17), an array sheet
   (`SELECT-SHEET-ARRAY`, which decodes the array as a two-dimensional
   `AREF` through `BITBLT-DECODE-ARRAY`, uc-tv 708-732): the runtime
   stops `UNIMPLEMENTED` naming the row and the array sheet (21.11 TQ2).
3. Any other data type: the CADR executes a `CALL-NOT-EQUAL` with no
   target (uc-tv 104), though error-table entry 22274 `ARGTYP (INSTANCE
   ARRAY) M-C NIL SELECT-SHEET` follows it. The runtime stops
   `UNIMPLEMENTED` naming the row and the data type (21.11 TQ4).

**The position** (`TVXYADR`, uc-tv 276-294), after the ALU function is
popped:

1. `y` at `sp` must pass `TRAP-UNLESS-FIXNUM` (13.3: `DTP-FIX` or
   `DTP-CHARACTER`, uc-tv 276), else trap 22455 `ARGTYP FIXNUM PP NIL`,
   no restart. Pop it; `y'` := `sext20(pointer(y) mod 2^20)`, where
   `sext20` sign-extends from bit 19.
2. `x` at `sp` must pass `TRAP-UNLESS-FIXNUM` (uc-tv 279), else trap
   22457 with the same entry, `y` popped. Pop it.
3. `v` := `((pointer(x) << P) + BITOFF) mod 2^32`. `e` := `ADDRESS + y'
   * (LPL mod 2^12) + sext20((v >> 5) mod 2^20)`, modulo 2^32. `MPY12`
   (uc-tv 267-270) multiplies a signed 20-bit multiplicand by the low 12
   bits of `LPL`: its multiply steps shift right duplicating the sign
   bit, so the product is exact and fits 32 bits (21.11 TQ5). `b` := `v
   mod 32`. `e` is the word holding the pixel and `b` its bit: pixel x is
   bit x mod 32 of its word (device contract 6.1). A negative x or y
   reaches the words left of or above the sheet's origin, which the rows'
   range checks skip (21.7) or trap on (21.8), so a cursor can sit partly
   off the sheet (uc-tv 127-141).

### 21.7 %DRAW-CHAR

`X-DRAW-CHAR` (uc-tv 144-263). The font is an array whose leader holds
the raster's shape (uc-tv 21-33): element 5 the raster height, 6 the
raster width, 7 the rows per word, 8 the words per character. Each data
word holds rows of the character's raster, the first row in the low
bits.

1. Select the sheet (21.6). Pop the ALU function `f` (21.2). The
   position (21.6): `e`, `b`.
2. Pop the character code: `k` := its pointer (no check).
3. Pop the font `F`; `GAHDR` (16.7) on it, with its trap 10767 and
   restart `GAHDR`: `L`, `E_F`.
4. Raw reads at `L - 12`, `L - 10`, `L - 11`, `L - 7` (leader elements
   8, 6, 7, 5, in that order; no transport, and no check that the leader
   exists or is that long): `o` := `sext20(bits 0-19 of the first) * (k
   mod 2^12)` modulo 2^32 (`MPY12`, signed as in 21.6), `w` := the
   pointer of the second, `R` := the
   pointer of the third, `H` := the pointer of the fourth.
5. If `w` > 32 the CADR halts (`ILLOP`); the runtime stops with a
   report. If `w` is 0, or `w` is 32 and more than one row is drawn, the
   run-time byte instructions get fields outside their range (the source
   notes the `w` = 32 case, uc-tv 164-165); the runtime stops
   `UNIMPLEMENTED` (21.11 TQ3).
6. Rows `n` := `H`, or 1 if `H` <= 1: the first row is drawn before the
   count is tested. Rows per word `R'` := `R`, or 1 if `R` is 0.
7. For row `i` from 0 to `n - 1`, with `c_i` := `e + i * LPL` (the whole
   `LPL`):
   * Charge one work unit (`lm_mem_charge(1)`, 3.2): a row the sheet
     clips makes no access, and `n` comes from the font.
   * At `i mod R'` = 0, raw read the font word at `E_F + o + i / R'`
     (integer division) into `m`. Otherwise `m` := `m >> w` (logical),
     the next row.
   * `r` := the low `w` bits of `m`, the row's pixels.
   * If `b + w` <= 32: if `ADDRESS` <= `c_i` < `END`, raw read the word
     at `c_i` and raw write `f(old, r << b)` there.
   * Otherwise the row crosses a word boundary (`b` >= 1): if `ADDRESS`
     <= `c_i` < `END`, raw read and write `c_i` with `f(old, (r << b) mod
     2^32)`; then, if `ADDRESS` <= `c_i + 1` < `END`, raw read and write
     `c_i + 1` with `f(old, r >> (32 - b))`.
   A word outside the range is neither read nor written, and the loop
   goes on.
8. `t` := `NIL`. Deliver by 6.6. Pops 6.

The font reads are not checked against the font array: like every access
they go through the funnel, so a malformed font reads other guest memory
or stops as the funnel says, never host memory. No font word is read
after the last row.

### 21.8 %DRAW-RECTANGLE

`X-DRAW-RECTANGLE` (uc-tv 298-345): a rectangle `W` bits wide and `h`
rows high with its top-left pixel at (x, y), combined with the sheet by
`f`.

1. Select the sheet (21.6). Pop the ALU function `f`. The position: `e`,
   `b`.
2. Pop the height: `h` := its pointer. Pop the width: `W` := `(pointer
   << P) mod 2^25`, in bits. Neither is type-checked.
3. If `h` = 0 or `W` = 0: `t` := `NIL`; deliver by 6.6; pops 6.
4. Push the word `z` := `(DTP-FIX in bits 25-29, W in bits 0-24) + b`,
   modulo 2^32, CDR code 0 (raw push, section 6.3's bound). `C` := bits
   5-24 of `z`, the columns after the first; `j` := bits 0-4, the bits in
   the last column. The first column's mask is bits `b` to 31 (uc-tv
   314-316). With `C` = 0 there is one column, whose mask is the low `j`
   bits of that (344): bits `b` to `j - 1`. Otherwise the first column
   has bits `b` to 31, the next `C - 1` all bits, and, if `j` > 0, a
   last one bits 0 to `j - 1`.

   **A width that carries.** When `W + b` is 2^25 or more (`W` within 31
   of 2^25, such as a width of -1 with `P` = 0, and `b` > 0), the sum
   carries into `z`'s data-type field, making it 6
   (`DTP-EXTENDED-NUMBER`), which nothing reads: on this path `z` is
   popped at `XTVERS3` before any memory access. `C` = 0 and `j` =
   `W + b - 2^25`, below `b` (21.11 TQ6). The CADR takes the `C` = 0 path
   unchanged. If `j` = 0 nothing is drawn: `z` is popped at `XTVERS3`
   and the row returns `NIL` (step 6). Otherwise there is one column at
   `e` whose mask is empty (bits `b` to `j - 1` with `j` <= `b`): step 5
   runs on it in full, its checks, traps and reads included, and
   rewrites each of its `h` words with `f(old, 0)`, which clears them
   for `SETA` and leaves them for `IOR`, `XOR` and `ANDCA` (21.2).
5. For each column `k` in order, at word `e_k` := `e + k` with its mask
   `a`:
   1. If `e_k` < `ADDRESS` (trap 22514) or `e_k` >= `END` (22515), trap
      `TV-ERASE-OFF-SCREEN`, no restart.
   2. For row `i` from 0 to `h - 1`, `c` := `e_k + i * LPL`: raw read at
      `c`; if `c` >= `END`, trap `TV-ERASE-OFF-SCREEN` (22521); raw write
      `f(old, a)` at `c`.
   3. Raw read at `e_k + h * LPL`, the word below the column, whose value
      is not used: the CADR starts the next row's read before it tests the
      count (`XTVERS1`). That address is not checked against `END`.
6. `t` := `NIL`. Deliver by 6.6. The six arguments are popped; `z` was
   pushed and is popped again, so `sp` ends 6 below its start.

`z` is popped at `XTVERS3` (uc-tv 340-345), after the columns drawn with
`C` counted down and before the column drawn from there: the only column
when `C` = 0, and the last column when `C` > 0 and `j` > 0. The row loop
checks only the end of the buffer and the column loop also its start, as
the CADR does. At a `TV-ERASE-OFF-SCREEN` trap the words already written
stay written, and `z` is on the stack unless the trapping column is the
one drawn after `XTVERS3`.

### 21.9 Traps and continuations

As 16.12 and 12.2: each trap site hands the trap package the row, the
next step and the live values. An entry that names no restart ends the
instruction for the error handler, with the state the table gives.

| Row | Trap site | Resumes with | Live values |
|---|---|---|---|
| %ACTIVATE-OPEN-CALL-BLOCK | the activation's (14.4, callee contract) | as those say | as those say |
| %XBUS-READ, %UNIBUS-READ | 51, 56 | none (no restart) | the argument at `sp` |
| %XBUS-READ | a trap of the overflow bignum's cons (21.2) | inside the allocation (allocator contract section 9), then the bignum's digits and the delivery; the read is not repeated | `FIX-OVERFLOW-1`'s registers at `BNCONS` (uc-arith 670-709): `M-1` = \|r\|, `M-2` = 0, `M-C` the sign (`BIGNUM-HEADER-SIGN` set for a negative `r`), `M-J` the digit count, `M-B` = `M-J` + 1 |
| %XBUS-WRITE | 13273, 13301 | none | `M-I` the popped word at 13273; at 13301 the transported address `L` (`ASSURE-BIGNUM` sets `M-I` from `VMA` before the test, uc-arith 389) |
| %XBUS-WRITE | a `TRANS-TRAP` of the bignum's header read | 18.B5's protocol, then 21.2 step 4 | `M-I` |
| %XBUS-WRITE | 101 | none | `M-1` the 32 bits; the offset at `sp` |
| %UNIBUS-WRITE | 106; 110 | none | the arguments on the stack; at 110 `t` the word |
| AP-LEADER | 12115, 12121, 12125, `GAHDR`'s 10767 and its header read | as 16.12 for ARRAY-LEADER (restarts `XFLAD1-RESTART`, `XFLAD1-A`, `GAHDR`), then `XAP1B` | as 16.12 |
| %DRAW-* | 22237, 22261, 22262 | none | `M-C` the sheet; at 22261 and 22262 `M-A` the screen array and `M-D` its rank, with `LPL`, `WIDTH` and `P` written |
| %DRAW-* | a `TRANS-TRAP` of the read of instance variable 1, of `GAHDR`'s header read or trap 10767 on the screen array, or of either read of the displaced setup (16.7; uc-array 1073-1079) | that read (section 4.1; 18.B5 for the header and the setup's reads), or `GAHDR`; then the rest of 21.6 | `M-C` the sheet, `M-A` the array; at the setup's reads also the decode's registers as 18.B6 gives them (`M-B` the header, `M-D` the rank, `M-E` the data address `E`, `M-Q` = 0, `M-S` at the second read, `VMA` the address read) |
| %DRAW-* | 22455; 22457 | none | the sheet and `f` popped (`M-J` holds `f` in bits 3-6); at 22457 `y` popped |
| %DRAW-CHAR | the font's `GAHDR` (10767 and its header read) | `GAHDR` on `M-A`, then 21.7 step 4 | `M-A` the font, `M-C` `e`, `M-T` `b`, `M-I` `k`, `M-J` |
| %DRAW-RECTANGLE | 22514, 22515, 22521 | none | `M-E` the column's word, `M-B` the rows left, `M-C` the columns left, `M-K` the mask, `M-J`; `z` on the stack except in the column drawn after `XTVERS3` (21.8) |
| every row | a fault or a funnel status of a read or write | section 1 | as section 1 |

%OPEN-CALL-BLOCK has no trap of its own. The CADR takes no sequence
break inside the TV rows (uc-tv 46-47) and reads the TV words with
`CHECK-PAGE-READ-NO-INTERRUPT`; the runtime takes breaks only at
instruction boundaries.

### 21.10 Stops and halts

As 13.9: a stop is not guest-visible, and the state is as at the
instruction's start, `pc` past it, the sheet parameters (21.6) included.
Words a row pushed above the restored `sp` are not machine state.

One exception: memory words a row has already written when a later
access stops stay written. A TV row writes the screen words row by row,
so a funnel stop partway (an unresolved fault, a device stop, or
another funnel status of a TV, sheet or font access other than 3.2's
limits, which keep 3.2's state, the unchecked read
below a %DRAW-RECTANGLE column included) leaves the words before it
changed and the rest unchanged; registers, `sp`, `t` and the sheet
parameters are as at the start. A stop ends the run, so the runtime never
runs the row again over those words. A fault the pager resolves is not a
stop: the pager repeats only the faulting access and the row goes on
from there (pager contract section 3), so each word is combined with its
pattern exactly once. A row must never be re-run from its start after a
fault: `XOR` and `IOR` applied twice change the picture (`XOR` undoes
itself).

* **%OPEN-CALL-BLOCK**: a destination other than 0 to 4 (OQ1); an ADI
  that reaches `ap` (OQ2); `lm_call_open`'s stops (14.2, 14.9).
* **%ACTIVATE-OPEN-CALL-BLOCK**: `lm_call_activate`'s stops (14.11 and
  the callee contract), among them a fexpr block whose callee takes the
  ADL path (callee contract section 11).
* **The bus rows**: an address of 2^25 or more (section 1); a device stop
  (`LM_MEM_DEVICE_ERROR`; a TV memory whose contents are unknown, device
  contract 8); the cons of the overflow bignum of an X-bus word outside
  the fixnum range stops as the allocator contract (section 9) says
  (21.2).
* **AP-LEADER**: `GAHDR`'s stop on a non-header word (16.7).
* **The TV rows**: an array sheet, an indirect screen array, array type
  0 or a sheet of another data type (TQ2-TQ4); a raster width of 0, of
  32 with more than one row (TQ3) or above 32 (the CADR's `ILLOP`);
  `GAHDR`'s stop.
* **Raw and typed accesses** stop, fault or halt as the funnel's do
  (section 1), and a pop below the regular PDL's origin stops (section
  1).

### 21.11 Unverified points

* **OQ1. %OPEN-CALL-BLOCK destinations.** The CADR stores the low four
  bits of any other destination in the call state, which 14.8 step 10
  then delivers by or halts on. The three fixtures pass 1. Experiment:
  the lockstep reports the destination operand of every
  %OPEN-CALL-BLOCK over the boot and the Listener session (181 and 26
  executions). Default: the stop.
* **OQ2. ADI through %OPEN-CALL-BLOCK.** No fixture passes ADI (the three
  pass 0 pairs), so step 4's bound and step 6 rest on the microcode.
  Experiment: a reference fixture that calls through `%OPEN-CALL-BLOCK`
  with an ADI pair, compared word for word after the activation.
  Default: as specified.
* **TQ1. The ALU codes.** The A and M roles of the asymmetric codes other
  than `ANDCA` (`ANDCM`, `ORCA`, `ORCM`, `SETCA`, `SETCM`) follow the
  naming rule, not an observed use. Experiment: `%DRAW-RECTANGLE` with
  each of the 16 codes on a known TV word in the reference. Default: as
  specified.
* **TQ2. Array sheets and indirect screen arrays.** Experiment: the
  lockstep reports the sheet's data type and its array's displacement at
  every TV row over the boot (637 `%DRAW-CHAR`, 1,385 `%DRAW-RECTANGLE`)
  and the Listener session. Default: the stops; the array path then
  needs the two-dimensional decode (18.B3) and `BITBLT-DECODE-ARRAY`.
* **TQ3. Degenerate rasters and array type 0.** A raster width of 0, of
  32 with more than one row, and a screen array of type 0 make the
  microcode build byte or rotate fields out of range. Experiment: each
  in the reference, comparing the TV words and the registers after.
  Default: the stops.
* **TQ4. A sheet of another data type.** Experiment: `%DRAW-RECTANGLE`
  with a fixnum sheet in the reference. Default: the stop.
* **TQ5. The signed `MPY12`.** 21.6 and 21.7 read the multiplicand of
  `MPY12` as signed, from the multiply step's sign-duplicating shift
  (`sys/doc/cons.text` 365-366, which documents CONS, the CADR's
  predecessor). Experiment: `%DRAW-CHAR` at y = -1 with a raster height of
  3 in the reference (signed: rows 1 and 2 drawn; unsigned: none).
  Default: as specified (signed).
* **BQ1. Traps not exercised.** No fixture has a trap in these rows; they
  rest on the microcode, as 13.11 AU6 says for section 13. Experiment: a
  reference fixture per trap site of 21.9. Default: as specified.
* **BQ2. The read GET-32-BITS starts for a non-number.** The runtime
  makes no read where the CADR starts one at the word and traps 13273
  before checking it (21.2 step 2). Whether a started read with a valid
  map entry runs the bus cycle, and so acts on a device register, is
  not confirmed. Experiment: `%XBUS-WRITE` of a `DTP-LOCATIVE` word aimed
  at a device register whose read has a side effect, in the reference.
  Default: no read.
* **TQ6. A width that carries.** 21.8's carry case rests on the 32-bit
  add at uc-tv 310 and the instruction-modified byte fields at 314-316
  and 343-344; no fixture covers it. Experiment: `%DRAW-RECTANGLE` with
  width -1 and x = 1 on a `P` = 0 sheet in the reference, comparing the
  column's words. Default: as specified.

### 21.12 Dependencies and the rows left to other packages

* `lm_call_open(vm, fn, dest)` and `lm_call_activate(vm)` (section 14);
  the fexpr activation is the callee contract's section 11.
* The device handlers of `docs/device-contract.md` section 1, reached
  through the funnel only; its TV memory (section 6).
* The overflow bignum of numbers contract 5.7, consed by its 9.2.
* The sheet parameters and `A-CURRENTLY-PREPARED-SHEET` as state words
  (state contract section 1, A 102, 114 and 355-362).

Rows that share code with this section and are not specified here:

| Row | Boot executions | Why |
|---|---|---|
| `MISC 313 %XBUS-WRITE-SYNC` | 0 | waits on a device register in an unbounded loop before `XXBW` (uc-cadr 139-162) |
| `MISC 450 %DRAW-LINE`, `MISC 451 %DRAW-TRIANGLE` | 0; 0 | the other `SELECT-SHEET` users (uc-tv 349; uc-hacks 32) |

### 21.13 Worked examples

**%OPEN-CALL-BLOCK** (fixture `s011/call-285023226`, instruction
`015533` at boundary 285023238). Before: `sp` = 634566, `ap` = 634555;
634564 holds the function `34015650165` (`CDR-NEXT`, `DTP-FEF-POINTER`,
pointer 15650165), 634565 `FIX 0` and 634566 `FIX 1`, both `CDR-NEXT`.
Pop `d` = 1, `n` = 0, `fn` = `4015650165` (the typed pointer).
`lm_call_open(vm, fn, 1)`: the call state at 634564 (`FIX` with
destination 1, `da` = 634567 - 634555 = 12, `do` from `ipmark`), `FIX 0`
at 634565 and 634566, `fn` at 634567; `ipmark` := 634567, which is `sp`.
`t` := `fn`; `D-IGNORE`. After: `sp` = 634567 with `4015650165` on top,
as the trace shows at 285023239.

**%UNIBUS-READ 764120** (the microsecond clock's low half). `a` = `FIX
764120`: `(764120 >> 1) & 377777` = 372050; the address 177772050 is
device contract 1.2's row: `t` := `FIX` of the latched low 16 bits. `FIX
764121` gives the same address.

**%XBUS-READ 377760.** Address 177377760, the TV control register: `t`
:= `FIX` of its bits 0-3. With offset 0 the read is the screen's first
TV word: a word 37777777777 is -1 as 32 bits and gives `FIX -1`
(pointer 177777777); a word 100000000 is 2^24 and gives the one-digit
bignum 2^24 (numbers contract 5.7). With offset 1000000 the sum
200000000 does not fit 25 bits: stop.

**%XBUS-WRITE 0, FIX -1.** `u` = 37777777777; the address 177000000;
the first TV word := 37777777777; `t` := `o` plus 177000000, `FIX
177000000` with `o`'s CDR code.

**AP-LEADER.** An array with header at `L` = 30000, leader length 3 (the
word at 27777), index `FIX 1`: 1 < 3; `t` := `DTP-LOCATIVE 27775`.

**%DRAW-RECTANGLE** on the screen: `ADDRESS` 177000000, `END`
177055110, `LPL` 30 (24 decimal), `P` 0, `BITOFF` 0. Width `FIX 40`
(32 bits), height `FIX 2`, x `FIX 10` (pixel 8), y `FIX 1`, `f` 7
(`IOR`). `v` = 10: `e` = 177000030 and `b` = 8. `W` = 40; `z` = `FIX
50` (40 decimal), so `C` = 1 and `j` = 8: two columns. Column 0 at
177000030, mask bits 8-31, 37777777400: the words 177000030 and
177000060 := old `IOR` mask, then a raw read at 177000110. Pop `z`
(`XTVERS3`). Column 1 at 177000031, mask 377: the words 177000031 and
177000061, then a read at 177000111. `t` := `NIL`. With `f` 2
(`ANDCA`) the same bits are cleared.

**%DRAW-CHAR.** A font with raster width `w` = 6, height `H` = 2, `R` =
5 rows per word and 2 words per character; character code `FIX 101`:
`o` = 2 * 101 = 202. At `b` = 3 a row fits one word (`b + w` = 9 <=
32). Row 0: read the font word `m` at `E_F + 202`; `r` = `m & 77` (bits
0-5); the TV word at `e` := `f(old, r << 3)`. Row 1: `m` := `m >> 6`,
so `r` is bits 6-11 of the font word; the word at `e + LPL` := `f(old,
r << 3)`. `n` = 2: done, `t` := `NIL`. At `b` = 28 the rows cross (`b +
w` = 34): bits 0-3 of `r` go to bits 28-31 of `c_i` and bits 4-5 to
bits 0-1 of `c_i + 1`.

### 21.14 Catalog rows

`profiles/100/catalog/contracts.json` gives the 10 rows of 21.1 with this
section as their contract and status `specified`.
