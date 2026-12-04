# Open work: the mouse event

The mouse event is specified in `docs/device-contract.md` 7.3 (the
device and the `mouse` line) and `profiles/100/devices.json` iob
`mouse_input`. Two pieces of work remain, in this order: the usim fork
applies and records it, and S4.2's scripted pointer session uses it.
`TODO.md` summarises each.

## 1. The usim fork

Files: `iob.c`, `sdl3-mouse.c`, `mouse.c`, `adapter-events.c`.

The mouse backends write `A-MOUSE-X/Y` and `A-MOUSE-WAKEUP` instead of
moving the I/O board's counters (the `mouse_input` deviation), and
deterministic mode ignores the mouse. The change:

1. One device entry applies a mouse event as 7.3 states: the X and Y
   counters plus dx and dy modulo 4096, masked with octal `07777` (where
   `iob.c` 125-126 masks hex `0x7777`); 764104 bits 14-12 set to the
   switches; the raw encoder bits 0; CSR bit 4 set; vector 264 only with
   CSR bit 1. Nothing writes A memory.
2. The event log takes `N mouse DX DY B` in exactly 7.3's form and
   ranges and refuses anything else. A mouse event is delivered at a
   boundary in log order like a key and is always taken. record writes
   each delivered mouse event with single spaces, and the private-data
   bullet of `docs/reference.md` names mouse events, which reveal menu
   choices as keystrokes reveal text.
3. Live input becomes events through one funnel: the SDL3 backend turns
   host changes into mouse events (relative motion in counts, each event
   clamped to the range; the switches with 1 pressed, SDL button 1 tail,
   2 middle, 3 head, where `sdl3-mouse.c` 103-121 stores 0 when pressed)
   and queues them; the CPU thread applies them at a boundary, under
   record and in live mode alike, so no host thread changes `iob_csr` or
   the counters.
4. `docs/reference.md` (the `mouse` row and the paragraph after the
   table, the inputs bullet) and `design.md`'s E14 row describe the
   fork once it lands, with the pin moved.

Owner decision: whether live SDL3 mode captures the host pointer
(relative mode) so the guest's cursor is the only one, as design.md's
browser host does ("pointer events with capture"); the warp that reads
`A-MOUSE-X/Y` to move the host pointer then goes. Recommended, with a
documented release key, since a captured pointer otherwise traps the
user.

Tests: a replayed log with mouse lines gives the same trace twice,
recording a replay reproduces its mouse lines, and each malformed line
is refused.

## 2. S4.2's scripted pointer session

File: `tests/integration/test_s4_windows.rb` (plan.md S4.2, "a scripted
pointer session passes"). Every count and spacing here is provisional
until a record run on the fork sets it.

1. Boot to the Listener with the session's date script, then type
   `(si:setup-cpt)` and Return. It sets the TV's interrupt enable (mode
   bit 3); without it nothing enters `INTRX0` at an idle Listener and
   `TRACK-MOUSE` never reads the counters, on the CADR as in the
   reference (`profiles/100/evidence/E12.md`, Idle mouse tracking). After
   it the reference reads the buttons (E12 run `b1`); it also moves the
   cursor with no input (run `b2`), so the record run checks the cursor
   against `TRACK-MOUSE`'s arithmetic before the moves are trusted.
2. Home the cursor: `mouse -500 -500 0` four times, 20000 counts apart,
   small enough that events the guest reads together still sum within
   the range. `TRACK-MOUSE` does not clip; Lisp warps the cursor back
   into the mouse sheet (`uc-track-mouse` 229-230), so the cursor should
   land at the top left. Unverified: whether that warp also resets the
   internal position (`A-MOUSE-INTERNAL-X/Y`); if not, the moves below
   first undo the overshoot. The record run's micro record shows both.
3. Move toward the screen's middle with `mouse 30 30 0` steps 20000
   counts apart; twelve such steps reach the right edge in E12 run `b3`,
   so the record run sets the count. With the `MOUSE-SPEED-HACK` defaults
   (`sys/window/mouse.lisp` 222-236) a step from rest moves about 1.0
   pixel per count in X and about 2.7 once the speed passes 320
   (`uc-track-mouse` 183-249).
4. Click the right button twice: `mouse 0 0 4`, `mouse 0 0 0`,
   `mouse 0 0 4`, `mouse 0 0 0`, 20000 counts apart. Only the first
   press needs a `TRACK-MOUSE` reading: it wakes the mouse process,
   which then polls 764104 itself while the buttons buffer is empty
   (`mouse.lisp` 132-137). `MOUSE-BUTTON-ENCODE` times the hold and the
   gap separately, each under `MOUSE-DOUBLE-CLICK-TIME`, 200000 us
   (`mouse.lisp` 31, 191-216); both presses within 200000 us of virtual
   time is enough. The result is `MOUSE-R-2` (`MOUSE-3-2`,
   `sys/io/rddefs.lisp` 214-217), on which `ESSENTIAL-MOUSE
   :MOUSE-BUTTONS` calls the System menu (`mouse.lisp` 803-806).
   In the reference at fork `b25bfb7` the menu appears and the machine
   then halts in `ILLOP` (E12 run `b1`): a MISC `CDR-SAFE` to D-IGNORE
   of a `CDR-NEXT` cons, likely from the menu code, meets the
   reference's macroinstruction fetch loading `VMA` before the
   instruction that reads it (E12,
   The `b1` halt and the `b2` cursor). The CADR loads `VMA` one step
   later (`profiles/100/evidence/H17.md`), so this is the reference's
   `advance_timing` deviation, not a System 100 defect, and the session
   keeps the menu: it cannot pass until the fork and T0 adopt the
   CADR's timing (the two `TODO.md` items on `advance_timing`).
5. Pass: T0 in lockstep with the reference over the recorded log, and
   the final frame dump, showing the menu, equal to the reference's
   screen.

If the first press is not read before the release (it waits for the
next frame interrupt's `INTRX0` entry, E12), widen the spacing while the presses stay within
the double-click time; the record run's micro record of the 764104
reads shows which changes the guest saw.
