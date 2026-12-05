# Open work: the mouse event

The mouse event is specified in `docs/device-contract.md` 7.3 (the
device and the `mouse` line) and `profiles/100/strata/devices.dl` iob
`mouse_input`. The usim fork applies, records and replays it, and
`tests/integration/test_s4_pointer.rb` drives the window system with
it in lockstep; what remains is the fork's other backends and the
pointer capture decision (section 1). `TODO.md` summarises each.

## 1. The usim fork

Files: `mouse.c`, `sdl2.c`, `x11.c`, `sdl3-mouse.c`.

Record and replay refuse a build other than SDL3 (`adapter-events.c`
669-671), and `reference/build-usim.sh` builds SDL3, so lockstep never
runs the X11 and SDL2 backends. Two items remain in them:

1. The SDL2 backend's change (`sdl2.c`, motion, press and release as
   separate `mouse_event` calls) is not built by `reference/build-usim.sh`
   and has not been seen to compile; build it once (`make sdl2`).
2. The X11 and SDL2 backends (`mouse.c`) reset the pointer's baseline
   only at a warp, not when the pointer leaves the window, as the SDL3
   backend does (`sdl3_mouse_leave`); re-entering the window elsewhere
   moves the guest's cursor by the distance travelled outside.

Owner decision: whether live SDL3 mode captures the host pointer
(relative mode) so the guest's cursor is the only one, as design.md's
browser host does ("pointer events with capture"); the warp that reads
`A-MOUSE-X/Y` to move the host pointer then goes. Recommended, with a
documented release key, since a captured pointer otherwise traps the
user.
