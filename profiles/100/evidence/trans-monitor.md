# TRANS-MONITOR: the I-ARG bit it tests and where its trap resumes

Facts only; no source text. Paths are in the pinned release
(`profiles/100/sources.lock`).

## Question

`TRANS-MONITOR` (`sys/ucadr/uc-transporter.lisp:214-219`) handles a
self-reference pointer whose monitor flag is set. Its first instruction
(line 217) is a conditional call of `TRANS-REALLY-TRAP` on `READ-I-ARG`
that names the A-constant 40 and no bit field, and its comment says it
traps when the cell is about to be written, which suggests I-ARG bit 5.
In the assembler a bit-test jump tests the bit its rotation field
selects; the A-source does not select it, which suggests bit 0.

## Method

The microcode image was decoded at the instruction's address.

- Symbol file `sys/ubin/ucadr.sym`: `TRANS-MONITOR` is I-memory 17672
  (octal), `TRANS-OLDP-EVCP` 17675, `TRANS-REALLY-TRAP` 17622.
- Microload: `sys/ubin/ucadr.mcr` of the release. Its words equal the
  first 29184 words of partition `MCR1` of the release disk
  (`disk-sys-100-0.img`; the label names `MCR1`, "UCADR 323", as the
  current microload), so the file and the booted microcode agree.
  The file stores each 32-bit word as two 16-bit little-endian halves,
  high half first; the partition stores 32-bit little-endian words. The
  first three words are the I-memory section header (code 1, start 0,
  count 30241 octal); each instruction is two words, high word first.
- Field positions are the debugger's byte specifiers in
  `sys/cc/lcadmc.lisp:121-232`: op type bits 43-44, A-source bits 32-41,
  M-source bits 26-31, rotation bits 0-4, jump condition bits 0-6 (bit 5
  selects an ALU condition, bit 6 inverts), N (no execute-next) bit 7,
  P (call) bit 8, R bit 9, jump address bits 12-25.

## Result

| Address | Source line | Op | M-source | Condition field | N | P | Target |
|---|---|---|---|---|---|---|---|
| 17672 | `uc-transporter.lisp:217` | jump | 40 (`READ-I-ARG`) | 0 | 1 | 1 | 17622 |
| 17675 | `uc-transporter.lisp:225`, field (1 1) | jump | 40 | 37 inverted | 1 | 0 | 17557 |
| 17676 | `uc-transporter.lisp:226`, field (1 0) | jump | 40 | 0 | 1 | 0 | 17557 |

The two neighbouring tests with explicit bit fields calibrate the
encoding: bit 1 assembles as rotation 37 (32 - 1) and bit 0 as rotation
0. `TRANS-MONITOR`'s test has rotation 0, no ALU condition and no
inversion, so it is a call of `TRANS-REALLY-TRAP` taken when **I-ARG bit 0**
is set. Its A-source (the constant 40) takes no part in the test.

So a monitored self-reference pointer that reaches `TRANS-MONITOR` traps
when the access kind sets bit 0 (it follows external-value-cell
pointers), whether or not the cell will be written, and is otherwise
forwarded to the following word. No transport handler tests bit 5,
which the write kinds set.

## Restart

`TRANS-REALLY-TRAP` (`uc-transporter.lisp:143-151`) pushes the trapping
word, calls the trap, and on restart (its `ERROR-TABLE RESTART` entry)
pops a replacement word into MD and returns. Both handlers that reach it
call it: `TRANS-TRAP` (line 130) and `TRANS-MONITOR` (line 217). A
restarted trap therefore continues in the handler after its test:
`TRANS-TRAP` drops through with the replacement word, and
`TRANS-MONITOR` starts a read of the word after the monitor pointer
(line 218), discarding the replacement.

`profiles/100/transport.json` records the bit-0 reading on the rule
(`evidence`) and the restart in `handlers.trap_restart`; the extractor
(`tools/lib/lm/profile/transport.rb`) reads any I-ARG test naming an
A-constant as a test of bit 0 and refuses a handler that jumps to the
trap instead of calling it.
