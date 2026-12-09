# Things to try

A tour of the Lisp Machine for someone who has never used one, for the
page's Help screen. The page starts at Lisp Listener 1 from the Listener
checkpoint of the system picked in the command bar, System 100.0 (dated
12/02/86) or System 304.0, and logs in as LISPM by itself. The machine's
file server is host OZ: it holds the system's sources (read only; under
`/tree/` for System 100, `/sys/` for System 304), `/upload/` holds the
files you upload, and a file written under `/download/` comes to your
computer as a download. The tour names the sources by logical path,
`SYS: DEMO; QIX LISP`, which each system translates to its own tree.

The tour is written for both systems. Where they differ, an item says
so; an item only one system can follow is marked with that system, and
the page's Help panel shows each system its own items.

Each item says what to type or press, what you see, and where the
behaviour comes from: a file and line in the System 100 sources
(`sys/...`), or "observed" for a run of `lm boot` from the Listener
checkpoint with the Chaosnet peer. The screenshots of those runs are kept
outside the repository, in `/Volumes/Optaine/lispm/review/try/`, one PNG
per item, each named after its item's `run` name below; a run named
`100-...` or `304-...` was made on that system. Items are in order: the
show-offs first, then first steps onward.

The page's Help panel shows the same tour, shortened, from
`web/tour.ts`; `tests/web/help.test.mjs` checks it against this file
(sections, item titles, every form it types, the items marked
"System 100 only", the Keys table), so a change here goes there too.
The Show-offs come from one table, `web/demos.ts`, which the page's
Demos panel shares: its Run button types a show-off's form into the
Listener and says how to stop it where the item below records a way. A
build may add Doom to System 100's Demos panel (design.md 10.3); it is
not a tour item, since it needs files the build serves.

## Keys

The page maps your keyboard by position: letters, digits and punctuation
type what they say, Enter is RETURN, Backspace is RUBOUT, Tab is TAB,
Control is CONTROL, Alt (Option) is META and Command (the Windows key) is
SUPER. Every other Space Cadet key is a keycap on the page, beside the
screen, or in the **Keys** pop-up on a narrow window. The function keys
F1 to F11 press keys a PC lacks: those the table gives a PC key, and F10
BREAK and F11 CALL; each keycap names its function key in a corner. On a
Mac hold Fn with them; a browser may keep F11 for itself. The mouse
moves the machine's mouse by its motion over the screen, not to its
place, so while the machine runs the page hides its own pointer there
and the Lisp Machine's arrow is the only one. When the arrow stops short
of an edge and the page's pointer appears beside the screen, let go of
the buttons, leave the screen and come back in, as you would lift a
mouse off its pad: with no button held, motion outside the screen does
not move the arrow. The keycaps carry the Space Cadet's legends:

| Key | Keycap | PC key | What it does |
| --- | --- | --- | --- |
| SYSTEM | `system` | F1 | followed by a letter, selects a program |
| TERMINAL | `terminal` | F3 | followed by a letter, a console operation |
| HELP | `Help` | F4 | help for whatever you are talking to |
| ABORT | `Abort` | F5 | stop what you are doing, back to command level |
| RESUME | `resume` | F6 | continue from a break or an error |
| END | `End` | F7 | finish input (in Zmacs prompts and mail-like editors) |
| LINE | `Line` | F8 | new line and indent (Zmacs) |
| CLEAR INPUT | `Clear Input` | F9 | erase what you have typed |
| NETWORK | `network` | F2 | Supdup and Telnet commands (no network beyond OZ here) |
| HYPER | `Left Hyper` |  | a fourth modifier, on the keycaps only |

