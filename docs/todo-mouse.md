# Open work: the mouse event

The mouse event is specified in `docs/device-contract.md` 7.3 (the
device and the `mouse` line) and `profiles/100/devices.json` iob
`mouse_input`. Three pieces of work remain, in this order: the usim fork
applies and records it, T0 replays it, and S4.2's scripted pointer
session uses it. `TODO.md` summarises each.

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

## 2. T0

Files: `include/lm/events.h`, `src/core/events.c`, `include/lm/cadr.h`,
`src/cadr/iob.c`, `docs/lockstep.md`.

T0's event log has no `mouse` line. Parse it exactly as 7.3 gives it
(refuse `+5`, `05`, `-0`, 2048, a `B` of 8 or two digits), yield it as a
mouse event, and let the log's run-loop array carry it:
`lm_cadr_event_t` gains a kind (its `reserved` word) and the mouse's dx,
dy and switches, and `lm_event_log_keys` builds keys and mouse events.
The run loop delivers a due mouse event where it delivers a keyboard
word, in log order; the counters always take it, so it waits only
behind a key the board cannot take. It applies it through the same
device function as `lm_cadr_iob_mouse`, which keeps refusing host input
under deterministic time, and counts it in `events_delivered`. Narrow
`mouse_count_valid` to -2048 to 2047 (device contract 7.2).
`docs/lockstep.md` (`--events`) and `docs/reference.md` (the T0
paragraph) then name mouse events.

Tests: counters wrap, switches replace bits 14-12, CSR bit 4 sets on an
event that changes nothing, 264 only with CSR bit 1, each refused
spelling, a held key keeps a later mouse event waiting, and a state
image saved after a mouse event resumes the log at the right event.
Lockstep against the fork needs section 1.

## 3. S4.2's scripted pointer session

File: `tests/integration/test_s4_windows.rb` (plan.md S4.2, "a scripted
pointer session passes"). Every count and spacing here is provisional
until a record run on the fork sets it.

1. Boot to the Listener with the session's date script.
2. Home the cursor: `mouse -500 -500 0` four times, 20000 counts apart,
   small enough that events the guest reads together still sum within
   the range. `TRACK-MOUSE` does not clip; Lisp warps the cursor back
   into the mouse sheet (`uc-track-mouse` 229-230), so the cursor should
   land at the top left. Unverified: whether that warp also resets the
   internal position (`A-MOUSE-INTERNAL-X/Y`); if not, the moves below
   first undo the overshoot. The record run's micro record shows both.
3. Move toward the screen's middle with `mouse 30 30 0` steps 20000
   counts apart. With the `MOUSE-SPEED-HACK` defaults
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
5. Pass: T0 in lockstep with the reference over the recorded log, and
   the final frame dump, showing the menu, equal to the reference's
   screen.

If the first press is not read before the release (it waits for an Xbus
interrupt entry, E12), widen the spacing while the presses stay within
the double-click time; the record run's micro record of the 764104
reads shows which changes the guest saw.