A chord such as CONTROL-META-ABORT holds the modifiers (your keyboard's,
or the keycaps') while pressing the last key. Inside a Lisp string, `/`
is the escape character, so a path typed in the Listener doubles each
slash: `"OZ: //download//hello.text"`. In Zmacs's own prompts you type a
path with single slashes. A logical path such as `SYS: DEMO; QIX LISP`
has no slashes.

The Listener reads a form as soon as its last parenthesis closes; RETURN
is not needed after a form.

On a phone or tablet the first tap on the screen opens the soft keyboard
and clicks nothing. After that a finger dragged over the screen moves the
arrow by its motion, and a tap clicks: one finger is the left button
(MOUSE-L), two fingers together the right (MOUSE-R) and three the middle
(MOUSE-M). The arrow stops moving once a second finger lands. A phone
may keep a three-finger tap for itself (an iPhone's editing bar), and then
MOUSE-M is not reachable by touch. A tap on a keycap in the **Keys**
pop-up latches a modifier, named on Keys while the pop-up is closed (C-M-
for CONTROL and META), and types the next key inside it. A command key such as ABORT closes the pop-up, so
you see the machine answer; a parenthesis, RUBOUT or another typing key
leaves it open for the next.

## Show-offs

### 1. Draw on the screen

Type `(send terminal-io ':draw-circle 500 600 150)`. A circle appears on
the Listener, drawn by the window system's graphics.
Source: `sys/window/graphics.lisp:149`; observed (run `circle`).

### 2. Qix

Type `(hacks:qix)`. A bundle of lines sweeps and bounces across the
Listener, each new line drawn with XOR. Press any key to stop. System
304's world does not have the demos loaded, so there type
`(progn (load "SYS: DEMO; HAKDEF") (load "SYS: DEMO; QIX") (hacks:qix))`:
it loads the demo, which takes a few seconds, then runs it.
Source: `sys/demo/qix.lisp:3`, `:78`; observed (run `qix`; on System
304, run `304-hqix`).

### 3. Munching squares

Type `(hacks:munch)`. The Munching Squares window opens and draws the
classic XOR pattern, with a large numeral and switch glyphs beside it.
System 100 only: System 304 lacks `ODDP`, which the demo calls, so once
loaded it stops with an error.
Source: observed (run `munch-after`; on System 304, run `304-hmunch`).

### 4. The worm

Type `(hacks:worm)`. A window opens on a fractal (Gosper and
Holloway's), with the commands along the bottom. Press `P` to run it:
the worms crawl over the fractal in gray, stripes and black. Press any
key to stop and `Abort` to leave. System 100 only: on System 304,
once loaded, the worm's window stays blank.
Source: `sys/demo/worm.lisp:41`, `:158`; observed (runs `worm`,
`wormrun`; on System 304, run `304-hworm`).

### 5. The demo menu

Type `(hacks:demo)` (after a cold boot, `(si:setup-cpt)` first: item 20). A menu of
every demo in the HACKS package comes up beside the mouse: Qix, Worm,
Worm-Trails, Life, Escher, Birds, Lexiphage, Rotate and more. Point at
one and click with the left button: Rotate, for one, turns a block of
the screen on its side, a bit array rotated in place. Not every demo runs
yet: some stop the machine at an operation the emulator does not
implement. System 100 only: on System 304, with HAKDEF loaded, the menu
holds only Quit.
Source: `sys/demo/hakdef.lisp:57-70`, `sys/demo/rotate.lisp:70`;
observed (runs `demo`, `democpt`; `democlick`, without
`(si:setup-cpt)`, ignores the click; on System 304, run `304-hdemo`).

## First steps

### 6. Do some arithmetic

Type `(+ 1 2)`. The Listener prints `3`. Numbers have no size limit: try
`(expt 2 100)`.
Source: observed (run `fact`).

### 7. Define a function and call it

Type `(defun fact (n) (if (< n 2) 1 (* n (fact (1- n)))))`, then
`(fact 50)`. The Listener prints `FACT`, then the 65-digit factorial of 50.
Source: observed (run `fact`).

### 8. Compile it and look inside

Type `(compile 'fact)`, then `(describe 'fact)`. DESCRIBE shows that FACT
is now a compiled function object (an FEF), how many arguments it takes,
and the original definition it was compiled from.
Source: observed (run `fact`); `sys/sys2/describe.lisp:579` is the file
holding DESCRIBE and ROOM.

### 9. Print a number in words and in Roman numerals

Type `(format t "~R is ~@R" 1986 1986)`. It prints
`one thousand nine hundred eighty-six is MCMLXXXVI`.
Source: `sys/io/format.lisp:237-238`; observed (run `fmt`).

### 10. Search for names

Type `(apropos "disk-label")`. Every symbol whose name contains
DISK-LABEL is listed with what it is (function, flavor, variable) and its
arguments: PRINT-DISK-LABEL of item 14 among them.
Source: `sys/sys/qmisc.lisp:67`; observed (runs `100-apropos2`,
`304-apropos2`).

### 11. Ask for help

Press `Help` at the Listener. It says which window you are typing to and
points you at CONTROL-HELP (editing commands), SYSTEM HELP (programs) and
TERMINAL HELP (console operations).
Source: `sys/window/rh.lisp:1071-1072`; observed (run `lhelp`).

### 12. Make an error and leave the debugger

Type `(car 5)`. The machine reports
`>>TRAP: The argument to CAR, 5, was of the wrong type.` and asks
`Enter the debugger (No means abort instead)? (Y or N)`. Type `Y`: the
debugger lists the commands for this error (SUPER-A or `resume` to supply
a different argument, SUPER-B or `Abort` to return to the top level).
Press CONTROL-B for a backtrace of the calls that led here, then `Abort`
to return to the Listener. Typing `N` instead aborts at once.
Source: `sys/window/basstr.lisp:224-235` (the ABORT and BREAK
characters); observed (runs `err`, `dbg`).

### 13. What time is it?

Type `(time:print-current-time)`. It prints the machine's date and time;
the same clock runs in the who-line, the black bar at the bottom of the
screen, beside the user name, the current package and what the selected
process is doing.
Source: `sys/io1/time.lisp:442`; observed (run `time`).

### 14. Look at the disk

Type `(print-disk-label)`. It prints the disk pack's label: a Trident
T-300, its geometry, and its partitions: eight microcode partitions
(MCR1 to MCR8), the paging area, eight world loads (LOD1 to LOD8) with
`Exp 100.0` running from LOD2, and the FILE partition. On System 304 the
pack has seven world loads, `Exp 304.0` runs from LOD2, and there is no
FILE partition.
Source: `sys/io/dledit.lisp:183`; observed (run `time`; on System 304,
run `304-disk`).

### 15. How much memory?

Type `(room)`. It prints physical memory (2048K), free space and the
storage areas in use.
Source: `sys/sys2/describe.lisp:579`; observed (run `room`).

## Windows and programs

### 16. The SYSTEM key

Press `system`, then `Help`. The list of programs comes up: C Converse,
E Editor, F Font Edit, I Inspector, L Lisp, P Peek, S Supdup, T Telnet.
Press Space to put it away. On System 100, Editor, Lisp, Peek and Font
Edit are the ones to use: Converse, Supdup and Telnet need a network
beyond OZ, and the Inspector stops with an error when it starts. On
System 304 the list is E Editor, I Inspector, L Lisp and P Peek.
Source: `sys/window/basstr.lisp:1488-1497`, `1554`; observed (runs
`shelp`, `insp`; on System 304, run `304-syshelp`).

### 17. A second Lisp Listener

Press `system`, then CONTROL-L. A new, empty Lisp Listener 2 fills the
screen. `system` then `L` selects a Lisp Listener again.
Source: `sys/window/basstr.lisp:1493`, `1554` (SYSTEM CONTROL-letter
creates a new window); observed (run `newlisp`).

### 18. The TERMINAL key

Press `terminal`, then `Help`. A page of console operations: TERMINAL
CLEAR SCREEN redraws every window, TERMINAL S switches windows,
TERMINAL G shows the garbage collector's state, and the table at the
bottom names every function key. Press Space to put it away.
Source: `sys/window/basstr.lisp:568`, `1459`; observed (run `thelp`).

### 19. Peek at the running system

Press `system`, then `P`. Peek shows its list of modes; press Space,
then `P`: a live table of every process, its state, priority and how
recently it ran. The other modes (Areas, Window hierarchy, File System
Status) are one letter each; `Q` quits. `system` then `L` returns to the
Listener.
Source: `sys/window/peek.lisp:230`; observed (runs `peek`, `peekp`).

### 20. Open the System menu

The mouse is followed at an idle Listener only once the TV's frame
interrupt is on, which `(si:setup-cpt)` turns on. The page's shipped
start has already run it; after a cold boot, type `(si:setup-cpt)` once
first. Click the right button twice, quickly: the System menu comes up, with Windows (Create,
Select, Split Screen, Layouts, Edit Screen), This window (Kill, Refresh,
Bury, ...) and Programs (Lisp, Edit, Inspect, Trace, Emergency Break).
The line above the who-line says what the buttons do where the mouse
is.
Source: `sys/window/sysmen.lisp:9-32`, `sys/window/mouse.lisp:755-758`;
`profiles/100/evidence/E12.md` (Idle mouse tracking); observed (runs
`cpt`, `mouse1`, `mouse4`: without `(si:setup-cpt)` the mouse does
nothing).

## The editor

### 21. Open a source file of the system

Type `(ed "SYS: DEMO; QIX LISP")`. Zmacs, the Lisp Machine's Emacs, comes
up with the Qix demo's source, read from OZ; the mode line names the
file on OZ, `qix.lisp /tree/demo/ OZ:` on System 100 and
`/sys/demo/` on System 304.
Source: observed (runs `100-edqix`, `304-edqix`).

### 22. Find a file from inside Zmacs

In Zmacs (`system` then `E`), press CONTROL-X CONTROL-F and type
`SYS: DEMO; WORM LISP`, then RETURN. The Worm demo's source comes up in
a new buffer.
Source: observed (runs `100-cxcf`, `304-cxcf`).

### 23. Jump to a definition's source

In Zmacs, press META-. (Alt-period), type `print-disk-label` and RETURN.
Zmacs finds the file that defined PRINT-DISK-LABEL on OZ, reads it, and
puts the cursor on `(defun print-disk-label`. This works for any
function of the system whose source is on OZ.
Source: `sys/zwei/poss.lisp:777`; observed (runs `100-metadot`,
`304-metadot`).

### 24. Ask Zmacs for help

In Zmacs press `Help`, then `Help` again: the Documentation command's
options (C describes a key, D a command by name, A lists commands whose
names contain a string, U undoes, W finds the keys of a command).
Source: `sys/zwei/doc.lisp:108`; observed (run `zhelp`).

### 25. Write a function in the editor and use it in Lisp

In Zmacs type `(defun hi () (quote hello))`, then CONTROL-SHIFT-E: Zmacs
evaluates the definition. Press `system` then `L` and type `(hi)`: the
Listener prints `HELLO`.
Source: `sys/zwei/comtab.lisp:1144`, `sys/zwei/comc.lisp:111`; observed
(run `zeval`).

## Files

### 26. Save a file to your computer

Type
`(with-open-file (s "OZ: //download//hello.text" ':direction ':output) (print 'hello s))`.
The Listener prints `HELLO`, and the page hands you `hello.text` as a
download.
Source: observed (run `dlfile`; the peer saved the 7-byte file).

### 27. Read a file you uploaded

Upload a file with the page's Upload command; it appears on OZ under
`/upload/`. Type `(ed "OZ: //upload//notes.text")` with your file's name
to read it in Zmacs, or `(load "OZ: //upload//mine.lisp")` to load Lisp
from it.
Source: `tests/integration/test_s4_peer_files.rb` (the upload session).

### 28. List a directory

Type `(listf "SYS: DEMO; *")` for the files of the demo directory, or
in Zmacs press CONTROL-X D and give `SYS: DEMO; *` for Dired, a
directory editor. Zmacs's file-name prompts also complete a partly typed
name on OZ.
Source: `docs/chaosnet-peer.md` (directory listing and completion);
observed (runs `100-listf`, `304-listf`, `100-dired`, `304-dired`).

### 29. Share a program

Click Share in the command bar, write Lisp code, pick the system and
click Copy link. Whoever opens the link sees the code in a dialog and
runs it with Run, once the page has started the system and logged in
(unless their Settings turn the login off), in a fresh session that leaves their saved one alone (Cancel starts
their own session instead). A short one-line form such as `(+ 1 2)` is
typed into the Listener, which prints its value; longer code is
uploaded as `shared.lisp` and loaded with
`(load "OZ: //upload//shared.lisp")`, which prints none of its values, so print
what you want seen. The code is carried in the link's fragment
(`#run=CODE&system=100`, the code percent-encoded), which the browser
never sends to a server.
Source: `web/share.ts`; `tests/browser/share.test.mjs`.
